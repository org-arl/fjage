from __future__ import annotations

import uuid
import logging
import threading
import enum
import warnings
from collections import deque
from collections.abc import MutableMapping, MutableSequence
from typing import Any, Optional, Union, Callable, Type, Generic, TypeVar


from .Connector import Connector
from .TCPConnector import TCPConnector
from .AgentID import AgentID
from .JSONMessage import JSONMessage, Actions
from .Message import Message, register_message, is_qualified_class_name
from .Errors import (FjageError, FjageTimeoutError, GatewayClosedError, ConnectionFailedError,
                     ConnectionLostError, ProtocolError, AuthFailureError)
from .Utils import UUID7

DEFAULT_MAX_QUEUE_SIZE = 512
MAX_OUTBOX_SIZE = 512
MAX_DENIED_SIZE = 256
CLOSE_TIMEOUT = 2      # seconds to finish writing messages on close()
WRITE_RETRY_DELAY = 0.1
RECONNECT_DELAY = 1
SIGN_OFF = '{"alive": false}'
DEFAULT_REQUEST_TIMEOUT = 1000
DEFAULT_DIRECTORY_TIMEOUT = 6000

logger = logging.getLogger(__name__)
logger.addHandler(logging.NullHandler())


class Gateway:
    """ A Gateway is used to connect to a fjåge container and send and receive messages,
    query for agents and services, and set or get parameters on agents from Python.

    The Gateway class provides methods for sending and receiving messages, subscribing to topics,
    and querying for agents and services. It uses a Connector to handle the underlying communication
    with the fjåge container.

    The Gateway is thread-safe and can be used from multiple threads. It maintains an internal
    message queue with a configurable maximum size (default 512 messages). A gw.receive() call
    will first check the internal queue for a matching message before blocking for new messages.

    If an established connection is lost, the Gateway reconnects unless told not to. Messages sent
    in the meantime are queued, up to 512 of them, and pending calls keep waiting for their response.

    The Gateway can be used as a context manager to ensure proper cleanup of resources.

    """

    NON_BLOCKING = 0
    BLOCKING = -1

    @staticmethod
    def register_message(class_name: str, message_class: type[Message]) -> type[Message]:
        """Register a Message subclass under a fully qualified wire name."""
        if not is_qualified_class_name(class_name):
            raise TypeError('class_name must be a fully qualified class name')
        return register_message(class_name, message_class)

    def __init__(self, hostname: str = 'localhost', port: int = 1100, connector: Optional[Connector] = None, reconnect: bool = True, timeout: int = DEFAULT_REQUEST_TIMEOUT, directory_timeout: int = DEFAULT_DIRECTORY_TIMEOUT) -> None:
        """Creates a new Gateway instance.

        Connects over TCP by default. To use any other transport, construct its
        Connector and pass it as `connector`, e.g. `SerialConnector` for a serial
        port; `hostname`, `port` and `reconnect` are then ignored.

        Args:
            hostname : hostname of the fjage container. Defaults to 'localhost'.
            port : port of the fjage container. Defaults to 1100.
            connector : a Connector instance to use, instead of connecting over TCP.
            reconnect : whether to keep the connection alive. Defaults to True.
            timeout : default timeout in milliseconds for request(). Defaults to 1000.
            directory_timeout : default timeout in milliseconds for directory queries. Defaults to 6000.

        Raises:
            ConnectionFailedError: if the connection cannot be opened. It is attempted only once.
        """
        if connector is not None:
            if not isinstance(connector, Connector):
                raise ValueError("connector must be a Connector instance")
        else:
            if not isinstance(hostname, str) or not hostname:
                raise ValueError("hostname must be a non-empty string")
            if not isinstance(port, int) or not (0 < port < 65536):
                raise ValueError("port must be an integer 1-65535")
        if not isinstance(reconnect, bool):
            raise ValueError("reconnect must be a boolean")
        if not isinstance(timeout, int) or timeout <= 0:
            raise ValueError("timeout must be a positive integer")
        if not isinstance(directory_timeout, int) or directory_timeout <= 0:
            raise ValueError("directory_timeout must be a positive integer")

        self._pending_actions = ThreadSafeDict()
        self._pending_requests = ThreadSafeDict()
        self._queue = ThreadSafeDeque(maxlen=DEFAULT_MAX_QUEUE_SIZE)
        self._subscriptions: set[AgentID] = set()
        self._denied: deque[str] = deque(maxlen=MAX_DENIED_SIZE)  # ids of messages denied by the master
        self._outbox: deque[str] = deque()  # messages waiting to be written, in order
        self._watch_changed = False         # the watch list is to be sent before the messages in the outbox
        self._online = False                # connected, as far as we know
        self._tx_cond = threading.Condition()  # guards the subscriptions, the outbox and the two above
        self._rx_lock = threading.RLock()   # makes looking in the queue and waiting for a message one step
        self._close_lock = threading.Lock()
        self._close_cause: type[FjageError] = GatewayClosedError
        self._closed = threading.Event()
        self._timeout = timeout
        self._directory_timeout = directory_timeout
        self.aid = AgentID("gateway-" + str(uuid.uuid4()), owner=self)
        self.connector = connector or TCPConnector(hostname, port, RECONNECT_DELAY if reconnect else -1)
        self.connector.set_receive_callback(self._msg_rx)
        # send the watch list on every (re)connect, since the container starts each connection afresh
        self.connector.add_connection_listener(self._on_connection)
        try :
            self.connector.connect()
        except Exception as e:
            logger.error(f"Failed to connect to {self.connector.__details__()}: {e}")
            self._close(ConnectionFailedError)
            raise ConnectionFailedError(f"Failed to connect to {self.connector.__details__()}: {e}") from e
        if not self._online and self.is_connected():
            self._on_connection(True)  # for connectors that do not notify their listeners
        # messages are written by a thread of their own, so that send() does not wait for the container
        threading.Thread(target=self._write_loop, daemon=True).start()

    def send(self, msg: Message) -> bool:
        """Sends a message to the fjage container.

        Args:
            msg : message to send

        Returns:
            bool: True if the message was sent, or queued until the gateway reconnects. False if
            the gateway is closed or the message has no recipient. True does not guarantee delivery.
        """
        if not isinstance(msg, Message):
            raise ValueError("msg must be a Message")
        if msg.recipient is None:
            return False

        msg.sender = self.aid
        return self._msg_tx(JSONMessage.createSend(msg=msg, relay=True))

    def receive(self, msg_filter: Union[Callable, Type[Message], Message, None]=None, timeout: int = NON_BLOCKING, **kwargs) -> Any:
        """Receives a message from the fjage container.

        Args:
            msg_filter : a filter to apply to incoming messages
            timeout : timeout in milliseconds. Defaults to NON_BLOCKING (0 ms).

        Returns:
            Message or None: received message or None if timeout

        Raises:
            GatewayClosedError: if the gateway is closed, or is closed while waiting
            ConnectionLostError: if the connection is lost for good while waiting
            AuthFailureError: if msg_filter is a message that the master container denied
        """

        if timeout is None:
            timeout = self.NON_BLOCKING

        if not isinstance(timeout, int):
            raise ValueError("timeout must be an integer")

        # backward compat: allow 'filter=' kwarg
        if msg_filter is None and 'filter' in kwargs:
            msg_filter = kwargs['filter']

        self._check_open()
        return self._receive(msg_filter, timeout)

    def request(self, msg: Message, timeout: Optional[int] = None) -> Any:
        """Sends a request message and waits for a reply.

        Args:
            msg : request message to send
            timeout : timeout in milliseconds. Defaults to None, which uses the gateway's default timeout.

        Returns:
            Message or None: reply message or None if timeout

        Raises:
            ValueError: if the message has no recipient
            GatewayClosedError: if the gateway is closed, or is closed while waiting
            ConnectionLostError: if the connection is lost for good while waiting
            AuthFailureError: if the master container denies the request
        """
        if not isinstance(msg, Message):
            raise ValueError("msg must be a Message")
        if msg.recipient is None:
            raise ValueError("msg must have a recipient")
        if timeout is None:
            timeout = self._timeout
        if not isinstance(timeout, int):
            raise ValueError("timeout must be an integer")

        self._check_open()
        if not self.send(msg):
            raise self._close_error()
        return self._receive(msg, timeout)

    def getAgentID(self) -> AgentID:
        """ Java style method name for agent_id()

        .. deprecated:: 2.0.0
            Use :py:meth:`~Gateway.agent_id` instead.
        """
        return self.agent_id()

    def agent_id(self) -> AgentID:
        """Gets the AgentID of this gateway.

        Returns:
            AgentID: AgentID of this gateway
        """
        return self.aid

    def agent(self, name) -> AgentID:
        """Creates an AgentID for the given agent name."""
        return AgentID(name, owner=self)

    def topic(self, topic: Union[str, AgentID], topic2: Optional[str] = None) -> AgentID:
        """Creates a topic with the given name or based on the given AgentID."""
        if isinstance(topic, str):
            return AgentID(topic, topic=True, owner=self)
        if isinstance(topic, AgentID):
            return topic if topic.is_topic() else AgentID(f"{topic.get_name()}{f'__{topic2}' if topic2 else ''}__ntf", topic=True, owner=self)
        raise TypeError("topic must be str or AgentID")

    def subscribe(self, topic: AgentID) -> bool:
        """Subscribes to the given topic.

        Returns:
            bool: True if subscribed, or False if the gateway is closed
        """
        with self._tx_cond:
            if self._closed.is_set():
                return False
            self._subscriptions.add(self._as_topic(topic))
            self._update_watch()
            return True

    def unsubscribe(self, topic: AgentID) -> bool:
        """Unsubscribes from the given topic.

        Returns:
            bool: True if unsubscribed, or False if there was no subscription or the gateway is closed
        """
        topic = self._as_topic(topic)
        with self._tx_cond:
            if self._closed.is_set() or topic not in self._subscriptions:
                return False
            self._subscriptions.remove(topic)
            self._update_watch()
            return True

    # The directory calls below raise FjageTimeoutError if there is no response in time, AuthFailureError
    # if the master container denies the request, GatewayClosedError or ConnectionLostError if the gateway
    # is or gets closed, and ProtocolError if the response makes no sense.

    def agents(self, timeout: Optional[int] = None) -> list[AgentID]:
        """Gets the list of all agents visible through the gateway: in the master container,
        and in any container or gateway connected to it.

        Raises:
            FjageTimeoutError: if there is no response within the timeout
        """
        rsp = self._msg_tx_rx(JSONMessage.createAgents(), timeout)
        if not isinstance(rsp.agentIDs, list):
            raise ProtocolError("Response to agents() does not contain agentIDs")
        return rsp.agentIDs

    def services(self, timeout: Optional[int] = None) -> list[str]:
        """Gets the list of all services visible through the gateway.

        Raises:
            FjageTimeoutError: if there is no response within the timeout
        """
        rsp = self._msg_tx_rx(JSONMessage.createServices(), timeout)
        if not isinstance(rsp.services, list):
            raise ProtocolError("Response to services() does not contain services")
        return rsp.services

    def can_locate_agent(self, agentID: AgentID, timeout: Optional[int] = None) -> bool:
        """ A python style method name for canLocateAgent() """
        return self.canLocateAgent(agentID, timeout)

    def canLocateAgent(self, agentID: AgentID, timeout: Optional[int] = None) -> bool:
        """Checks if an agent is visible through the gateway: in the master container, or in any
        container or gateway connected to it.

        Raises:
            FjageTimeoutError: if there is no response within the timeout
        """
        if not isinstance(agentID, AgentID):
            raise ValueError("agentID must be an AgentID")
        return agentID in self.agents(timeout)

    def contains_agent(self, agentID: AgentID, timeout: Optional[int] = None) -> bool:
        """
        .. deprecated:: 4.0.0
            Use :py:meth:`~Gateway.can_locate_agent` instead.
        """
        warnings.warn("contains_agent() is deprecated, use can_locate_agent()", DeprecationWarning, stacklevel=2)
        return self.canLocateAgent(agentID, timeout)

    def containsAgent(self, agentID: AgentID, timeout: Optional[int] = None) -> bool:
        """
        .. deprecated:: 4.0.0
            Use :py:meth:`~Gateway.canLocateAgent` instead.
        """
        warnings.warn("containsAgent() is deprecated, use canLocateAgent()", DeprecationWarning, stacklevel=2)
        return self.canLocateAgent(agentID, timeout)

    def agent_for_service(self, service: Union[str, enum.Enum], timeout: Optional[int] = None) -> Optional[AgentID]:
        """ A python style method name for agentForService() """
        return self.agentForService(service, timeout)

    def agentForService(self, service: Union[str, enum.Enum], timeout: Optional[int] = None) -> Optional[AgentID]:
        """Finds an agent that provides the given service.

        Returns:
            AgentID or None: an agent, or None if no agent provides the service

        Raises:
            FjageTimeoutError: if there is no response within the timeout
        """
        if isinstance(service, enum.Enum):
            service = service.value
        return self._msg_tx_rx(JSONMessage.createAgentForService(service=service), timeout).agentID

    def agents_for_service(self, service: Union[str, enum.Enum], timeout: Optional[int] = None) -> list[AgentID]:
        """ A python style method name for agentsForService() """
        return self.agentsForService(service, timeout)

    def agentsForService(self, service: Union[str, enum.Enum], timeout: Optional[int] = None) -> list[AgentID]:
        """Retrieves a list of all agents that provide the given service.

        Raises:
            FjageTimeoutError: if there is no response within the timeout
        """
        if isinstance(service, enum.Enum):
            service = service.value
        return self._msg_tx_rx(JSONMessage.createAgentsForService(service=service), timeout).agentIDs or []

    def flush(self):
        """Clears the internal message queue."""
        self._queue.clear()

    def close(self):
        """Closes the gateway and disconnects from the fjage container.

        Pending receive(), request(), parameter and directory calls on other threads raise
        GatewayClosedError right away, and so do later ones. Later calls to send(), subscribe()
        and unsubscribe() return False. Messages already sent are written out if connected, which may
        take up to 2 seconds if the container is slow, and discarded otherwise. Calling close() again
        does nothing.
        """
        self._close(GatewayClosedError)

    @staticmethod
    def match_filter(filter: Union[Callable, Type[Message], Message, None], msg: Message) -> bool:
        if filter is None:
            return True
        if isinstance(filter, Message) and hasattr(filter, 'msgID'):
            return getattr(msg, 'inReplyTo', None) == filter.msgID
        if isinstance(filter, type):
            return isinstance(msg, filter)
        if callable(filter):
            try:
                return filter(msg)
            except Exception as e:
                logger.error(f"Error in filter function: {e}")
                return False
        return False


    # Internal helper methods
    def _retrieve_from_queue(self, filter: Union[Callable, Type[Message], Message, None]) -> Optional[Message]:
        if not self._queue:
            return None

        # No filter: return first message
        if filter is None:
            return self._queue.popleft()
        else:
            return self._queue.pop_first_matching(lambda m: Gateway.match_filter(filter, m))

    def _as_topic(self, topic: AgentID) -> AgentID:
        return topic if topic.is_topic() else AgentID(topic.get_name() + '__ntf', topic=True, owner=self)

    def _check_open(self) -> None:
        if self._closed.is_set():
            raise GatewayClosedError("Gateway is closed")

    def _close_error(self) -> FjageError:
        """Error for a call that was in progress when the gateway closed."""
        return self._close_cause("Connection lost" if self._close_cause is ConnectionLostError else "Gateway closed")

    def _close(self, cause: type[FjageError]) -> None:
        """Closes the gateway, unless already closed. Must be called without holding _tx_cond."""
        with self._close_lock:
            if self._closed.is_set():
                return
            self._close_cause = cause
            self._closed.set()
        self._cancel_pending()
        with self._tx_cond:
            self._tx_cond.notify_all()
            if cause is GatewayClosedError:
                self._tx_cond.wait_for(lambda: not (self._online and self._outbox), CLOSE_TIMEOUT)
            stalled = self._online and len(self._outbox) > 0
            self._outbox.clear()
        if self.is_connected() and not stalled:
            self._write(SIGN_OFF)
        self.connector.disconnect()  # also stops any pending reconnection

    def _cancel_pending(self) -> None:
        """Wakes every pending receive and directory call, which then raise _close_error()."""
        for receiver in self._pending_requests.pop_all():
            receiver.cancel()
        for chan in self._pending_actions.pop_all():
            chan.put(None)

    def _receive(self, msg_filter: Union[Callable, Type[Message], Message, None], timeout: int) -> Optional[Message]:
        lid = str(UUID7.generate())
        receiver = ChannelFilter(msg_filter)
        with self._rx_lock:
            msg = self._retrieve_from_queue(msg_filter)
            if msg is not None or timeout == self.NON_BLOCKING:
                return msg
            self._pending_requests[lid] = receiver
        try:
            # check after registering, since the gateway may have closed or the request been denied in between
            self._check_pending(msg_filter)
            msg = receiver.get(None if timeout == self.BLOCKING else timeout / 1000)
            if msg is None:
                self._check_pending(msg_filter)
                logger.warning(f"Receive timeout after {timeout} ms for filter {msg_filter}")
            return msg
        finally:
            self._pending_requests.pop(lid, None)

    def _check_pending(self, msg_filter: Union[Callable, Type[Message], Message, None]) -> None:
        if self._closed.is_set():
            raise self._close_error()
        if isinstance(msg_filter, Message) and msg_filter.msgID in self._denied:
            raise AuthFailureError(f"The master container denied {msg_filter}")

    def _msg_denied(self, msg_id: str) -> None:
        """Notes that the master denied a message, and wakes the call waiting for a reply to it."""
        self._denied.append(msg_id)
        receiver = self._pending_requests.pop_first(lambda _, r: r.awaits_reply_to(msg_id))
        if receiver:
            receiver.cancel()

    def _send_receivers(self, msg: Message) -> bool:
        receiver = self._pending_requests.pop_first(lambda _, r: r.tryput(msg))
        return receiver is not None

    def _msg_rx(self, strings: list) -> None:
        for string in strings:
            if self._closed.is_set():
                return
            logger.debug(f"<<< {string}")
            if string == '{"alive": true}':
                self._write('{"alive": true}')  # respond to alive messages to keep connection alive
                continue
            try:
                json_msg = JSONMessage(string, owner=self)
                if hasattr(json_msg, 'id') and json_msg.id in self._pending_actions:
                    chan = self._pending_actions.pop(json_msg.id, None)
                    if chan:
                        chan.put(json_msg)

                elif (json_msg.action == Actions.SEND.value and hasattr(json_msg, 'message') and isinstance(json_msg.message, Message)):
                    msg = json_msg.message
                    if msg.recipient == self.aid or msg.recipient in self._subscriptions:
                        # if not consumed by any of the receivers, then queue it
                        with self._rx_lock:
                            if not self._send_receivers(msg):
                                self._queue.append(msg) # deque will automatically discard oldest if full
                elif json_msg.action == Actions.SHUTDOWN.value:
                    logger.warning("Closing, as asked by the master container")
                    self._close(ConnectionLostError)
                elif json_msg.action is None:
                    if json_msg.auth is False:
                        self._msg_denied(json_msg.id)
                else:
                    rsp = JSONMessage()
                    rsp.id = json_msg.id
                    rsp.inResponseTo = json_msg.action
                    if json_msg.action == Actions.AGENTS.value:
                        rsp.agentIDs = [self.aid]
                        rsp.agentTypes = ['fjagepy.Gateway']
                        self._write(rsp.to_json())
                    elif json_msg.action == Actions.CONTAINS_AGENT.value:
                        rsp.answer = json_msg.agentID == self.aid
                        self._write(rsp.to_json())
                    elif json_msg.action == Actions.SERVICES.value:
                        rsp.services = []
                        self._write(rsp.to_json())
                    elif json_msg.action == Actions.AGENT_FOR_SERVICE.value:
                        rsp.agentID = None
                        self._write(rsp.to_json())
                    elif json_msg.action == Actions.AGENTS_FOR_SERVICE.value:
                        rsp.agentIDs = []
                        self._write(rsp.to_json())

            except Exception as e:
                logger.warning(f"Failed to parse JSONMessage: {e}")
                continue

    def _write(self, json_str: str) -> bool:
        """Writes to the current connection, if any, and returns whether it worked."""
        logger.debug(f">>> {json_str}")
        try:
            self.connector.send(json_str)
            return True
        except ConnectionError as e:
            logger.debug(f"Unable to send: {e}")
            return False

    def _msg_tx(self, json_msg: JSONMessage) -> bool:
        """Queues a JSONMessage to be written to the fjage container, now or once the gateway reconnects.

        Args:
            json_msg : message to send

        Returns:
            bool: False if the gateway is closed, True otherwise
        """
        json_str = json_msg.to_json()
        with self._tx_cond:
            if self._closed.is_set():
                return False
            # only bounded while reconnecting, or a burst of messages could overtake the writer and lose some
            while not self._online and len(self._outbox) >= MAX_OUTBOX_SIZE:
                logger.warning("Too many messages waiting to be sent, dropping the oldest")
                self._outbox.popleft()
            self._outbox.append(json_str)
            self._tx_cond.notify_all()
            return True

    def _write_loop(self) -> None:
        """Writes the watch list and the queued messages whenever connected, until the gateway closes."""
        while True:
            with self._tx_cond:
                self._tx_cond.wait_for(lambda: self._closed.is_set() or
                                       (self._online and (self._watch_changed or self._outbox)))
                if self._closed.is_set() and not (self._online and self._outbox):
                    return
                # the watch list goes first, or the container would not pass on replies to the messages
                watch = self._watch_changed
                if watch:
                    self._watch_changed = False
                    json_str = JSONMessage.createWantsMessagesFor(agentIDs=[*self._subscriptions, self.aid]).to_json()
                else:
                    json_str = self._outbox[0]
            # written without the lock, so that send() can go on queueing
            written = self._write(json_str)
            with self._tx_cond:
                if written:
                    # the message is gone already if the queue overflowed or was discarded
                    if not watch and self._outbox and self._outbox[0] is json_str:
                        self._outbox.popleft()
                    self._tx_cond.notify_all()
                    continue
                if self._closed.is_set():
                    self._outbox.clear()
                    self._tx_cond.notify_all()
                    return
                if watch:
                    self._watch_changed = True
                if self.connector.reconnects():
                    self._tx_cond.wait(WRITE_RETRY_DELAY)  # until we hear that the connection is lost
                    continue
            self._close(ConnectionLostError)
            return

    def _msg_tx_rx(self, json_msg: JSONMessage, timeout: Optional[int] = None) -> JSONMessage:
        """Sends a directory query and waits for its response.

        Args:
            json_msg : message to send
            timeout : timeout in milliseconds. Defaults to the directory timeout.

        Returns:
            JSONMessage: response message
        """
        if timeout is None:
            timeout = self._directory_timeout
        if not isinstance(timeout, int):
            raise ValueError("timeout must be an integer")

        self._check_open()
        chan = OneShotChannel[JSONMessage]()
        self._pending_actions[json_msg.id] = chan
        try:
            if not self._msg_tx(json_msg):
                raise self._close_error()
            rsp = chan.get(None if timeout == self.BLOCKING else timeout / 1000)
        finally:
            self._pending_actions.pop(json_msg.id, None)
        if rsp is None:
            if self._closed.is_set():
                raise self._close_error()
            raise FjageTimeoutError(f"No response to {json_msg.action} within {timeout} ms")
        if rsp.auth is False:
            raise AuthFailureError(f"The master container denied {json_msg.action}")
        return rsp

    def _update_watch(self) -> None:
        with self._tx_cond:
            self._watch_changed = True
            self._tx_cond.notify_all()

    def _on_connection(self, connected: bool) -> None:
        with self._tx_cond:
            self._online = connected
            self._watch_changed = connected  # the container starts each connection afresh
            self._tx_cond.notify_all()
        if not connected and not self.connector.reconnects():
            self._close(ConnectionLostError)  # does nothing if this is due to close()

    def isConnected(self) -> bool:
        """ Java style method name for is_connected()

        .. deprecated:: 2.0.0
            Use :py:meth:`~Gateway.is_connected` instead.
        """
        return self.is_connected()

    def is_connected(self) -> bool:
        """Returns True if the gateway is connected to the fjage container.

        Returns:
            bool: True if connected, False otherwise
        """
        return self.connector.is_connected()

    def __enter__(self) -> "Gateway":
        return self

    def __exit__(self, exc_type, exc_value, traceback) -> None:
        self.close()

    def __details__(self):
        return f"({self.connector.__details__()} connected={self.is_connected()})"

    def __str__(self) -> str:
        return f"Gateway{self.__details__()}"

    def _repr_pretty_(self, p, cycle):
        p.text(str(self) if not cycle else '...')

