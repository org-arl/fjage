import inspect
import sys
from typing import Any, Optional

import pytest

from fjagepy import Gateway, Message, AgentID, Performative, message
from fjagepy import ParameterReq, ParameterRsp, GetFileReq, GetFileRsp


@message('org.arl.fjage.test.DecoratedMessage')
class DecoratedMessage(Message):
    pass


@message('org.arl.fjage.test.DecoratedReq')
class DecoratedReq(Message):
    def __init__(self, value=None):
        super().__init__()
        self.value = value


@message('org.arl.fjage.test.RequiredArgsMessage')
class RequiredArgsMessage(Message):
    def __init__(self, token):
        super().__init__()
        self.token = token

def test_message_construction():
    """Message should be constructable."""
    msg = Message()
    assert isinstance(msg, Message)

def test_message_unique_id():
    """Message should have a unique ID."""
    msg1 = Message()
    msg2 = Message()
    assert msg1.msgID != msg2.msgID

def test_message_serialization():
    """Message should serialize and deserialize back identically."""
    msg = Message()
    msg.id = "123"
    msg.clazz = "org.arl.fjage.Message"
    msg.perf = Performative.INFORM
    msg.sender = AgentID("agent1")
    msg.recipient = AgentID("agent2")

    js = msg.to_json()
    msg2 = Message.from_json(js)

    assert msg2.id == msg.id
    assert msg2.clazz == msg.clazz
    assert msg2.perf == msg.perf
    assert msg2.sender == msg.sender
    assert msg2.recipient == msg.recipient


def test_base_message_serializes_with_qualified_name():
    assert Message().to_json()['clazz'] == 'org.arl.fjage.Message'


def test_unregistered_message_subclass_serializes_with_class_name():
    class UnregisteredMessage(Message):
        pass

    assert UnregisteredMessage().to_json()['clazz'] == 'UnregisteredMessage'


def test_gateway_send_rejects_non_message():
    with pytest.raises(ValueError, match='msg must be a Message'):
        Gateway.send(object.__new__(Gateway), object())


def test_gateway_register_message_serializes_and_inflates_registered_class():
    """Gateway.register_message should use the registered name in both directions."""
    class RegisteredReq(Message):
        pass

    registered = Gateway.register_message('org.arl.fjage.test.RegisteredReq', RegisteredReq)
    outgoing = registered(value=7)
    incoming = Message.from_json(outgoing.to_json())

    assert registered is RegisteredReq
    assert outgoing.__clazz__ == 'org.arl.fjage.test.RegisteredReq'
    assert outgoing.perf == Performative.REQUEST
    assert isinstance(incoming, RegisteredReq)
    assert incoming.value == 7


def test_register_message_keeps_qualified_names_and_updates_unqualified_name():
    """Qualified names should stay distinct while the latest short name wins."""
    FirstFoo = type('TestFoo', (Message,), {})
    SecondFoo = type('TestFoo', (Message,), {})

    Gateway.register_message('a.TestFoo', FirstFoo)
    Gateway.register_message('b.TestFoo', SecondFoo)

    assert isinstance(Message.from_json({'clazz': 'a.TestFoo', 'data': {}}), FirstFoo)
    assert isinstance(Message.from_json({'clazz': 'b.TestFoo', 'data': {}}), SecondFoo)
    assert isinstance(Message.from_json({'clazz': 'TestFoo', 'data': {}}), SecondFoo)
    assert Message.from_json({'clazz': 'TestFoo', 'data': {}}).to_json()['clazz'] == 'b.TestFoo'
    unknown = Message.from_json({'clazz': 'c.TestFoo', 'data': {}})
    assert type(unknown) is Message
    assert unknown.__clazz__ == 'c.TestFoo'


def test_gateway_register_message_rejects_invalid_arguments():
    """Gateway.register_message should require a name and a Message subclass."""
    with pytest.raises(TypeError, match='class_name'):
        Gateway.register_message('', Message)
    with pytest.raises(TypeError, match='fully qualified'):
        Gateway.register_message('Invalid', Message)
    with pytest.raises(TypeError, match='fully qualified'):
        Gateway.register_message('org..Invalid', Message)
    with pytest.raises(TypeError, match='message_class'):
        Gateway.register_message('org.arl.fjage.test.Invalid', object)


