import os
import sys
import threading
import time

import pytest

pytest.importorskip("serial")

from fjagepy import SerialConnector


@pytest.fixture
def connector():
    """SerialConnector on a pyserial loopback port, so writes come back as reads."""
    conn = SerialConnector('loop://', reconnect_delay=-1)
    yield conn
    conn.disconnect()


def collect(conn):
    """Attach a receive callback, returning the list it appends lines to."""
    lines = []
    conn.set_receive_callback(lines.extend)
    return lines


def wait_for(lines, n, timeout=2.0):
    deadline = time.time() + timeout
    while len(lines) < n and time.time() < deadline:
        time.sleep(0.01)
    return lines


def test_serialconnector_requires_devname():
    """SerialConnector should require a device name."""
    with pytest.raises(TypeError):
        SerialConnector()   # type: ignore[call-arg]


@pytest.mark.parametrize(
    ("devname", "baud", "reconnect_delay"),
    [
        ("", 9600, 5),
        ("loop://", 0, 5),
        ("loop://", True, 5),
        ("loop://", 9600, -2),
        ("loop://", 9600, float("inf")),
    ],
)
def test_serialconnector_validates_constructor_arguments(devname, baud, reconnect_delay):
    with pytest.raises(ValueError):
        SerialConnector(devname, baud, reconnect_delay)


def test_serialconnector_send_receive(connector):
    """A line sent on a loopback port should come back to the receive callback."""
    lines = collect(connector)
    connector.connect()
    assert connector.is_connected()
    connector.send('{"alive": true}')
    assert wait_for(lines, 1) == ['{"alive": true}']


def test_serialconnector_reassembles_split_lines(connector):
    """Partial writes should be buffered until a complete line arrives."""
    lines = collect(connector)
    connector.connect()
    connector._port.write(b'{"ali')
    time.sleep(0.2)
    assert lines == []
    connector._port.write(b've": true}\n{"partial"')
    assert wait_for(lines, 1) == ['{"alive": true}']
    time.sleep(0.2)
    assert len(lines) == 1  # incomplete line not delivered


def test_serialconnector_character_split_between_reads(connector):
    """A multi-byte character that arrives in two parts should be decoded."""
    lines = collect(connector)
    connector.connect()
    data = 'fjåge\n'.encode()
    connector._port.write(data[:4])
    time.sleep(0.2)
    connector._port.write(data[4:])
    assert wait_for(lines, 1) == ['fjåge']


def test_serialconnector_connection_listener(connector):
    """Connection listeners should fire on connect and disconnect."""
    states = []
    collect(connector)
    connector.add_connection_listener(states.append)
    connector.connect()
    connector.connect()  # already connected, so no second notification
    connector.disconnect()
    assert states == [True, False]


def test_serialconnector_multiple_listeners(connector):
    """Each listener should be notified, and a removed listener should not be."""
    a, b = [], []
    collect(connector)
    connector.add_connection_listener(a.append)
    connector.add_connection_listener(b.append)
    connector.connect()
    connector.remove_connection_listener(b.append)
    connector.disconnect()
    assert a == [True, False]
    assert b == [True]

def test_serialconnector_disconnect(connector):
    """Disconnect should close the port and stop the read thread."""
    collect(connector)
    connector.connect()
    connector.disconnect()
    assert not connector.is_connected()
    assert not connector._read_thread.is_alive()
    with pytest.raises(ConnectionError):
        connector.send('nope')


def test_serialconnector_disconnect_ends_stuck_send(connector, monkeypatch):
    """disconnect() should not wait forever for a send() that the other side does not read."""
    connector.connect()
    closed = threading.Event()
    monkeypatch.setattr(connector._port, 'write', lambda data: closed.wait(10))
    monkeypatch.setattr(connector._port, 'close', closed.set)
    threading.Thread(target=connector.send, args=('x',), daemon=True).start()
    time.sleep(0.1)
    t0 = time.monotonic()
    connector.disconnect()
    assert time.monotonic() - t0 < 5.0
    assert not connector.is_connected()


@pytest.mark.skipif(sys.platform == 'win32', reason='needs a pseudo-terminal')
def test_serialconnector_line_after_stalled_send(monkeypatch):
    """A line sent after reconnecting should not be joined to one that was cut short."""
    monkeypatch.setattr(sys.modules['fjagepy.SerialConnector'], 'SEND_TIMEOUT', 0.3)
    try:
        peer, device = os.openpty()
    except (AttributeError, OSError):
        pytest.skip('no pseudo-terminals')
    conn = SerialConnector(os.ttyname(device), reconnect_delay=0.1)
    conn.set_receive_callback(lambda lines: None)
    connected = threading.Event()
    try:
        conn.connect()
        conn.add_connection_listener(lambda up: up and connected.set())
        with pytest.raises(ConnectionError):
            conn.send('x' * 1_000_000)
        received = bytearray()

        def read():
            while not received.endswith(b'hello\n'):
                received.extend(os.read(peer, 65536))

        reader = threading.Thread(target=read, daemon=True)
        reader.start()
        assert connected.wait(2)
        conn.send('hello')
        reader.join(2)
        assert received.split(b'\n')[-2:] == [b'hello', b'']
    finally:
        conn.disconnect()
        os.close(device)
        os.close(peer)