T = TypeVar("T")
class OneShotChannel(Generic[T]):
    def __init__(self):
        self._cond = threading.Condition()
        self._value: Optional[T] = None
        self._has_value = False

    def put(self, value: T) -> None:
        with self._cond:
            # overwrite if a value is still waiting
            self._value = value
            self._has_value = True
            self._cond.notify()

    def get(self, timeout: Optional[float] = None) -> Optional[T]:
        with self._cond:
            ok = self._cond.wait_for(lambda: self._has_value, timeout)
            if not ok:
                return None
            val = self._value
            self._value = None
            self._has_value = False
            return val

class ChannelFilter:
    def __init__(self, msg_filter: Union[Callable, Type[Message], Message, None]):
        self.channel = OneShotChannel[Optional[Message]]()
        self.msg_filter = msg_filter

    def get(self, timeout: Optional[float] = None) -> Optional[Message]:
        return self.channel.get(timeout)

    def cancel(self) -> None:
        self.channel.put(None)

    def awaits_reply_to(self, msg_id: str) -> bool:
        return isinstance(self.msg_filter, Message) and self.msg_filter.msgID == msg_id

    def tryput(self, msg: Message) -> bool:
        if Gateway.match_filter(self.msg_filter, msg):
            self.channel.put(msg)
            return True
        return False

