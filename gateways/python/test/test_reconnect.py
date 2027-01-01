"""Connection state and close tests against a loopback fake server, so connections can be dropped on demand."""
import json
import socket
import sys
import threading
import time

import pytest

from fjagepy import (Gateway, Message, Performative, TCPConnector, AuthFailureError, ConnectionFailedError,
                     ConnectionLostError, FjageTimeoutError, GatewayClosedError, ProtocolError)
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
    """A receive() blocked forever should fail as soon as the gateway is closed."""
    call = Call(gw, lambda: gw.receive(timeout=Gateway.BLOCKING))
    gw.close()
    with pytest.raises(GatewayClosedError):
        call.join()


@pytest.mark.parametrize('fn', [
    lambda gw: gw.receive(timeout=10000),
    lambda gw: gw.request(request_msg(gw), timeout=10000),
], ids=['receive', 'request'])
def test_close_wakes_timed_calls(gw, fn):
    """A timed receive() or request() in progress should fail at once on close, not wait out its timeout."""
    call = Call(gw, lambda: fn(gw))
    gw.close()
    with pytest.raises(GatewayClosedError):
        call.join()
    assert call.elapsed < 1.0


def test_close_wakes_directory_call(gw, server):
    """A directory query in progress should fail on close."""
    call = Call(gw, lambda: gw.agents(timeout=Gateway.BLOCKING))
    server.expect(lambda line: json.loads(line).get('action') == 'agents')
    gw.close()
    with pytest.raises(GatewayClosedError):
        call.join()


def test_calls_after_close(gw):
    """After close, calls that need the connection or the queue should fail, even with messages queued."""
    gw._queue.append(Message(perf=Performative.INFORM))
    topic = gw.topic('test-topic')
    gw.subscribe(topic)
    gw.close()
    for fn in (gw.receive, lambda: gw.receive(timeout=Gateway.BLOCKING), lambda: gw.request(request_msg(gw)),
               gw.agents, gw.services, lambda: gw.agentForService('x'), lambda: gw.agentsForService('x'),
               lambda: gw.canLocateAgent(gw.aid), lambda: gw.agent('a').get('x'), lambda: gw.agent('a').set('x', 1)):
        with pytest.raises(GatewayClosedError):
            fn()
    assert gw.send(request_msg(gw)) is False
    assert gw.agent('a').send(Message()) is False
    assert gw.subscribe(topic) is False
    assert gw.unsubscribe(topic) is False
    assert gw.drain() is False
    assert gw.agent('a').x is None
    gw.flush()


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
        with pytest.raises(ConnectionLostError):
            call.join()
        # the gateway is closed, so queued messages are no longer returned
        with pytest.raises(GatewayClosedError):
            gw.receive(timeout=Gateway.BLOCKING)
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


def action(name):
    """Predicate matching a line with the given action."""
    return lambda line: json.loads(line).get('action') == name


def answer(server, name, **fields):
    """Answer the next request with the given action, from a background thread, and return the thread."""
    def run():
        rq = json.loads(server.expect(action(name)))
        server.send(json.dumps({'id': rq['id'], 'inResponseTo': name, **fields}))
    thread = threading.Thread(target=run, daemon=True)
    thread.start()
    return thread


def go_offline(gw, server):
    server.drop()
    assert wait_until(lambda: not gw._online)


def numbered(gw, n):
    msg = request_msg(gw)
    msg.n = n
    return msg


def test_first_connection_failure():
    """A failed first connection should raise ConnectionFailedError, and not be retried."""
    with socket.create_server(('127.0.0.1', 0)) as sock:
        port = sock.getsockname()[1]
    with pytest.raises(ConnectionFailedError):
        Gateway('127.0.0.1', port)
    # a container that starts later should not be contacted, even after the reconnect delay of 1 second
    with socket.create_server(('127.0.0.1', port)) as sock:
        sock.settimeout(1.5)
        with pytest.raises(TimeoutError):
            sock.accept()


