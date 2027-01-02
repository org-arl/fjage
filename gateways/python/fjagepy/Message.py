from __future__ import annotations

import copy
import logging
import keyword
import numbers
import sys
from typing import Callable, ClassVar, Iterable, Optional, Any, Dict, TYPE_CHECKING, get_type_hints

from .AgentID import AgentID
from .Performative import Performative
from .Utils import UUID7

if TYPE_CHECKING:
    from .Gateway import Gateway

logger = logging.getLogger(__name__)
logger.addHandler(logging.NullHandler())

_MESSAGE_REGISTRY: Dict[str, type["Message"]] = {}
_NUMPY_AVAILABLE:bool = False
_COMPLEX_TYPES: tuple[type, ...] = (complex,)

# Attempt to import numpy for array handling
# If numpy is not available, we don't need to
# handle numpy arrays in Message
try:
    import numpy # type: ignore[import-not-found]
    _NUMPY_AVAILABLE = True
    _COMPLEX_TYPES = (complex, numpy.complexfloating)

    def _serialize_numpy_array(value: numpy.ndarray, key: str, props: Dict):
        """Convert a numpy array to a JSON-serializable dict, mark complex arrays."""
        if numpy.iscomplexobj(value):
            props[f"{key}__isComplex"] = True
            return numpy.vstack((value.real, value.imag)).reshape((-1,), order='F').tolist()
        return value.tolist()

except ImportError:
    _NUMPY_AVAILABLE = False

def _is_complex_list(value: Any) -> bool:
    """Check for a list of numbers of which at least one is complex."""
    return (isinstance(value, (list, tuple)) and any(isinstance(v, _COMPLEX_TYPES) for v in value)
            and all(isinstance(v, numbers.Number) for v in value))

def _encode_fields(fields: Dict[Any, Any]) -> Dict[Any, Any]:
    """Convert values to their JSON form, and mark complex arrays with an additional `__isComplex` field."""
    props: Dict[Any, Any] = {}
    for key, value in fields.items():
        if hasattr(value, "to_json") and callable(getattr(value, "to_json")):
            props[key] = value.to_json()
        elif _NUMPY_AVAILABLE is True and isinstance(value, numpy.ndarray):
            props[key] = _serialize_numpy_array(value, key, props)
        elif _is_complex_list(value):
            props[f"{key}__isComplex"] = True
            props[key] = [float(x) for v in value for x in (v.real, v.imag)]
        elif isinstance(value, dict):
            props[key] = _encode_fields(value)
        elif isinstance(value, (list, tuple)) and any(isinstance(v, dict) for v in value):
            props[key] = [_encode_fields(v) if isinstance(v, dict) else v for v in value]  # e.g. ParameterReq.requests
        else:
            props[key] = value
    return props

def _decode_complex(value: list) -> list:
    return [complex(value[i], value[i + 1]) for i in range(0, len(value), 2)] if len(value) % 2 == 0 else value

def _decode_nested(value: Any) -> Any:
    """Decode complex arrays in dicts, and in lists of dicts, as encoded by _encode_fields()."""
    if isinstance(value, list) and any(isinstance(v, dict) for v in value):
        return [_decode_nested(v) for v in value]
    if not isinstance(value, dict):
        return value
    flags = {f"{k}__isComplex" for k, v in value.items() if isinstance(v, list)} & value.keys()
    return {k: _decode_complex(v) if f"{k}__isComplex" in flags and value[f"{k}__isComplex"] else _decode_nested(v)
            for k, v in value.items() if k not in flags}

def _normalize_field_name(name: str) -> str:
    """
    Normalize a field name by stripping trailing underscores from Python keywords.
    """
    if not name.startswith('_') and name.endswith('_') and keyword.iskeyword(name[:-1]):
        return name[:-1]
    return name


def register_message(class_name: str, message_class: type["Message"]) -> type["Message"]:
    """Register a Message subclass under its wire class name.

    The class is registered under both the given name and its unqualified
    short name, and serializes with the given name as its ``clazz``.
    """
    if not isinstance(class_name, str) or not class_name:
        raise TypeError('class_name must be a non-empty string')
    if not isinstance(message_class, type) or not issubclass(message_class, Message):
        raise TypeError('message_class must be a Message subclass')
    for name in {class_name, class_name.split('.')[-1]}:
        existing = _MESSAGE_REGISTRY.get(name)
        if existing is not None and existing is not message_class:
            logger.warning("Overriding message class registered as '%s': %s -> %s", name, existing, message_class)
        _MESSAGE_REGISTRY[name] = message_class
    message_class.__clazz__ = class_name
    return message_class

