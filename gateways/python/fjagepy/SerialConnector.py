import logging
import math
import threading
import time
from typing import Any, Callable, List, Optional

from .Connector import Connector

logger = logging.getLogger(__name__)
logger.addHandler(logging.NullHandler())

SEND_TIMEOUT = 10  # seconds without progress before a send() fails
CLOSE_TIMEOUT = 1  # seconds for a send() in progress, or for signing off, on closing
SEND_SIZE = 256    # bytes to write at a time, small enough to take less than that at a low baud rate


class SerialConnector(Connector):
    """Simple serial port connector using pyserial.

    Requires the optional `pyserial` dependency (`pip install fjagepy[serial]`).
    """

    def __init__(self, devname: str, baud: int = 9600, reconnect_delay: float = 1) -> None:
        """
        Args:
            devname : serial device name (e.g. '/dev/ttyUSB0'), or a pyserial URL (e.g. 'loop://').
            baud : baud rate. Defaults to 9600.
            reconnect_delay : seconds to wait before reconnecting, or -1 to disable reconnection. Defaults to 1.
        """
        if not isinstance(devname, str) or not devname.strip():
            raise ValueError("devname must be a non-empty string")
        if isinstance(baud, bool) or not isinstance(baud, int) or baud <= 0:
            raise ValueError("baud must be a positive integer")
        if (
            isinstance(reconnect_delay, bool)
            or not isinstance(reconnect_delay, (int, float))
            or not math.isfinite(reconnect_delay)
            or reconnect_delay < -1
        ):
            raise ValueError("reconnect_delay must be a finite non-negative number or -1")

        self.devname = devname
        self.baud = baud
        self.reconnect_delay = reconnect_delay

        try:
            import serial  # type: ignore[import-untyped]  # local import, so that pyserial stays an optional dependency
        except ImportError as e:
            raise ImportError("SerialConnector requires pyserial: pip install pyserial") from e
        self._serial = serial

        # Port and connection state
        self._port: Optional[Any] = None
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
        """Open the serial port."""
        self._stop_event.clear()
        self._open()

    def disconnect(self) -> None:
        """Close the serial port and stop any pending reconnection."""
        self._end_send()
        with self._lock:
            if not self._connected:
                return

            self._connected = False
            self._cleanup_port()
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
            if not self._connected or not self._port or self._stop_event.is_set():
                raise ConnectionError("Not connected")
            try:
                data = (msg + "\n").encode()
                for i in range(0, len(data), SEND_SIZE):
                    self._port.write(data[i:i+SEND_SIZE])
            except Exception as e:
                self._connected = False
                self._cleanup_port()
                raise ConnectionError(f"Failed to send message: {e}")

    def sign_off(self, msg: str) -> None:
        """Send a last message just before disconnect(), giving up after CLOSE_TIMEOUT."""
        self._end_send()
        with self._lock:
            if self._connected and self._port:
                self._set_write_timeout(self._port, CLOSE_TIMEOUT)
                self._port.write((msg + "\n").encode())

    def __details__(self):
        return f"dev:{self.devname}@{self.baud}"

    def __repr__(self):
        return f"SerialConnector(devname={self.devname}, baud={self.baud}, connected={self.is_connected()})"

    # Internal methods

    def _end_send(self) -> None:
        """Stop sending: give a send() in progress a moment to finish, and else make it fail."""
        self._stop_event.set()
        port = self._port
        if self._lock.acquire(timeout=CLOSE_TIMEOUT):
            self._lock.release()
        elif port:
            # Closing the port makes it fail. cancel_write() is not enough, since pyserial does not
            # notice it in all cases, and some ports do not have it.
            try:
                if hasattr(port, 'cancel_write'):
                    port.cancel_write()
                port.close()
            except Exception as e:
                logger.debug(f"Error closing port: {e}")

    @staticmethod
    def _set_write_timeout(port: Any, timeout: float) -> None:
        try:
            port.write_timeout = timeout
        except NotImplementedError:
            port.write_timeout = None  # rfc2217:// has a fixed timeout of its own

    def _open(self) -> None:
        """Open the port unless already connected or stopped, then notify the connection listeners."""
        if self._connected or self._stop_event.is_set():
            return
        # open outside the lock, since it may take long and disconnect() should not have to wait
        try:
            # serial_for_url() accepts device names as well as URLs (eg. loop://)
            port = self._serial.serial_for_url(self.devname, baudrate=self.baud, timeout=0.1)
            self._set_write_timeout(port, SEND_TIMEOUT)
        except Exception as e:
            raise ConnectionError(f"Failed to connect to {self.devname}@{self.baud}: {e}")

        with self._lock:
            if self._connected or self._stop_event.is_set():
                port.close()
                return
            self._port = port
            self._connected = True
            logger.debug(f"Connected to {self.devname}@{self.baud}")

            # Start read thread if callback is set
            if self._callback:
                self._read_thread = threading.Thread(target=self._read_loop, daemon=True)
                self._read_thread.start()
        # outside the lock, since the callback may send()
        self._notify_connection(True)

    def _cleanup_port(self) -> None:
        """Clean up serial port resources."""
        if self._port:
            try:
                self._port.close()
            except Exception:
                pass
            self._port = None

    def _read_loop(self) -> None:
        """Background thread that reads data and calls the callback."""
        buffer = b""

        try:
            while not self._stop_event.is_set() and self._connected:
                port = self._port
                if not port:
                    break
                try:
                    # read() blocks for at most the port timeout (0.1s), allowing periodic stop checks
                    data = port.read(port.in_waiting or 1)
                    if not data:
                        continue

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
                            self._cleanup_port()
                    break

        except Exception as e:
            logger.warning(f"Read loop error: {e}")
        finally:
            # Connection lost (not a disconnect()): notify, then auto-reconnect if configured
            if not self._stop_event.is_set():
                self._notify_connection(False)
                if self.reconnect_delay >= 0:
                    self._attempt_reconnect()

    def _attempt_reconnect(self) -> None:
        """Attempt to reopen the port with delay, until connected or disconnect() is called."""
        while self.reconnect_delay >= 0:
            logger.debug(f"Attempting to reconnect in {self.reconnect_delay}s...")
            if self._stop_event.wait(timeout=self.reconnect_delay):
                break
            try:
                self._open()
                return  # Successfully reconnected, or stopped
            except Exception as e:
                logger.warning(f"Reconnection failed: {e}")