def test_shutdown_closes_gateway(gw, server):
    """A shutdown from the master should close the gateway at once, and not reconnect."""
    call = Call(gw, lambda: gw.receive(timeout=Gateway.BLOCKING))
    server.send('{"action": "shutdown"}')
    with pytest.raises(ConnectionLostError):
        call.join()
    assert call.elapsed < 1.0
    server.expect(lambda line: line == '{"alive": false}')
    assert wait_until(lambda: not gw.is_connected())
    with pytest.raises(GatewayClosedError):
        gw.receive()
    server.drop()
    server.sock.settimeout(0.5)
    with pytest.raises(TimeoutError):
        server.sock.accept()


def test_messages_are_queued_while_reconnecting(gw, server):
    """Messages sent while offline should follow the watch list on the new connection, in order."""
    go_offline(gw, server)
    assert gw.subscribe(gw.topic('test-topic')) is True
    for n in range(3):
        assert gw.send(numbered(gw, n)) is True
    server.accept()
    lines = [json.loads(server.rx.readline()) for _ in range(4)]
    assert lines[0]['action'] == 'wantsMessagesFor' and '#test-topic' in lines[0]['agentIDs']
    assert [line['message']['data']['n'] for line in lines[1:]] == [0, 1, 2]


def test_full_outgoing_queue(gw, server, monkeypatch):
    """With a full queue, calls should fail at once, and the messages already queued should be kept."""
    monkeypatch.setattr(sys.modules['fjagepy.Gateway'], 'MAX_OUTBOX_SIZE', 2)
    old, new = gw.topic('old'), gw.topic('new')
    gw.subscribe(old)
    assert gw.drain() is True
    go_offline(gw, server)
    assert [gw.send(numbered(gw, n)) for n in range(3)] == [True, True, False]
    t0 = time.monotonic()
    assert gw.request(numbered(gw, 3), timeout=10000) is None
    for fn in (lambda: gw.agents(timeout=10000), lambda: gw.agent('a').get('x', timeout=10000)):
        with pytest.raises(FjageTimeoutError):
            fn()
    assert gw.subscribe(new) is False
    assert gw.subscribe(old) is True
    assert gw.unsubscribe(old) is False
    assert time.monotonic() - t0 < 1.0
    server.accept()
    assert set(json.loads(server.rx.readline())['agentIDs']) == {'#old', gw.aid.get_name()}
    assert [json.loads(server.rx.readline())['message']['data']['n'] for _ in range(2)] == [0, 1]
    assert gw.drain() is True
    assert gw.send(numbered(gw, 4)) is True


def test_drain(gw, server):
    """drain() should wait for the queued messages, across a reconnection, and keep them on a timeout."""
    assert gw.drain() is True
    assert gw.drain(timeout=0) is True
    go_offline(gw, server)
    gw.subscribe(gw.topic('test-topic'))
    assert gw.drain(timeout=0) is False
    gw.send(numbered(gw, 1))
    assert gw.drain(timeout=0) is False
    assert gw.drain(timeout=20) is False
    accepting = threading.Thread(target=server.accept, daemon=True)
    accepting.start()
    assert gw.drain() is True
    accepting.join(TIMEOUT)
    assert json.loads(server.expect(action('send')))['message']['data']['n'] == 1


@pytest.mark.parametrize('read', [True, False])
def test_calls_during_close(gw, server, monkeypatch, read):
    """While close() is writing, other calls should fail, but a pending drain() should wait for its messages."""
    monkeypatch.setattr(sys.modules['fjagepy.TCPConnector'], 'SEND_TIMEOUT', 1)
    gw.send(large(gw))
    results = []
    drain = threading.Thread(target=lambda: results.append(gw.drain(timeout=Gateway.BLOCKING)), daemon=True)
    drain.start()
    receive = Call(gw, lambda: gw.receive(timeout=Gateway.BLOCKING))
    close = threading.Thread(target=gw.close, daemon=True)
    close.start()
    with pytest.raises(GatewayClosedError):
        receive.join()
    assert gw.send(numbered(gw, 1)) is False
    assert gw.drain() is False
    assert gw.subscribe(gw.topic('x')) is False
    with pytest.raises(GatewayClosedError):
        gw.request(request_msg(gw))
    gw.close()
    assert close.is_alive() and drain.is_alive()
    if read:
        threading.Thread(target=server.rx.read, daemon=True).start()
    drain.join(TIMEOUT)
    close.join(TIMEOUT)
    assert results == [read]