def _message_clazz(class_: type["Message"]) -> str:
    clazz_name = class_.__dict__.get('__clazz__')
    if isinstance(clazz_name, str) and clazz_name:
        return clazz_name
    if class_ is Message:
        return "org.arl.fjage.Message"
    return class_.__name__

# Fields set by Message.__init__ itself, which subclasses cannot give class defaults
_RESERVED_FIELDS = ('msgID', 'sender', 'recipient', 'inReplyTo', 'sentAt')

def _own_annotation_names(class_: type) -> Iterable[str]:
    """Names of the fields annotated on the class itself. Names that are not defined at runtime are allowed."""
    if sys.version_info >= (3, 14):
        import annotationlib
        return annotationlib.get_annotations(class_, format=annotationlib.Format.FORWARDREF)
    return class_.__dict__.get('__annotations__', {})

def _instantiate_message(class_: type["Message"]) -> "Message":
    try:
        return class_()
    except TypeError:
        instance = class_.__new__(class_)
        if isinstance(instance, Message):
            Message.__init__(instance)
        return instance

class Message:
    """Base class for messages transmitted by one agent to another."""
    msgID: str
    perf: Performative
    sender: Optional[AgentID]
    recipient: Optional[AgentID]
    inReplyTo: Optional[str]
    sentAt: Optional[int]
    __clazz__: str
    __field_defaults__: ClassVar[Dict[str, Any]] = {}

    def __init_subclass__(cls, **kwargs):
        super().__init_subclass__(**kwargs)
        for name in _RESERVED_FIELDS:
            if name in cls.__dict__:
                raise TypeError(f"{cls.__name__}.{name} is set by Message and cannot have a class default")
        defaults = dict(getattr(cls, '__field_defaults__', {}))
        for name in _own_annotation_names(cls):
            if not name.startswith('_') and name in cls.__dict__:
                defaults[name] = cls.__dict__[name]
        cls.__field_defaults__ = defaults

    def __init__(self, in_reply_to_msg: Optional["Message"] = None,
                 perf: Optional[Performative] = None, **kwargs):
        if in_reply_to_msg is not None and not isinstance(in_reply_to_msg, Message):
            raise TypeError(f"in_reply_to_msg must be a Message, not {type(in_reply_to_msg).__name__}. "
                            "Pass message fields as keyword arguments.")
        if perf is not None and not isinstance(perf, Performative):
            raise TypeError(f"perf must be a Performative, not {type(perf).__name__}. "
                            "Pass message fields as keyword arguments.")
        self.__clazz__ = _message_clazz(type(self))
        # Copy class-level field defaults onto the instance, unless a subclass __init__ already set them
        for name, value in type(self).__field_defaults__.items():
            if _normalize_field_name(name) not in self.__dict__:
                setattr(self, name, copy.deepcopy(value))
        self.msgID = str(UUID7.generate())
        self.perf = (perf or getattr(type(self), 'perf', None)
                     or (Performative.REQUEST if self.__clazz__.endswith('Req') else Performative.INFORM))
        self.sender: Optional[AgentID] = None
        self.recipient: Optional[AgentID] = in_reply_to_msg.sender if in_reply_to_msg else None
        self.inReplyTo: Optional[str] = in_reply_to_msg.msgID if in_reply_to_msg else None
        self.sentAt: Optional[int] = None

        # Set extra kwargs
        for k, v in kwargs.items():
            setattr(self, k, v)

    def __getattr__(self, name):
        # Deal with attributes that are keywords in Python
        # by allowing them to be accessed with  a trailing underscore
        # e.g., msg.from --> msg.from_
        normalized_name = _normalize_field_name(name)
        if normalized_name != name:
            return getattr(self, normalized_name)
        raise AttributeError(f"'{type(self).__name__}' object has no attribute '{name}'")

    def __setattr__(self, name, value):
        object.__setattr__(self, _normalize_field_name(name), value)

    def to_json(self) -> Dict[str, Any]:
        """Convert the message to a JSON-serializable dict.

        :meta private:
        """
        props = _encode_fields({_normalize_field_name(k): v for k, v in self.__dict__.items() if not k.startswith("_")})
        return {"clazz": self.__clazz__, "data": props}

    @classmethod
    def from_json(cls, json_obj: Dict[str, Any], owner: Optional["Gateway"] = None) -> Optional["Message"]:
        """Inflate a Message or subclass from a JSON object.

        Registered classes are inflated as their Python type. Unknown classes
        are inflated as Message instances and retain their wire class name and
        fields. Malformed objects return None.

        :meta private:
        """
        if "clazz" not in json_obj or "data" not in json_obj:
            logger.debug(f"Invalid JSON object for Message deserialization: {json_obj}, {type(json_obj)}")
            return None

        qclazz = json_obj["clazz"]

        registered_cls = _MESSAGE_REGISTRY.get(qclazz)
        rv_cls = registered_cls or Message

        rv = _instantiate_message(rv_cls)
        if registered_cls is None:
            rv.__clazz__ = qclazz

        try:
            hints = get_type_hints(rv_cls)
        except NameError as e:
            raise NameError(f"{rv_cls.__name__} is not fully defined: field annotations must be resolvable at runtime ({e})") from e

        for key, value in json_obj["data"].items():
            normalized_key = _normalize_field_name(key)
            if normalized_key in ("sender", "recipient") and isinstance(value, str):
                setattr(rv, normalized_key, AgentID.from_json(value, owner=owner))
            elif hints.get(normalized_key) == Optional[AgentID] and isinstance(value, str):
                setattr(rv, normalized_key, AgentID.from_json(value, owner=owner))
            elif normalized_key == "perf" and isinstance(value, str):
                setattr(rv, normalized_key, Performative(value))
            elif isinstance(value, list) and f"{key}__isComplex" in json_obj["data"]:
                setattr(rv, normalized_key, _decode_complex(value) if json_obj["data"][f"{key}__isComplex"] else value)
            elif key.endswith('__isComplex'):
                continue
            else:
                setattr(rv, normalized_key, _decode_nested(value))
        return rv

    def __str__(self) -> str:
        p = self.perf.value if self.perf else 'MESSAGE'
        if self.__clazz__ == 'org.arl.fjage.Message':
            return p
        content = []
        for k, v in self.__dict__.items():
            if k.startswith('__') or k == 'sender' or k == 'recipient' or k == 'msgID' or k == 'perf' or k == 'inReplyTo':
                # Skip internal and common fields
                pass
            elif v is None or (isinstance(v, (list, dict)) and len(v) == 0):
                # Skip None or empty fields
                pass
            elif k == 'signal':
                if type(v) is list or (hasattr(v, '__len__') and type(v).__name__ == 'ndarray'): # numpy array
                    content.append(f"{k}=({len(v)} samples)")
            elif k == 'data':
                if type(v) is list or (hasattr(v, '__len__') and type(v).__name__ == 'ndarray'): # numpy array
                    content.append(f"{k}=({len(v)} bytes)")
            else:
                content.append(f"{k}={v}")
        if not content:
            return f"{self.__clazz__.split('.')[-1]}:{p}"
        else:
            return f"{self.__clazz__.split('.')[-1]}:{p}[" + (', '.join(content)) + ']'

    def _repr_pretty_(self, p, cycle):
        p.text(str(self) if not cycle else '...')


