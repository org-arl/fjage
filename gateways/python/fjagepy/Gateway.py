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
RECONNECT_DELAY = 1
RETRY_DELAY = 1
ALIVE = '{"alive": true}'
SIGN_OFF = '{"alive": false}'
WATCH_LIST = 'watch list'  # stands for the watch list at the time of writing
DEFAULT_REQUEST_TIMEOUT = 1000
DEFAULT_DIRECTORY_TIMEOUT = 6000
DEFAULT_DRAIN_TIMEOUT = 5000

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

    Outgoing messages are queued, up to 512 of them, and written in the background. Use gw.drain() to
    wait until they are written. gw.close() tries to write them before it disconnects.

    If an established connection is lost, the Gateway reconnects unless told not to. Queued messages
    are kept in the meantime, and pending calls keep waiting for their response.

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
        self._outbox: deque[str] = deque()  # messages to write, removed once written
        self._urgent: deque[str] = deque()  # the same, but written first and only for this connection
        self._queued = self._written = 0    # number of messages ever put in and written from the outbox
        self._syncs = 0                     # number of times the watch list was written on connecting
        self._online = False                # connected, as far as we know
        self._discarded = False             # closed, and nothing more will be written from the outbox
        self._tx = threading.Condition()    # guards the above, and is never held while writing
        self._write_lock = threading.RLock()  # held while writing, and taken before _tx
        self._rx_lock = threading.RLock()   # makes looking in the queue and waiting for a message one step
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
        threading.Thread(target=self._write_loop, daemon=True).start()

    def send(self, msg: Message) -> bool:
        """Sends a message to the fjage container.

        Queues the message and returns without waiting for it to be written. Use :py:meth:`drain` for that.

        Args:
            msg : message to send

        Returns:
            bool: True if the message was queued. False if the gateway is closed, the queue is full,
            or the message has no recipient. True does not guarantee delivery.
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
            Message or None: reply message, or None on timeout or if the outgoing queue is full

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
        # wait for the response from before the request is sent, or a pending receive() may get it
        lid = str(UUID7.generate())
        receiver = ChannelFilter(msg, is_request=True)
        self._pending_requests[lid] = receiver
        try:
            if self.send(msg):
                return self._wait(receiver, timeout)
            if self._closed.is_set():
                raise self._close_error()
            return None
        finally:
            self._pending_requests.pop(lid, None)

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
            bool: True if subscribed, including if it already was. False if the gateway is closed or the
            outgoing queue is full.
        """
        topic = self._as_topic(topic)
        with self._tx:
            if topic in self._subscriptions and not self._closed.is_set():
                return True
            if not self._can_queue():
                return False
            self._subscriptions.add(topic)
            self._queue_watch_list()
            return True

    def unsubscribe(self, topic: AgentID) -> bool:
        """Unsubscribes from the given topic.

        Returns:
            bool: True if unsubscribed, or False if there was no subscription, the gateway is closed
            or the outgoing queue is full
        """
        topic = self._as_topic(topic)
        with self._tx:
            if topic not in self._subscriptions or not self._can_queue():
                return False
            self._subscriptions.remove(topic)
            self._queue_watch_list()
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
        agentIDs = self._msg_tx_rx(JSONMessage.createAgentsForService(service=service), timeout).agentIDs
        if agentIDs is None:
            return []
        if not isinstance(agentIDs, list):
            raise ProtocolError("Response to agentsForService() does not contain a list of agentIDs")
        return agentIDs

    def drain(self, timeout: int = DEFAULT_DRAIN_TIMEOUT) -> bool:
        """Waits until the messages queued so far are written. If the gateway is reconnecting, waits for that too.

        Args:
            timeout : timeout in milliseconds, or BLOCKING. Defaults to 5000. Messages stay queued after a timeout.

        Returns:
            bool: True if the messages were all written, including by a close() on another thread. False on
            timeout, or if the gateway is closed. True does not guarantee delivery.
        """
        if not isinstance(timeout, int):
            raise ValueError("timeout must be an integer")
        with self._tx:
            if self._closed.is_set():
                return False
            last = self._queued
            # while reconnecting, subscriptions are not in the outbox, but sent on connecting
            syncs = self._syncs + (not self._online or WATCH_LIST in self._urgent)

            def written():
                return self._written >= last and self._syncs >= syncs

            self._tx.wait_for(lambda: self._discarded or written(),
                              None if timeout == self.BLOCKING else timeout / 1000)
            return written()

    def flush(self):
        """Clears the internal message queue."""
        self._queue.clear()

    def close(self):
        """Closes the gateway and disconnects from the fjage container.

        Pending receive(), request(), parameter and directory calls on other threads raise
        GatewayClosedError right away, and so do later ones. Later calls to send(), drain(), subscribe() and
        unsubscribe() return False. A pending drain() keeps waiting until its messages are written or
        discarded. Calling close() again does nothing.

        If connected, this first waits for the queued messages to be written. It gives up if the connection
        is lost, which includes the container not reading anything for 10 seconds. If not connected, queued
        messages are discarded. Call drain() first to wait for the connection.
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
        """Closes the gateway, unless already closed. If online, first waits for the outbox to be written."""
        with self._tx:
            if self._closed.is_set():
                return
            self._close_cause = cause
            self._closed.set()
            if self._online:
                self._outbox.append(SIGN_OFF)
            self._tx.notify_all()
        self._cancel_pending()
        try:
            with self._tx:
                self._tx.wait_for(lambda: not self._online or not self._outbox)
        finally:
            with self._tx:
                self._online = False
                self._outbox = deque()
                self._discarded = True
                self._tx.notify_all()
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
            if msg is not None:
                return msg
            if timeout == self.NON_BLOCKING:
                self._check_pending(receiver)
                return None
            self._pending_requests[lid] = receiver
        try:
            return self._wait(receiver, timeout)
        finally:
            self._pending_requests.pop(lid, None)

    def _wait(self, receiver: "ChannelFilter", timeout: int) -> Optional[Message]:
        """Waits for a message on a receiver that is in _pending_requests."""
        # the gateway may have closed before it was put there
        self._check_pending(receiver)
        msg = receiver.get(None if timeout == self.BLOCKING else timeout / 1000)
        if msg is None:
            self._check_pending(receiver)
            logger.warning(f"Receive timeout after {timeout} ms for filter {receiver.msg_filter}")
        return msg

    def _check_pending(self, receiver: "ChannelFilter") -> None:
        if self._closed.is_set():
            raise self._close_error()
        if receiver.denied:
            raise AuthFailureError(f"The master container denied {receiver.msg_filter}")

    def _msg_denied(self, msg_id: str) -> None:
        """Fails the request() calls for a message that the master denied."""
        while receiver := self._pending_requests.pop_first(lambda _, r: r.is_request and r.msg_filter.msgID == msg_id):
            receiver.denied = True
            receiver.cancel()

    def _deliver(self, msg: Message) -> None:
        # a request() gets its response, even if a receive() has been waiting for longer and also matches it
        if self._pending_requests.pop_first(lambda _, r: r.is_request and r.tryput(msg)):
            return
        with self._rx_lock:
            if not self._pending_requests.pop_first(lambda _, r: r.tryput(msg)):
                self._queue.append(msg)  # deque will automatically discard oldest if full

    def _msg_rx(self, strings: list) -> None:
        for string in strings:
            logger.debug(f"<<< {string}")
            if string == ALIVE:
                self._reply(ALIVE)  # respond to alive messages to keep connection alive
                continue
            if self._closed.is_set():
                continue  # but keep the connection alive while close() waits
            try:
                json_msg = JSONMessage(string, owner=self)
                if hasattr(json_msg, 'id') and json_msg.id in self._pending_actions:
                    chan = self._pending_actions.pop(json_msg.id, None)
                    if chan:
                        chan.put(json_msg)

                elif (json_msg.action == Actions.SEND.value and hasattr(json_msg, 'message') and isinstance(json_msg.message, Message)):
                    msg = json_msg.message
                    if msg.recipient == self.aid or msg.recipient in self._subscriptions:
                        self._deliver(msg)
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
                        self._reply(rsp.to_json())
                    elif json_msg.action == Actions.CONTAINS_AGENT.value:
                        rsp.answer = json_msg.agentID == self.aid
                        self._reply(rsp.to_json())
                    elif json_msg.action == Actions.SERVICES.value:
                        rsp.services = []
                        self._reply(rsp.to_json())
                    elif json_msg.action == Actions.AGENT_FOR_SERVICE.value:
                        rsp.agentID = None
                        self._reply(rsp.to_json())
                    elif json_msg.action == Actions.AGENTS_FOR_SERVICE.value:
                        rsp.agentIDs = []
                        self._reply(rsp.to_json())

            except Exception as e:
                logger.warning(f"Failed to parse JSONMessage: {e}")
                continue

    def _can_queue(self) -> bool:
        """Whether the outbox takes another message. Must be called with _tx held."""
        if self._closed.is_set():
            return False
        if len(self._outbox) >= MAX_OUTBOX_SIZE:
            logger.warning("Too many messages waiting to be sent")
            return False
        return True

    def _enqueue(self, json_str: str) -> None:
        """Puts a message in the outbox. Must be called with _tx held."""
        self._outbox.append(json_str)
        self._queued += 1
        self._tx.notify_all()

    def _msg_tx(self, json_msg: JSONMessage) -> bool:
        """Queues a JSONMessage for the fjage container, and returns False if the gateway is closed or the queue full."""
        json_str = json_msg.to_json()
        with self._tx:
            if not self._can_queue():
                return False
            self._enqueue(json_str)
            return True

    def _reply(self, json_str: str) -> None:
        """Answers the master container, ahead of the messages in the outbox."""
        with self._tx:
            if json_str not in self._urgent and len(self._urgent) < MAX_OUTBOX_SIZE:
                self._urgent.append(json_str)
                self._tx.notify_all()

    def _write_loop(self) -> None:
        """Background thread that writes the queued messages while online, until the gateway is closed."""
        while True:
            with self._tx:
                self._tx.wait_for(lambda: self._closed.is_set() or (self._online and (self._urgent or self._outbox)))
            with self._write_lock:
                # going offline takes _write_lock too, so this cannot end up on the next connection
                with self._tx:
                    queue = self._urgent or self._outbox
                    if not self._online or not queue:
                        if self._closed.is_set():
                            return
                        continue
                    line = queue[0]
                written = self._write(self._watch_list() if line is WATCH_LIST else line)
                with self._tx:
                    if written:
                        queue.popleft()
                        if queue is self._outbox:
                            self._written += 1
                        elif line is WATCH_LIST:
                            self._syncs += 1
                    elif self._closed.is_set() or not self.connector.reconnects():
                        self._online = False  # give up
                    self._tx.notify_all()
            if line is SIGN_OFF:
                return
            if not written:
                if not self.connector.reconnects():
                    self._close(ConnectionLostError)
                with self._tx:
                    self._tx.wait_for(lambda: self._closed.is_set() or not self._online, RETRY_DELAY)

    def _write(self, json_str: str) -> bool:
        """Writes to the current connection, if any, and returns whether it worked."""
        logger.debug(f">>> {json_str}")
        try:
            self.connector.send(json_str)
            return True
        except Exception as e:
            logger.debug(f"Unable to send: {e}")
            return False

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
            queued = self._msg_tx(json_msg)
            rsp = chan.get(None if timeout == self.BLOCKING else timeout / 1000) if queued else None
        finally:
            self._pending_actions.pop(json_msg.id, None)
        if rsp is None:
            if self._closed.is_set():
                raise self._close_error()
            raise FjageTimeoutError(f"No response to {json_msg.action} within {timeout} ms" if queued else
                                    f"Unable to send {json_msg.action}, as the outgoing queue is full")
        if rsp.auth is False:
            raise AuthFailureError(f"The master container denied {json_msg.action}")
        return rsp

    def _watch_list(self) -> str:
        with self._tx:
            return JSONMessage.createWantsMessagesFor(agentIDs=[*self._subscriptions, self.aid]).to_json()

    def _queue_watch_list(self) -> None:
        if self._online:  # else it is sent on reconnecting
            self._enqueue(WATCH_LIST)

    def _on_connection(self, connected: bool) -> None:
        if connected:
            with self._tx:
                self._online = not self._closed.is_set()
                # the container starts each connection afresh, and only passes on replies to agents in the watch list
                self._urgent.appendleft(WATCH_LIST)
                self._tx.notify_all()
            return
        with self._write_lock, self._tx:
            self._online = False
            self._urgent.clear()
            self._tx.notify_all()
        if not self.connector.reconnects():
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
    def __init__(self, msg_filter: Union[Callable, Type[Message], Message, None], is_request: bool = False):
        self.is_request = is_request
        self.denied = False
        self.channel = OneShotChannel[Optional[Message]]()
        self.msg_filter = msg_filter

    def get(self, timeout: Optional[float] = None) -> Optional[Message]:
        return self.channel.get(timeout)

    def cancel(self) -> None:
        self.channel.put(None)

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
