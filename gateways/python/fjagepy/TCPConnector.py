import socket
import logging
import math
import selectors
import threading
import time
from typing import Any, Callable, List, Optional

from .Connector import Connector

logger = logging.getLogger(__name__)
logger.addHandler(logging.NullHandler())

SEND_TIMEOUT = 10  # seconds without progress before a send() fails


class TCPConnector(Connector):
    """Simple TCP connector using synchronous sockets."""

    def __init__(self, hostname: str = 'localhost', port: int = 1100, reconnect_delay: float = 1):
        """
        Args:
            hostname : hostname or IP address of the fjåge container. Defaults to 'localhost'.
            port : port of the fjåge container. Defaults to 1100.
            reconnect_delay : seconds to wait before reconnecting, or -1 to disable reconnection. Defaults to 1.
        """
        if not isinstance(hostname, str) or not hostname.strip():
            raise ValueError("hostname must be a non-empty string")
        if isinstance(port, bool) or not isinstance(port, int) or not 1 <= port <= 65535:
            raise ValueError("port must be an integer between 1 and 65535")
        if (
            isinstance(reconnect_delay, bool)
            or not isinstance(reconnect_delay, (int, float))
            or not math.isfinite(reconnect_delay)
            or reconnect_delay < -1
        ):
            raise ValueError("reconnect_delay must be a finite non-negative number or -1")

        self.hostname = hostname
        self.port = port
        self.reconnect_delay = reconnect_delay

        # Socket and connection state
        self._socket: Optional[socket.socket] = None
        self._connected = False
        self._callback: Optional[Callable[[List[str]], None]] = None

        # Threading for receive loop
        self._read_thread: Optional[threading.Thread] = None
        self._stop_event = threading.Event()
        self._lock = threading.Lock()

    def set_receive_callback(self, callback: Callable[[List[str]], None]) -> None:
        """Set the callback function to handle incoming messages."""
        if not callable(callback):
            raise ValueError("callback must be callable")
        self._callback = callback

    def connect(self) -> None:
        """Establish the connection."""
        self._stop_event.clear()
        self._open()

    def disconnect(self) -> None:
        """Close the connection and stop any pending reconnection."""
        self._stop_event.set()  # also ends a send() that is blocked
        with self._lock:
            self._stop_event.set()
            if not self._connected:
                return

            self._connected = False
            self._cleanup_socket()
            thread = self._read_thread

        # Wait for the read thread to finish, unless called from its receive callback. This is
        # done outside the lock, since the callback may be waiting for it to send().
        if thread and thread is not threading.current_thread():
            thread.join(timeout=2.0)
        logger.debug("Disconnected")
        self._notify_connection(False)

    def is_connected(self) -> bool:
        """Check if connected."""
        return self._connected

    def reconnects(self) -> bool:
        """Whether a lost connection is re-established, i.e. reconnect_delay is not -1."""
        return self.reconnect_delay >= 0

    def send(self, msg: str) -> None:
        """Send a message."""
        with self._lock:
            if not self._connected or not self._socket or self._stop_event.is_set():
                raise ConnectionError("Not connected")
            try:
                self._send_all(self._socket, (msg + "\n").encode())
            except Exception as e:
                self._connected = False
                self._cleanup_socket()
                raise ConnectionError(f"Failed to send message: {e}")

    def sign_off(self, msg: str) -> None:
        """Send a last message just before disconnect(), without waiting for the other side to read."""
        self._stop_event.set()  # ends a send() that is blocked, and lets others finish
        with self._lock:
            if self._connected and self._socket:
                self._socket.send((msg + "\n").encode())  # fails if there is no space, as the socket is non-blocking

    def __details__(self):
        return f"host:{self.hostname}:{self.port}"

    def __repr__(self):
        return f"TCPConnector(host={self.hostname}, port={self.port}, connected={self.is_connected()})"

    # Internal methods

    def _open(self) -> None:
        """Open the socket unless already connected or stopped, then notify the connection listeners."""
        if self._connected or self._stop_event.is_set():
            return
        # connect outside the lock, since it may take long and disconnect() should not have to wait
        sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        try:
            sock.settimeout(10.0)  # to connect
            sock.connect((self.hostname, self.port))
            sock.setblocking(False)  # reads and writes wait with a selector, so that they can be stopped
        except Exception as e:
            sock.close()
            raise ConnectionError(f"Failed to connect to {self.hostname}:{self.port}: {e}")

        with self._lock:
            if self._connected or self._stop_event.is_set():
                sock.close()
                return
            self._socket = sock
            self._connected = True
            logger.debug(f"Connected to {self.hostname}:{self.port}")

            # Start read thread if callback is set
            if self._callback:
                self._read_thread = threading.Thread(target=self._read_loop, daemon=True)
                self._read_thread.start()
        # outside the lock, since the callback may send()
        self._notify_connection(True)

    def _send_all(self, sock: socket.socket, data: bytes) -> None:
        """Write all data, giving up if nothing can be written for SEND_TIMEOUT, or at once if disconnecting."""
        view = memoryview(data)
        with selectors.DefaultSelector() as selector:
            selector.register(sock, selectors.EVENT_WRITE)
            deadline = time.monotonic() + SEND_TIMEOUT
            while view:
                stopping = self._stop_event.is_set()
                if selector.select(0 if stopping else 0.1):
                    try:
                        view = view[sock.send(view[:65536]):]
                        deadline = time.monotonic() + SEND_TIMEOUT
                        continue
                    except BlockingIOError:
                        pass
                if stopping:
                    raise ConnectionError("disconnected")
                if time.monotonic() > deadline:
                    raise TimeoutError("timed out")

    def _cleanup_socket(self) -> None:
        """Clean up socket resources."""
        if self._socket:
            try:
                self._socket.close()
            except Exception:
                pass
            self._socket = None

    def _read_loop(self) -> None:
        """Background thread that reads data and calls the callback."""
        buffer = b""

        selector = selectors.DefaultSelector()
        try:
            sock = self._socket
            if not sock:
                return
            selector.register(sock, selectors.EVENT_READ)

            while not self._stop_event.is_set() and self._connected:
                try:
                    # Wait with a selector, for periodic stop checks
                    if not selector.select(0.1):
                        continue
                    data = sock.recv(4096)
                    if not data:
                        # Connection closed by peer
                        with self._lock:
                            self._connected = False
                            self._cleanup_socket()
                        logger.warning("Connection closed by peer")
                        break

                    buffer += data
                    *complete, buffer = buffer.split(b"\n")  # Keep incomplete line
                    # decoded by line, since a character may be split between reads
                    lines = [line.decode(errors="replace") for line in complete]

                    if lines and self._callback:
                        try:
                            self._callback(lines)
                        except Exception as e:
                            logger.warning(f"Callback error: {e}")

                except Exception as e:
                    if self._connected:  # Only log if we expect to be connected
                        logger.warning(f"Read error: {e}")
                        with self._lock:
                            self._connected = False
                            self._cleanup_socket()
                    break

        except Exception as e:
            logger.warning(f"Read loop error: {e}")
        finally:
            selector.close()
            # Connection lost (not a disconnect()): notify, then auto-reconnect if configured
            if not self._stop_event.is_set():
                self._notify_connection(False)
                if self.reconnect_delay >= 0:
                    self._attempt_reconnect()

    def _attempt_reconnect(self) -> None:
        """Attempt to reconnect with delay, until connected or disconnect() is called."""
        while self.reconnect_delay >= 0:
            logger.debug(f"Attempting to reconnect in {self.reconnect_delay}s...")
            if self._stop_event.wait(timeout=self.reconnect_delay):
                break
            try:
                self._open()
                return  # Successfully reconnected, or stopped
            except Exception as e:
                logger.warning(f"Reconnection failed: {e}")