class GenericMessage(Message):
    def __init__(self):
        super().__init__()
        self.__clazz__ = "org.arl.fjage.GenericMessage"


def message(class_name: str) -> Callable[[type[Message]], type[Message]]:
    """Decorator to register a Message subclass for JSON inflation.

    The class must be registered under a fully qualified wire name, for example
    ``@message('org.example.MyMessage')``.
    """
    if not is_qualified_class_name(class_name):
        raise TypeError('class_name must be a fully qualified class name')

    def decorator(class_: type["Message"]) -> type["Message"]:
        if not isinstance(class_, type) or not issubclass(class_, Message):
            raise TypeError('@message can only be used with Message subclasses')
        return register_message(class_name, class_)

    return decorator

def _update_attributes(obj: Any, kwargs: Dict[str, Any]) -> None:
    for key, value in kwargs.items():
        setattr(obj, _normalize_field_name(key), value)

def _short(p):
    if p is None:
        return None
    return p.split('.')[-1]

def _value(v):
    if isinstance(v, dict):
        if 'clazz' in v:
            if v['clazz'] == 'java.util.Date':
                return v['data']
            if v['clazz'] == 'java.util.ArrayList':
                return v['data']
            if v['clazz'] == 'org.arl.fjage.AgentID':
                return AgentID(v['data'])
            p = _GenericObject()
            p.__dict__.update(v)
            return p
        if 'data' in v:
            return v['data']
    return v

def is_qualified_class_name(name: str) -> bool:
    """Check if a class name is fully qualified (contains at least one dot)."""
    return isinstance(name, str) and '.' in name and not any(not part for part in name.split('.'))