def test_register_message_is_not_exported_from_fjagepy():
    import fjagepy

    assert not hasattr(fjagepy, 'register_message')


def test_messageclass_is_removed():
    """MessageClass was removed in favour of @message and Gateway.register_message."""
    import fjagepy

    assert not hasattr(fjagepy, 'MessageClass')


def test_message_encode_numpy_array():
    """Message should encode numpy arrays correctly."""
    np = pytest.importorskip("numpy")
    arr = np.array([1, 2, 3])
    msg = Message()
    msg.data = arr
    js = msg.to_json()
    assert 'data__isComplex' not in js['data']
    assert (js['data']['data'] == [1, 2 ,3])

def test_message_encode_complex_array():
    """Message should encode complex arrays correctly."""
    np = pytest.importorskip("numpy")
    arr = np.array([1+2j, 3+4j, 5+6j])
    msg = Message()
    msg.data = arr
    js = msg.to_json()
    assert 'data__isComplex' in js['data']
    assert js['data']['data__isComplex'] is True
    assert (js['data']['data'] == [1, 2 ,3 ,4 ,5 ,6])

def test_message_decode_complex_array():
    """Message should decode complex arrays correctly."""
    js = {"clazz": "org.arl.fjage.Message", "data": { "signal" : [1,2,3,4,5,6], "signal__isComplex": True }}
    msg = Message.from_json(js)
    assert isinstance(msg.signal, list)
    assert msg.signal == [1+2j, 3+4j, 5+6j]


def test_message_runtime_assignment_normalizes_keyword_fields():
    """Message should store Python-safe keyword names using wire names."""
    msg = Message()
    msg.from_ = "alpha"

    assert msg.from_ == "alpha"
    assert getattr(msg, 'from') == "alpha"
    assert 'from' in msg.__dict__
    assert 'from_' not in msg.__dict__


def test_message_to_json_serializes_python_safe_keyword_fields():
    """Message should serialize Python-safe keyword names to canonical wire names."""
    msg = Message(from_="alpha")

    js = msg.to_json()

    assert js['data']['from'] == 'alpha'
    assert 'from_' not in js['data']


def test_message_from_json_normalizes_canonical_keyword_fields():
    """Message should expose canonical wire keyword names via Python-safe accessors."""
    js = {"clazz": "org.arl.fjage.Message", "data": {"from": "alpha"}}

    msg = Message.from_json(js)

    assert msg is not None
    assert msg.from_ == 'alpha'
    assert getattr(msg, 'from') == 'alpha'
    assert 'from' in msg.__dict__
    assert 'from_' not in msg.__dict__


def test_message_keyword_field_round_trip_uses_wire_name():
    """Message keyword fields should round-trip through JSON using canonical wire names."""
    outgoing = Message(from_="alpha")

    incoming = Message.from_json(outgoing.to_json())

    assert incoming is not None
    assert incoming.from_ == 'alpha'
    assert getattr(incoming, 'from') == 'alpha'


def test_message_decorator_registers_external_class():
    """@message should register decorated classes for inflation."""
    assert DecoratedMessage.__clazz__ == 'org.arl.fjage.test.DecoratedMessage'
    assert DecoratedMessage().to_json()['clazz'] == 'org.arl.fjage.test.DecoratedMessage'
    js = {"clazz": "org.arl.fjage.test.DecoratedMessage", "data": {"value": 7}}
    msg = Message.from_json(js)
    assert isinstance(msg, DecoratedMessage)
    assert msg.value == 7


def test_message_decorator_requires_fully_qualified_name():
    class BareMessage(Message):
        pass

    with pytest.raises(TypeError, match='fully qualified'):
        message(BareMessage)
    with pytest.raises(TypeError, match='fully qualified'):
        message('BareMessage')


