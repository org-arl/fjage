from __future__ import annotations

import logging
import operator
from typing import Optional, Any, TYPE_CHECKING

from .Errors import FjageError, FjageTimeoutError, ParameterUnavailableError, ProtocolError

if TYPE_CHECKING:
    from .Gateway import Gateway
    from .Message import Message, ParameterReq, ParameterRsp

logger = logging.getLogger(__name__)
logger.addHandler(logging.NullHandler())

# Default timeout for non-owned AgentIDs (in milliseconds)
DEFAULT_TIMEOUT = 1000

_FIELDS = ('name', 'owner', 'topic', 'index', '_timeout')

def _reported_params(rsp: ParameterRsp) -> dict[str, Any]:
    """Combine the first parameter, in rsp.param and rsp.value, with the others, in rsp.values."""
    params: dict[str, Any] = {}
    param = getattr(rsp, 'param', None)
    if param is not None:
        params[param] = getattr(rsp, 'value', None)  # the container may leave out a null value
    params.update(getattr(rsp, 'values', None) or {})
    return params

#   - Accessing unknown attributes performs a remote parameter GET; returns `None` on any failure.
#   - Assigning unknown attributes performs a remote parameter SET, ignoring any failure. None raises ValueError.
#   - Names starting with `_` are never parameters, so Python and IPython can probe for their hooks.
#   - Using `aid[index]` selects indexed parameters.
class AgentID:
    """
    An identifier for an agent or a topic. This can be used to send, receive messages,
    and set or get parameters on an agent or topic on the fjåge container. The AgentID is typically
    owned by a Gateway which is used to send and receive messages.

    The AgentID object can be used to set and get parameters on the agent using dot notation. For example,
    to get the value of a parameter named "param" on an agent represented by an AgentID object `aid`,
    you can use `value = aid.param`. To set the value of the parameter, you can use `aid.param = value`.
    If the parameter is indexed, you can use `aid[index].param` to refer to the indexed parameter.
    For example, `aid[1].param` refers to the first indexed parameter "param" of the agent.

    The dot notation gives `None` if the parameter cannot be read, and ignores failures to set it.
    Use `get()` and `set()` to have failures raised as errors.

    Args:
        name : name of the agent
        topic : True if this represents a topic. Defaults to False.
        owner : Gateway owner for this AgentID. Defaults to None.
    """

    def __init__(self, name: str, topic: bool = False, owner: Optional["Gateway"] = None) -> None:
        if not isinstance(name, str) or not name:
            raise ValueError("AgentID name must be a non-empty string")
        self.name = name
        self.topic = topic
        self.owner = owner
        self.index = -1  # for indexed parameters
        self._timeout = owner._timeout if owner else DEFAULT_TIMEOUT

    def get_name(self) -> str:
        """Gets the name of the agent or topic.

        Returns:
            str: name of agent or topic
        """
        return self.name

    def is_topic(self) -> bool:
        """Returns True if the agent id represents a topic.

        Returns:
            bool: True if the agent id represents a topic, False if it represents an agent
        """
        return self.topic

    def send(self, msg: Message) -> bool:
        """Sends a message to the agent represented by this id.

        Args:
            msg: message to send

        Returns:
            bool: result of the gateway's send(), or False if this AgentID has no owner
        """
        if self.owner is None:
            return False
        msg.recipient = self
        return self.owner.send(msg)

    def request(self, msg: Message, timeout: Optional[int] = None) -> Optional[Message]:
        """Sends a request to the agent represented by this id and waits for a response.

        Args:
            msg: request to send
            timeout (int, optional): timeout in milliseconds. Defaults to owner's timeout.

        Returns:
            Response message, or None on timeout

        Raises:
            ValueError: if this AgentID has no owner
            FjageError: as for :py:meth:`Gateway.request`
        """
        if self.owner is None:
            raise ValueError(f"Request to {self.name} not sent: AgentID has no owner")
        msg.recipient = self
        return self.owner.request(msg, self._timeout if timeout is None else timeout)

    def get(self, name: Optional[str] = None, index: Optional[int] = None, timeout: Optional[int] = None) -> Any:
        """Gets the value of a parameter of the agent, or of all its parameters.

        Args:
            name : name of the parameter, with or without its qualifier. Defaults to None, for all parameters.
            index : index for indexed parameters. Defaults to the index of this AgentID, which is -1 (no index)
                unless selected with `aid[index]`.
            timeout : timeout in milliseconds. Defaults to owner's timeout.

        Returns:
            value of the parameter, or a dictionary of all parameters and their values if no name is given

        Raises:
            ValueError: if name is not a non-empty string, index is not an integer, or this AgentID has no owner
            ParameterUnavailableError: if the response does not contain the parameter
            FjageTimeoutError: if the agent does not respond in time
            ProtocolError: if the response is not a ParameterRsp
            AuthFailureError: if the master container denies the request
        """
        req = self._parameter_req(index)
        if name is None:
            return _reported_params(self._request_params(req, timeout))
        self._check_name(name)
        return self._reported_value(name, self._request_params(req.get(name), timeout))

    def set(self, name: str, value: Any, index: Optional[int] = None, timeout: Optional[int] = None) -> Any:
        """Sets the value of a parameter of the agent.

        Args:
            name : name of the parameter, with or without its qualifier
            value : value to set, which cannot be None
            index : index for indexed parameters. Defaults to the index of this AgentID, which is -1 (no index)
                unless selected with `aid[index]`.
            timeout : timeout in milliseconds. Defaults to owner's timeout.

        Returns:
            value reported by the agent, which may differ from the value requested

        Raises:
            ValueError: if name is not a non-empty string, value is None, index is not an integer, or this
                AgentID has no owner
            ParameterUnavailableError: if the response does not contain the parameter
            FjageTimeoutError: if the agent does not respond in time
            ProtocolError: if the response is not a ParameterRsp
            AuthFailureError: if the master container denies the request
        """
        self._check_name(name)
        if value is None:
            raise ValueError("parameter value must not be None")  # the agent would take it as a get request
        return self._reported_value(name, self._request_params(self._parameter_req(index).set(name, value), timeout))

    @staticmethod
    def _check_name(name: Any) -> None:
        if isinstance(name, int):
            raise ValueError("parameter name must be a string. To give only an index, use index=...")
        if not isinstance(name, str) or not name:
            raise ValueError("parameter name must be a non-empty string")

    @staticmethod
    def _check_index(index: Any) -> int:
        try:
            if not isinstance(index, bool):
                return operator.index(index)  # also accepts numpy integers
        except TypeError:
            pass
        raise ValueError(f"parameter index must be an integer, not {index!r}")

    def _parameter_req(self, index: Optional[int]) -> ParameterReq:
        from .Message import ParameterReq
        return ParameterReq(index=self._check_index(self.index if index is None else index))

    def _request_params(self, req: ParameterReq, timeout: Optional[int] = None) -> ParameterRsp:
        from .Message import ParameterRsp
        rsp = self.request(req, timeout)
        if rsp is None:
            raise FjageTimeoutError(f"No response from {self.name} to a parameter request")
        if not isinstance(rsp, ParameterRsp):
            raise ProtocolError(f"Expected a ParameterRsp from {self.name}, but got {rsp}")
        return rsp

    def _reported_value(self, name: str, rsp: ParameterRsp) -> Any:
        params = _reported_params(rsp)
        if name in params:
            return params[name]
        for key, value in params.items():
            # names match with or without a qualifier, but not with a different one
            if ('.' in name) != ('.' in key) and name.rsplit('.', 1)[-1] == key.rsplit('.', 1)[-1]:
                return value
        raise ParameterUnavailableError(f"Parameter {name} is not available on {self.name}")

    def to_json(self) -> str:
        """Gets a JSON string representation of the agent id.

        Returns:
            str: JSON string representation of the agent id

        :meta private:
        """
        return ('#' if self.topic else '') + self.name

    @staticmethod
    def from_json(json_str: str, owner: Optional["Gateway"] = None) -> "AgentID":
        """Inflate the AgentID from a JSON string.

        Args:
            json_str : JSON string to be converted to an AgentID
            owner: Gateway owner for this AgentID. Defaults to None.

        Returns:
            AgentID: AgentID created from the JSON string

        :meta private:
        """

        json_str = json_str.strip()
        if json_str.startswith('#'):
            return AgentID(json_str[1:], topic=True, owner=owner)
        else:
            return AgentID(json_str, topic=False, owner=owner)

    def __eq__(self, other) -> bool:
        if not isinstance(other, AgentID):
            return False
        return (self.name == other.name) and (self.topic == other.topic)

    def __hash__(self) -> int:
        return hash(self.to_json())

    def __deepcopy__(self, memo) -> "AgentID":
        # An AgentID is a reference to an agent. Copying it must not copy its owner
        # gateway, or reach __getattr__, which would read a parameter of the agent.
        return self

    def __str__(self) -> str:
        """Gets a string representation of the agent id.

        Returns:
            str: string representation of the agent id
        """
        owner_str = f"Gateway({self.owner.__details__()})" if self.owner else 'none'
        return f"AgentID(name={self.name}, topic={self.topic}, owner={owner_str})"

    def _repr_pretty_(self, p, cycle) -> None:
        """Pretty print support for IPython/Jupyter."""
        if (self.owner is None) or (not self.owner.is_connected()):
            p.text(str(self) if not cycle else '...')
            return

        # Print a Java style Agent information
        try:
            rsp = self._request_params(self._parameter_req(None))
        except FjageError:
            p.text(str(self) if not cycle else '...')
            return
        params = _reported_params(rsp)
        if not params:
            p.text(str(self) if not cycle else '...')
            return

        if 'title' in params:
            p.text('<<< ' + str(params['title']) + ' >>>\n')
        else:
            p.text('<<< ' + str(self.name).upper() + ' >>>\n')
        if 'description' in params:
            p.text('\n' + str(params['description']) + '\n')

        # First we take all the parameters and sort them alphabetically
        param_names = sorted(params.keys())

        # Then we split them into lists based on the prefix. Everything before the
        # final dot is considered a section.
        sections: dict = {}
        for param in param_names:
            if '.' in param:
                section, subparam = param.rsplit('.', 1)
            elif param == 'title' or param == 'description':
                continue
            else:
                section, subparam = '', param
            if section not in sections:
                sections[section] = []
            sections[section].append((subparam, params[param], param))


        for section in sorted(sections.keys()):
            if section:
                p.text(f'\n[{section}]\n')
            for subparam, value, param in sections[section]:
                readonly = 'readonly' in rsp.__dict__ and isinstance(rsp.__dict__["readonly"], list) and param in rsp.__dict__["readonly"]
                p.text(f'  {subparam} {"=>" if readonly else "="} {value}\n')

    ## Magic methods to support syntactic sugar

    def __lshift__(self, msg) -> Optional[Message]:
        """ Supports sending messages through the << operator.
            Example: agent << msg will send the message msg to the agent represented by agent."""

        return self.request(msg)

    def __getitem__(self, index) -> AgentID:
        """ Supports indexed parameter access through the [] operator.
            Example: agent[1].param will refers to the first indexed parameter "param" of the agent."""

        # make a copy of this AgentID with the specified index
        new_aid = AgentID(self.name, topic=self.topic, owner=self.owner)
        new_aid.index = self._check_index(index)
        new_aid._timeout = self._timeout
        return new_aid

    # Magic methods to support dynamic parameter access using dot notation
    def __getattr__(self, param: str) -> Any:
        if param.startswith('_') or param in _FIELDS:
            raise AttributeError(f"'{type(self).__name__}' object has no attribute '{param}'")
        if self.owner is None:
            return None
        try:
            return self.get(param)
        except FjageError as e:
            logger.debug(f"Unable to get {param}: {e}")
            return None

    def __setattr__(self, param: str, value: Any) -> None:
        if param in _FIELDS:
            self.__dict__[param] = value
            return
        if param.startswith('_'):
            raise AttributeError(f"'{type(self).__name__}' object has no attribute '{param}'")
        if self.owner is None:
            return
        try:
            self.set(param, value)
        except FjageError as e:
            logger.debug(f"Unable to set {param}: {e}")