class ThreadSafeDeque(MutableSequence):
    def __init__(self, iterable=None, maxlen=None):
        self._dq = deque(iterable or [], maxlen=maxlen)
        self._lock = threading.RLock()
        self.maxlen = maxlen

    # Basic length and indexing
    def __len__(self):
        with self._lock:
            return len(self._dq)

    def __getitem__(self, index):
        with self._lock:
            return self._dq[index]

    def __setitem__(self, index, value):
        with self._lock:
            self._dq[index] = value

    def __delitem__(self, index):
        with self._lock:
            del self._dq[index]

    # Insert is required by MutableSequence
    def insert(self, index, value):
        with self._lock:
            self._dq.insert(index, value)

    # Append/appendleft/pop/popleft
    def append(self, item):
        with self._lock:
            self._dq.append(item)

    def appendleft(self, item):
        with self._lock:
            self._dq.appendleft(item)

    def pop(self, index: int = -1):
        with self._lock:
            if index == -1:
                return self._dq.pop()
            item = self._dq[index]
            del self._dq[index]
            return item

    def popleft(self):
        with self._lock:
            return self._dq.popleft()

    # Extend operations
    def extend(self, iterable):
        with self._lock:
            self._dq.extend(iterable)

    def extendleft(self, iterable):
        with self._lock:
            self._dq.extendleft(iterable)

    # Rotation
    def rotate(self, n=1):
        with self._lock:
            self._dq.rotate(n)

    # Clear
    def clear(self):
        with self._lock:
            self._dq.clear()

    # Snapshot iteration
    def __iter__(self):
        with self._lock:
            return iter(list(self._dq))

    # Representations
    def __repr__(self):
        with self._lock:
            return f"{self.__class__.__name__}({list(self._dq)!r}, maxlen={self.maxlen})"

    def __str__(self):
        with self._lock:
            return str(list(self._dq))

    def pop_first_matching(self, predicate: Callable[[Any], bool]) -> Any | None:
        with self._lock:
            lst = list(self._dq)
            for i, item in enumerate(lst):
                if predicate(item):
                    item = lst.pop(i)
                    self._dq = deque(lst, maxlen=self.maxlen)
                    return item
            return None

