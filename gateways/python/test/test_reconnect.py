"""Reconnection and close tests against a loopback fake server, so connections can be dropped on demand."""
import json
import socket
import threading
import time

import pytest

from fjagepy import Gateway, Message, Performative, TCPConnector
from fjagepy.JSONMessage import JSONMessage

TIMEOUT = 3.0


class FakeServer:
    """Stand-in for a fjåge container that accepts one gateway connection at a time."""

    def __init__(self):
        self.sock = socket.create_server(('127.0.0.1', 0))
        self.sock.settimeout(TIMEOUT)
        self.port = self.sock.getsockname()[1]
        self.conn = None

    def accept(self):
        self.conn, _ = self.sock.accept()
        self.conn.settimeout(TIMEOUT)
        self.rx = self.conn.makefile('r')

    def expect(self, predicate):
        """Read lines until one satisfies the predicate, and return it."""
        while True:
            line = self.rx.readline()
            assert line, 'connection closed before the expected line arrived'
            if predicate(line.strip()):
                return line.strip()

    def send(self, s):
        self.conn.sendall((s + '\n').encode())

    def drop(self):
        if self.conn:
            self.rx.close()
            self.conn.close()
            self.conn = None

    def close(self):
        self.drop()
        self.sock.close()


@pytest.fixture
def server():
    srv = FakeServer()
    yield srv
    srv.close()


def watching(*names):
    """Predicate matching a wantsMessagesFor line that includes all the given agent names."""
    def match(line):
        m = json.loads(line)
        return m.get('action') == 'wantsMessagesFor' and set(names) <= set(m['agentIDs'])
    return match


def wait_until(cond, timeout=TIMEOUT):
    deadline = time.monotonic() + timeout
    while not cond() and time.monotonic() < deadline:
        time.sleep(0.01)
    return cond()


def test_connector_reports_connection_changes(server):
    """Connection listeners should fire on connect, loss, reconnect and disconnect."""
    states = []
    conn = TCPConnector('127.0.0.1', server.port, reconnect_delay=0.1)
    conn.set_receive_callback(lambda lines: None)
    conn.add_connection_listener(states.append)
    conn.connect()
    server.accept()
    server.drop()
    server.accept()
    assert wait_until(lambda: len(states) == 3)
    conn.disconnect()
    assert states == [True, False, True, False]


def test_gateway_restores_watch_list_after_reconnect(server):
    """After a reconnect, the gateway should resend its watch list and resume receiving notifications."""
    gw = Gateway(connector=TCPConnector('127.0.0.1', server.port, reconnect_delay=0.1))
    try:
        server.accept()
        topic = gw.topic('test-topic')
        gw.subscribe(topic)
        server.expect(watching('#test-topic', gw.aid.get_name()))

        server.drop()
        server.accept()
        server.expect(watching('#test-topic', gw.aid.get_name()))

        # keep-alives are answered on the new connection
        server.send('{"alive": true}')
        server.expect(lambda line: line == '{"alive": true}')

        # topic notifications resume
        ntf = Message(perf=Performative.INFORM)
        ntf.recipient = topic
        ntf.sender = gw.agent('pub')
        server.send(JSONMessage.createSend(msg=ntf, relay=True).to_json())
        rx = gw.receive(timeout=int(TIMEOUT * 1000))
        assert rx is not None and rx.recipient == topic
    finally:
        gw.close()


def test_gateway_close_stops_pending_reconnect(server):
    """Closing a gateway while it waits to reconnect should cancel the reconnection."""
    gw = Gateway(connector=TCPConnector('127.0.0.1', server.port, reconnect_delay=0.2))
    server.accept()
    server.drop()
    assert wait_until(lambda: not gw.is_connected())
    gw.close()
    server.sock.settimeout(0.6)
    with pytest.raises(TimeoutError):
        server.sock.accept()