def test_close_wakes_drain(gw, server, monkeypatch):
    monkeypatch.setattr(gw.connector, 'reconnect_delay', 10)
    go_offline(gw, server)
    gw.send(numbered(gw, 1))
    results = []
    call = threading.Thread(target=lambda: results.append(gw.drain(timeout=Gateway.BLOCKING)), daemon=True)
    call.start()
    time.sleep(0.1)
    assert call.is_alive()
    t0 = time.monotonic()
    gw.close()
    assert time.monotonic() - t0 < 1.0
    call.join(TIMEOUT)
    assert results == [False]


def test_directory_call_while_reconnecting(gw, server):
    """A directory call made while offline should be answered on the new connection."""
    go_offline(gw, server)
    call = Call(gw, lambda: gw.agents(timeout=3000))
    server.accept()
    answer(server, 'agents', agentIDs=['a'])
    assert [aid.get_name() for aid in call.join()] == ['a']


def large(gw, size=20_000_000):
    msg = request_msg(gw)
    msg.text = 'x' * size
    return msg


def test_large_send_to_slow_reader(gw, server):
    """A message that has to wait for the reader should not break the connection."""
    gw.send(large(gw))
    assert gw.drain(timeout=500) is False
    server.conn.settimeout(20)
    line = server.expect(action('send'))
    assert len(line) > 20_000_000
    assert gw.drain() is True
    assert gw.is_connected()


def test_stuck_write_blocks_nothing_else(gw, server):
    """While the container is not reading, send() should return at once and messages should still be received."""
    gw.send(large(gw))
    time.sleep(0.2)
    t0 = time.monotonic()
    assert gw.send(request_msg(gw)) is True
    assert gw.request(request_msg(gw), timeout=50) is None
    assert time.monotonic() - t0 < 1.0
    server.send('{"alive": true}')
    server.send(JSONMessage.createSend(msg=Message(recipient=gw.aid), relay=True).to_json())
    assert gw.receive(timeout=1000) is not None
    server.conn.settimeout(20)
    server.expect(action('send'))
    assert server.rx.readline().strip() == '{"alive": true}'  # ahead of the queued messages


def test_close_gives_up_on_stuck_write(gw, monkeypatch):
    monkeypatch.setattr(sys.modules['fjagepy.TCPConnector'], 'SEND_TIMEOUT', 0.3)
    gw.send(large(gw))
    t0 = time.monotonic()
    gw.close()
    assert time.monotonic() - t0 < 2.0
    assert not gw.is_connected()


def test_close_waits_for_slow_reader(gw, server, monkeypatch):
    """close() should not give up while the container is reading, however slowly."""
    monkeypatch.setattr(sys.modules['fjagepy.TCPConnector'], 'SEND_TIMEOUT', 0.5)
    gw.send(large(gw))
    received = bytearray()

    def read_slowly():
        for _ in range(10):
            time.sleep(0.15)
            for _ in range(20):
                received.extend(server.conn.recv(65536))
        while data := server.conn.recv(1 << 20):
            received.extend(data)

    reader = threading.Thread(target=read_slowly, daemon=True)
    reader.start()
    t0 = time.monotonic()
    gw.close()
    assert time.monotonic() - t0 > 1.0
    reader.join(TIMEOUT)
    assert received.endswith(b'}\n{"alive": false}\n')
    assert len(received) > 20_000_000


def test_failed_write_is_retried(gw, server, monkeypatch):
    """A connector that fails to send without reporting a lost connection should be tried again."""
    monkeypatch.setattr(sys.modules['fjagepy.Gateway'], 'RETRY_DELAY', 0.05)
    assert gw.drain() is True
    write, failures = gw.connector.send, [ConnectionError('busy'), ConnectionError('busy')]

    def flaky(line):
        if failures:
            raise failures.pop()
        write(line)

    monkeypatch.setattr(gw.connector, 'send', flaky)
    gw.send(numbered(gw, 1))
    assert gw.drain() is True
    assert json.loads(server.expect(action('send')))['message']['data']['n'] == 1