class ThreadSafeDict(MutableMapping):
    def __init__(self, *args, **kwargs):
        self._dict = dict(*args, **kwargs)
        self._lock = threading.RLock()

    def __getitem__(self, k):
        with self._lock:
            return self._dict[k]

    def __setitem__(self, k, v):
        with self._lock:
            self._dict[k] = v

    def __delitem__(self, k):
        with self._lock:
            del self._dict[k]

    def __iter__(self):
        # iteration lock must be held externally if you want to delete safely
        with self._lock:
            for k in list(self._dict.keys()):  # copy keys to allow safe deletion
                yield k

    def __len__(self):
        with self._lock:
            return len(self._dict)

    def pop(self, k, *default):
        with self._lock:
            return self._dict.pop(k, *default)

    def pop_all(self) -> list:
        """Remove all items and return their values."""
        with self._lock:
            values = list(self._dict.values())
            self._dict.clear()
            return values

    def safe_iter(self, predicate):
        """Traverse and remove items matching predicate."""
        with self._lock:
            to_delete = [k for k, v in self._dict.items() if predicate(k, v)]
            for k in to_delete:
                del self._dict[k]
            return to_delete

    def pop_first(self, predicate):
      with self._lock:
          for k, v in list(self._dict.items()):
              if predicate(k, v):
                  del self._dict[k]
                  return v
      return None
