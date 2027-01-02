"""Parameter access tests against a stub gateway, so agents can respond in any way."""
import copy

import pytest

from fjagepy import (AgentID, AuthFailureError, FjageTimeoutError, Message, ParameterRsp, ParameterUnavailableError,
                     ProtocolError)


class StubGateway:
    """Records requests, and answers them with a given response."""

    _timeout = 1000

    def __init__(self, rsp=None):
        self.rsp = rsp
        self.requests = []

    def request(self, msg, timeout):
        self.requests.append((msg, timeout))
        if isinstance(self.rsp, Exception):
            raise self.rsp
        return self.rsp


def agent(rsp=None):
    return AgentID('a', owner=StubGateway(rsp))


def response(**fields):
    return ParameterRsp(**fields)


@pytest.mark.parametrize('name', ['x', 'org.P.x'])
@pytest.mark.parametrize('rsp', [
    dict(param='org.P.x', value=5),
    dict(param='org.P.other', value=1, values={'org.P.x': 5}),
])
def test_get(name, rsp):
    assert agent(response(**rsp)).get(name) == 5


def test_get_unqualified_response():
    assert agent(response(param='x', value=5)).get('org.P.x') == 5


@pytest.mark.parametrize('rsp', [dict(), dict(param='org.P.other', value=1)])
def test_unavailable(rsp):
    aid = agent(response(**rsp))
    with pytest.raises(ParameterUnavailableError):
        aid.get('x')
    with pytest.raises(ParameterUnavailableError):
        aid.set('x', 1)
    assert aid.x is None


def test_different_qualifier_does_not_match():
    with pytest.raises(ParameterUnavailableError):
        agent(response(param='org.P.x', value=5)).get('org.Q.x')


@pytest.mark.parametrize('rsp', [dict(param='org.P.x'), dict(param='org.P.x', value=None)])
def test_null_value(rsp):
    aid = agent(response(**rsp))
    assert aid.get('x') is None
    assert aid.get() == {'org.P.x': None}


def test_set_returns_reported_value():
    aid = agent(response(param='org.P.x', value=7))
    assert aid.set('x', 100, index=2, timeout=50) == 7
    msg, timeout = aid.owner.requests[0]
    assert (msg.param, msg.value, msg.index, timeout) == ('x', 100, 2, 50)


def test_get_all():
    assert agent(response(param='p.x', value=1, values={'p.y': 2})).get() == {'p.x': 1, 'p.y': 2}
    assert agent(response()).get() == {}


def test_index():
    aid = agent(response(param='x', value=1))
    aid.get('x')
    aid[3].get('x')
    aid[3].get('x', index=4)
    aid[3].get()
    aid.get(index=5)
    assert [msg.index for msg, _ in aid.owner.requests] == [-1, 3, 4, 3, 5]


@pytest.mark.parametrize(('rsp', 'error'), [
    (None, FjageTimeoutError),
    (Message(), ProtocolError),
    (AuthFailureError(), AuthFailureError),
])
def test_errors(rsp, error):
    aid = agent(rsp)
    for fn in (aid.get, lambda: aid.get('x'), lambda: aid.set('x', 1)):
        with pytest.raises(error):
            fn()
    assert aid.x is None
    aid.x = 1


def test_invalid_arguments():
    aid = agent(response())
    for fn in (lambda: aid.get(1), lambda: aid.get(''), lambda: aid.set(None, 1),
               lambda: aid.set('x', None), lambda: setattr(aid, 'x', None)):
        with pytest.raises(ValueError):
            fn()
    assert aid.owner.requests == []


def test_reserved_names_do_not_send_requests():
    aid = agent(response(param='x', value=1))
    for name in ('_repr_html_', '__foo__', '_ipython_display_', '_x'):
        assert not hasattr(aid, name)
        assert getattr(aid, name, 'default') == 'default'
        with pytest.raises(AttributeError):
            setattr(aid, name, 1)
    copy.copy(aid)
    assert aid.owner.requests == []


def test_unowned():
    aid = AgentID('a')
    assert aid.send(Message()) is False
    for fn in (lambda: aid.request(Message()), lambda: aid << Message(), aid.get, lambda: aid.get('x'),
               lambda: aid.set('x', 1)):
        with pytest.raises(ValueError):
            fn()
    assert aid.x is None
    aid.x = 1


@pytest.mark.parametrize('index', [1.5, 'x', True])
def test_invalid_index(index):
    """An index that is not an integer should be rejected without sending a request."""
    aid = agent(response(param='x', value=5))
    with pytest.raises(ValueError):
        aid.get('x', index=index)
    with pytest.raises(ValueError):
        aid.set('x', 1, index=index)
    with pytest.raises(ValueError):
        aid[index].x
    assert aid.owner.requests == []
