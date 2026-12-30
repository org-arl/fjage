import logging
import threading
from abc import ABC, abstractmethod
from typing import Any, Callable, List, Tuple

logger = logging.getLogger(__name__)
logger.addHandler(logging.NullHandler())

_listeners_lock = threading.Lock()


class Connector(ABC):
    """Abstract base class for fjåge transport connectors."""

    # copy-on-write, so notifying never iterates a tuple that is being changed
    _conn_listeners: Tuple[Callable[[bool], None], ...] = ()

    def __init__(self, **kwargs: Any) -> None:
        """ Initialize the connector with any necessary parameters. Subclasses can define their own parameters as needed. """
        pass

    @abstractmethod
    def connect(self) -> None:
        """Establish the transport connection."""
        pass

    @abstractmethod
    def disconnect(self) -> None:
        """Close the transport connection."""
        pass

    @abstractmethod
    def is_connected(self) -> bool:
        """Check if the transport is currently connected."""
        pass

    @abstractmethod
    def send(self, msg: str) -> None:
        """
        Send a message over the transport.

        Args:
            msg: The message object to send (e.g., a JSONMessage or dict).
        """
        pass

    @abstractmethod
    def set_receive_callback(self, callback: Callable[[List[Any]], None]) -> None:
        """
        Set a callback function to handle incoming messages.

        Args:
            callback: Function that receives a list of messages whenever new data arrives.
        """
        pass

    @abstractmethod
    def __details__(self) -> str:
        """Return a string with details about the connector (e.g., host and port)."""
        pass

    def sign_off(self, msg: str) -> None:
        """
        Send a last message just before disconnect(), without waiting long for the other side to read.

        If a send() on another thread is blocked, give up both that and this message. Defaults to send().
        """
        self.send(msg)

    def reconnects(self) -> bool:
        """
        Whether the connector re-establishes a lost connection by itself.

        The gateway closes when it loses a connection that will not be re-established.
        Defaults to True, so pending calls keep waiting across a lost connection.
        """
        return True

    def add_connection_listener(self, listener: Callable[[bool], None]) -> None:
        """
        Add a listener to be notified when the connection is established or lost.

        Args:
            listener: Function that receives True after every successful connect (including
                reconnects) and False when the connection is lost or closed.
        """
        if not callable(listener):
            raise ValueError("listener must be callable")
        with _listeners_lock:
            self._conn_listeners = self._conn_listeners + (listener,)

    def remove_connection_listener(self, listener: Callable[[bool], None]) -> None:
        """Remove a listener added with add_connection_listener()."""
        with _listeners_lock:
            self._conn_listeners = tuple(cb for cb in self._conn_listeners if cb != listener)

    def _notify_connection(self, state: bool) -> None:
        """Notify the connection listeners. Subclasses must call this without holding any lock that send() takes."""
        for listener in self._conn_listeners:
            try:
                listener(state)
            except Exception as e:
                logger.warning(f"Connection listener error: {e}")