class _GenericObject:
    def __init__(self, **kwargs):
        _update_attributes(self, kwargs)

    def __str__(self):
        return self.__dict__['clazz'] + '(...)'

    def _repr_pretty_(self, p, cycle):
        p.text(str(self) if not cycle else '...')

@message('org.arl.fjage.param.ParameterReq')
class ParameterReq(Message):
    index: int = -1
    requests: list[dict] = []
    param: Optional[str] = None
    value: Optional[Any] = None

    def get(self, param: str):
        """ Request a parameter by name.

        Args:
            param : name of the parameter to request
        """

        if (self.param is None):
            self.param = param
        else:
            self.requests.append({'param': param})
        return self

    def set(self, param: str, value):
        """ Set a parameter value.

        Args:
            param : name of the parameter to set
            value : value to set the parameter to
        """
        if (self.param is None) and (self.value is None):
            self.param = param
            self.value = value
        else:
            self.requests.append({'param': param, 'value': value})
        return self

    def __str__(self):
        p = ''
        if 'param' in self.__dict__ and self.param is not None:
            p += _short(str(self.param)) + ':' + (str(_value(self.value)) if self.value is not None else '?') + ' '
        if 'requests' in self.__dict__ and self.requests is not None:
            if len(self.requests) > 0:
                p += ', '.join([_short(str(v['param'])) + ':' + (str(_value(v['value'])) if 'value' in v and v['value'] is not None else '?') for v in self.requests])
        return self.__class__.__name__ + ':' + self.perf.value + '[' + (('index:' + str(self.index) + ' ') if self.index >= 0 else '') + p.strip() + ']'

    def _repr_pretty_(self, p, cycle):
        p.text(str(self) if not cycle else '...')

@message("org.arl.fjage.param.ParameterRsp")
class ParameterRsp(Message):
    index: int = -1
    values: Optional[dict] = {}
    param: Optional[str]
    value: Optional[Any]

    def get(self, param:str):# -> Any | AgentID | _GenericObject | dict | Any | None:
        """Get the value of a parameter by name from the response.

        Args:
            param : name of the parameter to get

        Returns:
            value of the parameter, or None if not found

        """
        if 'param' in self.__dict__ and self.param == param:
            return _value(self.value)
        if 'values' in self.__dict__ and self.values is not None:
            if param in self.values:
                return _value(self.values[param])
        if 'param' in self.__dict__ and _short(self.param) == param:
            return _value(self.value)
        if 'values' not in self.__dict__:
            return None
        if self.values is not None:
            for v in self.values:
                if _short(v) == param:
                    return _value(self.values[v])
        return None

    def parameters(self) -> dict[str, Any]:
        """Get all parameters in the response as a dictionary."""
        if 'values' in self.__dict__ and self.values is not None:
            p = self.values.copy()
        else:
            p = {}
        if 'param' in self.__dict__:
            p[self.param] = self.value
        for k in p:
            if isinstance(p[k], dict):
                p[k] = _value(p[k])
        return p

    def __str__(self):
        p = ''
        if 'param' in self.__dict__ and self.param is not None and 'value' in self.__dict__:
            p += _short(str(self.param)) + ':' + (str(_value(self.value))) + ' '
        if 'values' in self.__dict__ and self.values is not None:
            if len(self.values) > 0:
                p += ', '.join([_short(str(k)) + ':' + str(_value(v)) for k, v in self.values.items()])
        return self.__class__.__name__ + ':' + self.perf.value + '[' + (('index:' + str(self.index) + ' ') if self.index >= 0 else '') + p.strip() + ']'

    def _repr_pretty_(self, p, cycle):
        p.text(str(self) if not cycle else '...')

@message('org.arl.fjage.shell.PutFileReq')
class PutFileReq(Message):
    filename: Optional[str] = None
    contents: Optional[list[int]] = None
    offset: int = 0


@message('org.arl.fjage.shell.DeleteFileReq')
class DeleteFileReq(Message):
    filename: Optional[str] = None


@message('org.arl.fjage.shell.GetFileReq')
class GetFileReq(Message):
    filename: Optional[str] = None
    offset: int = 0
    length: int = 0


@message('org.arl.fjage.shell.ShellExecReq')
class ShellExecReq(Message):
    command: Optional[str] = None
    script: Optional[str] = None
    scriptArgs: Optional[list[str]] = None
    ans: bool = False


@message('org.arl.fjage.shell.GetFileRsp')
class GetFileRsp(Message):
    filename: Optional[str] = None
    offset: int = 0
    contents: Optional[list[int]] = None
    directory: bool = False