def test_register_message_does_not_register_python_class_name_as_alias():
    class LocalMessage(Message):
        pass

    Gateway.register_message('org.arl.fjage.WireMessage', LocalMessage)

    msg = Message.from_json({'clazz': 'LocalMessage', 'data': {'value': 12}})
    assert type(msg) is Message
    assert msg.__clazz__ == 'LocalMessage'
    assert msg.value == 12


def test_message_decorator_sets_registered_clazz_and_perf():
    """@message should apply the registered clazz to new instances."""
    msg = DecoratedReq(value=9)
    assert msg.__clazz__ == 'org.arl.fjage.test.DecoratedReq'
    assert msg.perf == Performative.REQUEST


def test_message_decorator_preserves_constructor_signature():
    """@message should not replace the decorated constructor signature."""
    assert str(inspect.signature(DecoratedReq)) == '(value=None)'
    assert str(inspect.signature(RequiredArgsMessage)) == '(token)'


def test_message_decorator_inflates_without_noarg_constructor():
    """@message should inflate registered classes even if __init__ needs args."""
    js = {"clazz": "org.arl.fjage.test.RequiredArgsMessage", "data": {"token": "abc"}}
    msg = Message.from_json(js)
    assert isinstance(msg, RequiredArgsMessage)
    assert msg.token == 'abc'


def test_message_from_json_inflates_unknown_qualified_class(caplog):
    """Unknown qualified classes should inflate as Message without a warning."""
    js = {
        "clazz": "org.example.UnknownMessage",
        "data": {
            "msgID": "12345678901234567890123456789012",
            "perf": "INFORM",
            "sender": "sender",
            "recipient": "#topic",
            "inReplyTo": "reply-id",
            "sentAt": 1,
            "value": {"nested": True},
        },
    }

    caplog.set_level("WARNING", logger="fjagepy.Message")
    msg = Message.from_json(js)

    assert type(msg) is Message
    assert msg.__clazz__ == js["clazz"]
    assert msg.msgID == js["data"]["msgID"]
    assert msg.perf == Performative.INFORM
    assert msg.sender == AgentID("sender")
    assert msg.recipient == AgentID("topic", topic=True)
    assert msg.inReplyTo == "reply-id"
    assert msg.sentAt == 1
    assert msg.value == {"nested": True}
    assert msg.to_json()["clazz"] == js["clazz"]
    assert not caplog.records


def test_message_from_json_inflates_unknown_unqualified_class():
    """Unknown unqualified classes should also inflate as Message."""
    msg = Message.from_json({"clazz": "UnknownMessage", "data": {"value": 1}})

    assert type(msg) is Message
    assert msg.__clazz__ == "UnknownMessage"
    assert msg.value == 1


def test_message_from_json_does_not_reflect_module_classes(monkeypatch):
    """An unregistered module class should not be used for inflation."""
    class ReflectedMessage(Message):
        pass

    message_module = sys.modules[Message.__module__]
    monkeypatch.setattr(message_module, "ReflectedMessage", ReflectedMessage, raising=False)

    msg = Message.from_json({"clazz": "org.example.ReflectedMessage", "data": {"value": 1}})

    assert type(msg) is Message
    assert msg.__clazz__ == "org.example.ReflectedMessage"
    assert msg.value == 1


@pytest.mark.parametrize("json_obj", [
    {},
    {"clazz": "org.example.UnknownMessage"},
    {"data": {"value": 1}},
])
def test_message_from_json_rejects_malformed_objects(json_obj):
    """Objects without both clazz and data should remain invalid."""
    assert Message.from_json(json_obj) is None


@message('org.arl.fjage.test.DefaultsReq')
class DefaultsReq(Message):
    count: int = 3
    tags: list[str] = []
    meta: dict[str, list[int]] = {'ids': []}
    note: Optional[str]


@message('org.arl.fjage.test.DefaultsChildReq')
class DefaultsChildReq(DefaultsReq):
    count: int = 5
    extra: bool = True


@message('org.arl.fjage.test.InformingReq')
class InformingReq(Message):
    perf = Performative.INFORM


@message('org.arl.fjage.test.AgreeRsp')
class AgreeRsp(Message):
    perf = Performative.AGREE