class Call:
    """Runs fn on a background thread until it waits on gw, and records its result and how long it took."""

    def __init__(self, gw, fn):
        self.result = self.error = self.elapsed = None
        self.thread = threading.Thread(target=self._run, args=(fn,), daemon=True)
        self.thread.start()
        assert wait_until(lambda: len(gw._pending_requests) + len(gw._pending_actions) > 0), 'call did not start waiting'

    def _run(self, fn):
        t0 = time.monotonic()
        try:
            self.result = fn()
        except Exception as e:
            self.error = e
        self.elapsed = time.monotonic() - t0

    def join(self):
        self.thread.join(TIMEOUT)
        assert not self.thread.is_alive(), 'call is still blocked'
        if self.error:
            raise self.error
        return self.result


@pytest.fixture
def gw(server):
    gw = Gateway(connector=TCPConnector('127.0.0.1', server.port, reconnect_delay=0.1))
    server.accept()
    yield gw
    gw.close()


def request_msg(gw):
    msg = Message(perf=Performative.REQUEST)
    msg.recipient = gw.agent('nobody')
    return msg


def test_close_wakes_blocking_receive(gw):
    """A receive() blocked forever should return None as soon as the gateway is closed."""
    call = Call(gw, lambda: gw.receive(timeout=Gateway.BLOCKING))
    gw.close()
    assert call.join() is None


@pytest.mark.parametrize('fn', [
    lambda gw: gw.receive(timeout=10000),
    lambda gw: gw.request(request_msg(gw), timeout=10000),
], ids=['receive', 'request'])
def test_close_wakes_timed_calls(gw, fn):
    """A timed receive() or request() in progress should return None at once on close, not wait out its timeout."""
    call = Call(gw, lambda: fn(gw))
    gw.close()
    assert call.join() is None
    assert call.elapsed < 1.0


def test_close_wakes_directory_call(gw, server):
    """A directory query in progress should return its empty default on close."""
    call = Call(gw, lambda: gw.agents(timeout=Gateway.BLOCKING))
    server.expect(lambda line: json.loads(line).get('action') == 'agents')
    gw.close()
    assert call.join() == []


def test_receive_after_close_returns_none(gw):
    """A receive() after close should return None instead of blocking, even with messages queued."""
    gw._queue.append(Message(perf=Performative.INFORM))
    gw.close()
    result = []
    call = threading.Thread(target=lambda: result.append(gw.receive(timeout=Gateway.BLOCKING)), daemon=True)
    call.start()
    call.join(1.0)
    assert result == [None]


def test_close_twice(gw):
    """Closing an already closed gateway should do nothing."""
    gw.close()
    gw.close()
    assert not gw.is_connected()


def test_drop_without_reconnect_wakes_receive(server):
    """With reconnection disabled, losing the connection should wake pending calls like close() does."""
    gw = Gateway(connector=TCPConnector('127.0.0.1', server.port, reconnect_delay=-1))
    try:
        server.accept()
        call = Call(gw, lambda: gw.receive(timeout=Gateway.BLOCKING))
        gw._queue.append(Message(perf=Performative.INFORM))
        server.drop()
        assert call.join() is None
        # the gateway is closed, so queued messages are no longer returned
        t0 = time.monotonic()
        assert gw.receive(timeout=Gateway.BLOCKING) is None
        assert time.monotonic() - t0 < 1.0
    finally:
        gw.close()


def test_drop_with_reconnect_keeps_receive_waiting(gw, server):
    """With reconnection enabled, a pending receive() should survive a dropped connection and get its message."""
    topic = gw.topic('test-topic')
    gw.subscribe(topic)
    server.expect(watching('#test-topic'))
    call = Call(gw, lambda: gw.receive(timeout=int(TIMEOUT * 1000)))
    server.drop()
    server.accept()
    server.expect(watching('#test-topic'))
    ntf = Message(perf=Performative.INFORM)
    ntf.recipient = topic
    ntf.sender = gw.agent('pub')
    server.send(JSONMessage.createSend(msg=ntf, relay=True).to_json())
    rx = call.join()
    assert rx is not None and rx.recipient == topic