def test_blocked_send_loses_connection(gw, server, monkeypatch):
    """A write that makes no progress should give up the connection, and send the message on the next one."""
    monkeypatch.setattr(sys.modules['fjagepy.TCPConnector'], 'SEND_TIMEOUT', 0.3)
    msg = numbered(gw, 1)
    msg.text = 'x' * 50_000_000
    old = server.conn, server.rx
    assert gw.send(msg) is True
    server.accept()
    server.expect(watching(gw.aid.get_name()))
    assert json.loads(server.expect(action('send')))['message']['data']['n'] == 1
    old[0].close()


def test_close_does_not_wait_for_reconnection(gw, server, monkeypatch):
    """close() should not wait for a reconnection attempt that gets no answer."""
    dialing, answer = threading.Event(), threading.Event()

    class Unanswered(socket.socket):
        def connect(self, address):
            dialing.set()
            answer.wait(TIMEOUT * 2)
            raise TimeoutError('timed out')

    monkeypatch.setattr(socket, 'socket', Unanswered)
    server.drop()
    assert dialing.wait(TIMEOUT)
    t0 = time.monotonic()
    gw.close()
    assert time.monotonic() - t0 < 1.0
    answer.set()


def test_close_after_send(gw, server):
    """Messages sent just before close() should all arrive, in order, before the gateway signs off."""
    lines = []
    reader = threading.Thread(target=lambda: lines.extend(json.loads(line) for line in server.rx), daemon=True)
    reader.start()
    for i in range(500):
        assert gw.send(numbered(gw, i)) is True
    gw.close()
    reader.join(TIMEOUT)
    assert [line['message']['data']['n'] for line in lines if line.get('action') == 'send'] == list(range(500))
    assert lines[-1] == {'alive': False}


def test_message_arriving_as_receive_starts(gw, monkeypatch):
    """A message that arrives just as receive() starts to wait should be returned."""
    line = JSONMessage.createSend(msg=Message(recipient=gw.aid), relay=True).to_json()
    retrieve = gw._retrieve_from_queue
    rx = threading.Thread(target=lambda: gw._msg_rx([line]), daemon=True)

    def retrieve_then_arrive(msg_filter):
        msg = retrieve(msg_filter)
        rx.start()
        rx.join(0.2)
        return msg

    monkeypatch.setattr(gw, '_retrieve_from_queue', retrieve_then_arrive)
    assert gw.receive(timeout=1000) is not None


def test_character_split_between_reads(gw, server):
    """A multi-byte character that arrives in two parts should be decoded, and not break the connection."""
    line = JSONMessage.createSend(msg=Message(recipient=gw.aid, text='fjåge'), relay=True).to_json()
    data = line.replace('\\u00e5', 'å').encode() + b'\n'
    i = data.index('å'.encode()) + 1
    server.conn.sendall(data[:i])
    time.sleep(0.2)
    server.conn.sendall(data[i:])
    assert gw.receive(timeout=1000).text == 'fjåge'


def test_send_without_recipient(gw):
    assert gw.send(Message()) is False
    with pytest.raises(ValueError):
        gw.request(Message())


@pytest.mark.parametrize('fn', [
    lambda gw: gw.agents(timeout=50),
    lambda gw: gw.services(timeout=50),
    lambda gw: gw.canLocateAgent(gw.aid, timeout=50),
    lambda gw: gw.agentForService('x', timeout=50),
    lambda gw: gw.agentsForService('x', timeout=50),
], ids=['agents', 'services', 'canLocateAgent', 'agentForService', 'agentsForService'])
def test_directory_call_timeout(gw, fn):
    with pytest.raises(FjageTimeoutError):
        fn(gw)
    with pytest.raises(TimeoutError):   # the built-in error works too
        fn(gw)


def test_receive_and_request_timeout(gw):
    assert gw.receive(timeout=20) is None
    assert gw.request(request_msg(gw), timeout=20) is None


@pytest.mark.parametrize('fields', [{}, {'agentID': None}, {'agentID': ''}])
def test_no_agent_for_service(gw, server, fields):
    answer(server, 'agentForService', **fields)
    assert gw.agentForService('x', timeout=1000) is None