def test_message_class_defaults_become_instance_fields():
    """Annotated class defaults should be copied onto each instance and serialized."""
    msg = DefaultsReq(tags=['a'])
    assert msg.count == 3
    assert msg.tags == ['a']
    assert 'note' not in msg.__dict__
    assert msg.to_json()['data']['count'] == 3


def test_message_class_mutable_defaults_are_not_shared():
    """Mutable defaults should not leak between instances."""
    a, b = DefaultsReq(), DefaultsReq()
    a.tags.append('x')
    a.meta['ids'].append(1)
    assert b.tags == []
    assert b.meta == {'ids': []}
    assert DefaultsReq.tags == []


def test_message_class_defaults_are_inherited_and_overridden():
    """Subclass defaults should override base defaults along the MRO."""
    msg = DefaultsChildReq()
    assert (msg.count, msg.tags, msg.extra) == (5, [], True)


def test_message_class_defaults_inflate_from_json():
    """Inflated messages should keep defaults for fields missing on the wire."""
    msg = Message.from_json({'clazz': 'org.arl.fjage.test.DefaultsReq', 'data': {'count': 7}})
    assert isinstance(msg, DefaultsReq)
    assert (msg.count, msg.tags) == (7, [])


def test_message_perf_defaults():
    """perf should come from the argument, then the class, then the class name."""
    assert DefaultsReq().perf == Performative.REQUEST
    assert DecoratedMessage().perf == Performative.INFORM
    assert InformingReq().perf == Performative.INFORM
    assert AgreeRsp().perf == Performative.AGREE
    assert DefaultsReq(perf=Performative.INFORM).perf == Performative.INFORM
    assert AgreeRsp(perf=Performative.REFUSE).perf == Performative.REFUSE


def test_message_reply_sets_recipient_and_in_reply_to():
    """in_reply_to_msg should address the reply to the original sender."""
    req = DefaultsReq()
    req.sender = AgentID('client')
    rsp = AgreeRsp(req, text='done')
    assert rsp.recipient == req.sender
    assert rsp.inReplyTo == req.msgID
    assert rsp.text == 'done'


def test_builtin_messages_use_class_defaults():
    """Built-in messages should keep their documented defaults."""
    req = ParameterReq(index=2).get('x').get('y')
    assert (req.index, req.param, req.requests, req.perf) == (2, 'x', [{'param': 'y'}], Performative.REQUEST)
    assert ParameterReq().requests == []
    rsp = ParameterRsp()
    assert (rsp.index, rsp.values, rsp.perf) == (-1, {}, Performative.INFORM)
    assert ParameterRsp(values={'x': 1}).parameters() == {'x': 1}
    gfr = GetFileReq(filename='a.txt')
    assert (gfr.filename, gfr.offset, gfr.length, gfr.perf) == ('a.txt', 0, 0, Performative.REQUEST)
    assert GetFileRsp().perf == Performative.INFORM


def test_message_class_defaults_allow_undefined_annotation_names():
    """Class defaults should work when an annotation names a type that is not defined at runtime."""
    if sys.version_info < (3, 14):
        pytest.skip('annotations are evaluated when the class is defined before Python 3.14')

    class LazyAnnotationMessage(Message):
        gw: Optional[UndefinedGateway] = None  # type: ignore[name-defined] # noqa: F821

    assert LazyAnnotationMessage().gw is None


def test_from_json_names_class_with_unresolvable_annotation():
    """Inflating a class whose annotations cannot be resolved should say which class and why."""
    @message('org.example.test.UnresolvableRsp')
    class UnresolvableRsp(Message):
        gw: 'Optional[UndefinedGateway]' = None  # type: ignore[name-defined] # noqa: F821

    with pytest.raises(NameError, match='UnresolvableRsp is not fully defined.*UndefinedGateway'):
        Message.from_json({'clazz': 'org.example.test.UnresolvableRsp', 'data': {'msgID': 'x'}})


def test_message_class_defaults_keep_fields_set_before_super_init():
    """A subclass __init__ that sets a field before calling super().__init__() should keep it."""
    class EarlySetMessage(Message):
        count: int = 1

        def __init__(self, count=5, **kwargs):
            self.count = count
            super().__init__(**kwargs)

    assert EarlySetMessage(count=9).count == 9
    assert EarlySetMessage().count == 5


def test_message_custom_init_passes_reply_and_perf_through():
    """The custom __init__ pattern documented in the README should keep reply fields and perf."""
    class TrimmedRsp(Message):
        text: Optional[str] = None

        def __init__(self, in_reply_to_msg=None, perf=None, text=None, **kwargs):
            super().__init__(in_reply_to_msg, perf, **kwargs)
            self.text = text.strip() if text else text

    req = DefaultsReq()
    req.sender = AgentID('client')
    rsp = TrimmedRsp(req, Performative.AGREE, text=' done ')
    assert (rsp.text, rsp.recipient, rsp.inReplyTo, rsp.perf) == ('done', req.sender, req.msgID, Performative.AGREE)


@pytest.mark.parametrize('field', ['msgID', 'sender', 'recipient', 'inReplyTo', 'sentAt'])
def test_message_rejects_class_defaults_for_reserved_fields(field):
    """Fields set by Message.__init__ cannot be given class defaults."""
    with pytest.raises(TypeError, match=f'{field} is set by Message'):
        type('ReservedFieldMessage', (Message,), {'__annotations__': {field: Any}, field: None})


def test_message_allows_class_level_perf():
    """perf is the one Message field a subclass may give a class default."""
    class AnnotatedPerfMessage(Message):
        perf: Performative = Performative.AGREE

    assert AnnotatedPerfMessage().perf == Performative.AGREE


def test_message_agentid_class_default_is_not_copied():
    """AgentID defaults should be shared references, not deep copies."""
    class TargetedMessage(Message):
        target: AgentID = AgentID('phy')

    assert TargetedMessage().target is TargetedMessage.target


@pytest.mark.parametrize('make', [
    lambda: GetFileReq('a.txt'),
    lambda: ParameterReq(5),
    lambda: GetFileReq(''),
])
def test_message_rejects_positional_fields(make):
    """Old positional field arguments should fail with a pointer to keyword arguments."""
    with pytest.raises(TypeError, match='in_reply_to_msg must be a Message.*keyword arguments'):
        make()


def test_message_rejects_non_performative_perf():
    """perf must be a Performative."""
    with pytest.raises(TypeError, match='perf must be a Performative.*keyword arguments'):
        GetFileReq(None, 0)

@pytest.mark.parametrize('value', [[1+2j, 3-4j], (1+2j, 3-4j)])
def test_message_encode_complex_list(value):
    """Lists of complex numbers should be encoded like complex arrays, and survive a round trip."""
    data = Message(signal=value).to_json()
    assert data['data']['signal'] == [1, 2, 3, -4]
    assert data['data']['signal__isComplex'] is True
    rx = Message.from_json(data)
    assert rx.signal == list(value)
    assert rx.to_json() == data


def test_message_encode_mixed_list():
    """Real numbers in a complex list should be encoded as complex, and other lists left alone."""
    assert Message(signal=[1, 2j]).to_json()['data']['signal'] == [1, 0, 0, 2]
    assert Message(signal=[1, 2.5]).to_json()['data']['signal'] == [1, 2.5]
    assert 'signal__isComplex' not in Message(signal=[1, 2.5]).to_json()['data']

def test_message_encode_complex_in_batched_parameters():
    """Complex lists should be encoded for every entry of a ParameterReq, and survive a round trip."""
    req = ParameterReq().get('x').set('y', [1+2j]).set('z', [1, 2])
    data = req.to_json()
    assert data['data']['requests'] == [
        {'param': 'y', 'value': [1, 2], 'value__isComplex': True},
        {'param': 'z', 'value': [1, 2]},
    ]
    rx = Message.from_json(data)
    assert rx.requests == req.requests
    assert rx.to_json() == data

def test_message_encode_nested_numpy_array():
    np = pytest.importorskip("numpy")
    data = ParameterReq().get('x').set('y', np.array([1+2j])).to_json()
    assert data['data']['requests'] == [{'param': 'y', 'value': [1, 2], 'value__isComplex': True}]