def test_can_locate_agent_asks_for_agents(gw, server):
    """canLocateAgent() and its deprecated aliases should look in the list of agents."""
    answer(server, 'agents', agentIDs=['a', 'b'])
    assert gw.canLocateAgent(gw.agent('b')) is True
    answer(server, 'agents', agentIDs=['a', 'b'])
    assert gw.can_locate_agent(gw.agent('c')) is False
    for fn in (gw.containsAgent, gw.contains_agent):
        answer(server, 'agents', agentIDs=['a', 'b'])
        with pytest.deprecated_call():
            assert fn(gw.agent('b')) is True
    with pytest.raises(ValueError):
        gw.canLocateAgent('b')


def test_directory_response_without_list(gw, server):
    answer(server, 'agents')
    with pytest.raises(ProtocolError):
        gw.agents(timeout=1000)
    answer(server, 'agentsForService', agentIDs='a')
    with pytest.raises(ProtocolError):
        gw.agentsForService('x', timeout=1000)


def test_denied_directory_call(gw, server):
    answer(server, 'agents', auth=False)
    with pytest.raises(AuthFailureError):
        gw.agents(timeout=1000)
    answer(server, 'agentForService', auth=False)
    with pytest.raises(AuthFailureError):
        gw.agentForService('x', timeout=1000)


def test_denied_request(gw, server):
    """A request that the master denies should fail at once, not wait out its timeout."""
    answer(server, 'send', auth=False)
    msg = request_msg(gw)
    t0 = time.monotonic()
    with pytest.raises(AuthFailureError):
        gw.request(msg, timeout=int(TIMEOUT * 1000))
    assert time.monotonic() - t0 < 1.0


def test_denial_does_not_affect_receive(gw, server):
    """Only request() reports a denial. A receive() for the reply should just time out."""
    msg = request_msg(gw)
    call = Call(gw, lambda: gw.receive(msg, timeout=500))
    answer(server, 'send', auth=False)
    with pytest.raises(AuthFailureError):
        gw.request(msg, timeout=gw.BLOCKING)
    assert call.join() is None
    assert gw.receive(msg) is None


def test_denied_request_sent_again(gw, server):
    """A denial should not outlive the request it was for, as the message may be allowed the next time."""
    msg = request_msg(gw)
    answer(server, 'send', auth=False)
    with pytest.raises(AuthFailureError):
        gw.request(msg, timeout=1000)
    assert gw.request(msg, timeout=50) is None


@pytest.mark.parametrize('msg_filter', [None, Message])
def test_request_gets_its_response_before_receive(gw, server, monkeypatch, msg_filter):
    """A pending receive() should not take the response to a request(), however fast that arrives."""
    call = Call(gw, lambda: gw.receive(msg_filter, timeout=500))
    msg = request_msg(gw)
    rsp = JSONMessage.createSend(msg=Message(msg, perf=Performative.AGREE), relay=True)
    rsp.message.recipient = gw.aid
    write = gw.connector.send

    def write_and_answer(line):
        write(line)
        if action('send')(line):
            answered = threading.Thread(target=lambda: gw._msg_rx([rsp.to_json()]), daemon=True)
            answered.start()
            answered.join(TIMEOUT)

    monkeypatch.setattr(gw.connector, 'send', write_and_answer)
    assert gw.request(msg, timeout=1000).perf == Performative.AGREE
    assert call.join() is None


def test_unsubscribe(gw, server):
    """Unsubscribing should stop messages, and only work once."""
    topic = gw.topic('test-topic')
    assert gw.unsubscribe(topic) is False
    assert gw.subscribe(topic) is True
    assert gw.unsubscribe(topic) is True
    assert gw.unsubscribe(topic) is False
    ntf = Message(recipient=topic, sender=gw.agent('pub'))
    server.send(JSONMessage.createSend(msg=ntf, relay=True).to_json())
    assert gw.receive(timeout=200) is None


def test_reply_to_agents_query(gw, server):
    server.send('{"id": "1", "action": "agents"}')
    rsp = json.loads(server.expect(lambda line: 'inResponseTo' in line))
    assert rsp['agentIDs'] == [gw.aid.get_name()]
    assert rsp['agentTypes'] == ['fjagepy.Gateway']


def test_unread_messages_survive_reconnect(gw, server):
    gw._queue.append(Message())
    go_offline(gw, server)
    server.accept()
    assert wait_until(lambda: gw._online)
    assert gw.receive() is not None
