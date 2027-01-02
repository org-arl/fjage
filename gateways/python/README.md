# fjåge Gateway in Python (fjagepy)

[![PyPI version](https://img.shields.io/pypi/v/fjagepy.svg)](https://pypi.org/project/fjagepy/) [![Python 3.10+](https://img.shields.io/badge/python-3.10+-blue.svg)](https://www.python.org/downloads/) [![License](https://img.shields.io/badge/license-BSD--3--Clause-blue.svg)](../../LICENSE)

`fjagepy` is a Python gateway for the [fjåge](https://github.com/org-arl/fjage) multi-agent system framework. It enables Python applications to seamlessly communicate with fjåge agents over TCP connections, providing a Pythonic interface to the fjåge ecosystem.

## Releases and release notes

See the [release notes](ReleaseNotes.md) for release history and unreleased changes. Python gateway [release tags](https://github.com/org-arl/fjage/tags) use the `fjagepy-v<version>` prefix. Published packages are available on [PyPI](https://pypi.org/project/fjagepy/#history).

## Features

- **Agent Communication**: Send and receive messages to/from fjåge agents
- **Request-Response Pattern**: Built-in support for synchronous request-response interactions
- **Message Filtering**: Flexible message filtering by type, sender, or custom predicates
- **Agent Discovery**: Find and communicate with agents by name or service
- **NumPy Integration**: Automatic serialization/deserialization of NumPy arrays
- **Connection Management**: Automatic reconnection and robust error handling
- **Type Safety**: Full type hints for better IDE support and code reliability

## Installation

### From PyPI

```bash
pip install fjagepy
```

### From Source

```bash
git clone https://github.com/org-arl/fjage.git
cd fjage/gateways/python
pip install -e .
```

### Development Installation

For development with testing dependencies:

```bash
pip install -e ".[dev]"
```

## Quick Start

### Basic Connection and Communication

```python
from fjagepy import Gateway, Message, AgentID

# Connect to fjåge container
gw = Gateway('localhost', 1100)

# Get reference to an agent
shell = gw.agent('shell')

# Send a message
msg = Message()
msg.data = "Hello from Python!"
shell << msg

# Close connection when done
gw.close()
```

### Serial Connection

To connect to a fjåge container over a serial port, pass a `SerialConnector` instead of a hostname and port. This needs the optional `pyserial` dependency (`pip install "fjagepy[serial]"`):

```python
from fjagepy import Gateway, SerialConnector

gw = Gateway(connector=SerialConnector('/dev/ttyUSB0', 115200))
```

### Request-Response Pattern

```python
from fjagepy import Gateway, ShellExecReq

# Connect and get shell agent
gw = Gateway()
shell = gw.agent('shell')

# Create and send a shell command request
req = ShellExecReq()
req.command = 'ps'
req.ans = True

# Send request and wait for response
rsp = shell.request(req, timeout=5000)  # 5 second timeout
if rsp:
    print(f"Command output: {rsp.output}")

gw.close()
```

### Message Filtering and Reception

```python
from fjagepy import Gateway, Message

gw = Gateway()

# Receive any message
msg = gw.receive(timeout=1000)

# Receive messages of specific type
from fjagepy import ParameterRsp
param_msg = gw.receive(ParameterRsp, timeout=1000)

# Receive with custom filter
def my_filter(msg):
    return hasattr(msg, 'data') and 'important' in str(msg.data)

important_msg = gw.receive(my_filter, timeout=1000)

gw.close()
```

### User-Defined Message Classes

Register your own `Message` subclasses so outgoing JSON uses the correct `clazz` and incoming JSON inflates back into the right Python type. The `@message` decorator is the shortest form:

```python
from typing import Optional

from fjagepy import Message, message


@message('org.example.CustomReq')
class CustomReq(Message):
    text: Optional[str] = None
    tags: list[str] = []


outgoing = CustomReq(text='hello')
payload = outgoing.to_json()

# Later, when a message with the same clazz arrives from fjage:
incoming = Message.from_json(payload)
assert isinstance(incoming, CustomReq)
assert incoming.text == 'hello'
```

The decorator requires a fully qualified wire name. Bare `@message` is not supported.

#### Fields and construction

Subclasses need no `__init__` of their own. They inherit the `Message` constructor, `Message(in_reply_to_msg=None, perf=None, **kwargs)`.

* Declare fields as annotated class attributes. Each instance gets its own copy of the default, so mutable defaults such as `[]` are not shared between messages. A field declared without a default (`text: Optional[str]`) is unset until assigned.
* Every type named in a field annotation must be importable at runtime, not only under `if TYPE_CHECKING:`. fjagepy resolves the annotations when it receives the message, and raises `NameError` if it cannot.
* Pass fields as keyword arguments: `CustomReq(text='hello')`. Fields not declared on the class are accepted too, and are serialized like any other.
* `in_reply_to_msg` sets `recipient` and `inReplyTo` from the message being replied to.
* `perf` defaults to a class-level `perf` if the class declares one. Otherwise it is `Performative.REQUEST` for classes whose wire name ends in `Req`, and `Performative.INFORM` for the rest.
* `msgID`, `sender`, `recipient`, `inReplyTo` and `sentAt` are reserved. They are set by `Message` itself, and giving one a class default raises `TypeError`.

```python
from fjagepy import Performative


@message('org.example.CustomRsp')
class CustomRsp(Message):
    text: Optional[str] = None


rsp = CustomRsp(incoming, Performative.AGREE, text='done')
assert rsp.inReplyTo == incoming.msgID
assert rsp.recipient == incoming.sender
```

A custom `__init__` is still supported for classes that need computed defaults or validation. Pass `in_reply_to_msg`, `perf` and any other keyword arguments through to `super().__init__()`, or replies lose their `recipient` and `inReplyTo` and the performative falls back to the default:

```python
@message('org.example.TrimmedRsp')
class TrimmedRsp(Message):
    text: Optional[str] = None

    def __init__(self, in_reply_to_msg=None, perf=None, text=None, **kwargs):
        super().__init__(in_reply_to_msg, perf, **kwargs)
        self.text = text.strip() if text else text
```

The equivalent programmatic form uses `Gateway.register_message()`:

```python
from fjagepy import Gateway, Message


class CustomReq(Message):
    pass


Gateway.register_message('org.example.CustomReq', CustomReq)
```

`MessageClass` has been removed. Replace `CustomReq = MessageClass('org.example.CustomReq')` with a `Message` subclass registered using `@message` or `Gateway.register_message()`.

Incoming classes that have not been registered are inflated as `Message` instances. The received `clazz` and data fields are retained, but fjagepy does not search loaded Python modules for a class with the same name.

### Parameters

Read and set the parameters of an agent with `get()` and `set()`. Names may be given with or without their qualifier.

```python
agent = gw.agent('S')
agent.get('x')                          # value of a parameter
agent.get('x', index=1, timeout=5000)   # indexed parameter, with a timeout in milliseconds
agent.get()                             # dictionary of all parameters
agent.set('x', 42)                      # returns the value reported by the agent, which may differ from 42
```

Attribute access is a shorthand: `agent.x`, `agent.x = 42` and `agent[1].x`. It gives `None` if the parameter cannot be read, and ignores failures to set it. Use `get()` and `set()` when failures matter. Names that start with `_` are never treated as parameters by the shorthand, and raise `AttributeError` without sending a request.

A parameter cannot be set to `None`. `set()` and `agent.x = None` raise `ValueError` without sending a request.

### Finding Agents and Services

```python
gw.agents()                             # all agents visible through the gateway
gw.services()                           # all services
gw.canLocateAgent(gw.agent('shell'))    # True if visible, in the master or any container or gateway connected to it
gw.agentForService(Services.SHELL)      # an agent, or None if no agent provides the service
gw.agentsForService(Services.SHELL)     # a list, which may be empty
```

### Timeouts and Errors

`receive()` and `request()` return `None` if no message arrives in time. Other failures raise one of these errors, which are all subclasses of `FjageError`:

| Error | Also a | Raised when |
|---|---|---|
| `FjageTimeoutError` | `TimeoutError` | A parameter or directory call gets no response in time |
| `ParameterUnavailableError` | | The agent does not report the requested parameter |
| `GatewayClosedError` | `ConnectionError` | The gateway is closed, or is closed while the call is waiting |
| `ConnectionFailedError` | `ConnectionError` | The `Gateway` constructor cannot connect. It tries only once. |
| `ConnectionLostError` | `ConnectionError` | The connection is lost for good while the call is waiting, or the master container asks the gateway to shut down |
| `ProtocolError` | | A response is not of the expected type |
| `AuthFailureError` | | The master container denies a `request()`, parameter or directory call, because the connection is not authorized to make it |

Invalid arguments raise `ValueError`, for example a `request()` without a recipient.

`subscribe()` and `unsubscribe()` return `False` if the gateway is closed or the outgoing queue is full, and `unsubscribe()` also if there was no such subscription.

An `AgentID` created without a gateway cannot send messages. Its `send()` returns `False`, and its `request()`, `get()` and `set()` raise `ValueError`.

### Sending

`send()` does not block. It puts the message in a queue, which is written to the container in the background, and returns `True`. It returns `False` if the gateway is closed, the queue is full, or the message has no recipient. `True` does not guarantee delivery.

The queue holds 512 messages. When it is full, `request()` returns `None`, and parameter and directory calls raise `FjageTimeoutError`, without waiting. A program that sends many messages in a loop should check the result of `send()`, and call `drain()` to make room.

```python
if not gw.send(msg):
    gw.drain()                          # wait for up to 5 seconds
    gw.send(msg)
```

`drain(timeout)` waits until the messages queued so far are written. If the gateway is reconnecting, it waits for that too, even if no messages are queued. It returns `False` if the timeout expires or the gateway is closed. The messages stay queued after a timeout. If another thread calls `close()` in the meantime, `drain()` keeps waiting, and returns `True` if `close()` writes the messages in time.

`close()` waits for the queued messages to be written before it disconnects. It gives up if the connection is lost, or if the container does not read anything for 10 seconds. If the gateway is not connected, it discards them without waiting. Other calls fail as soon as `close()` is called, even while it is still writing. Always call `close()` or `drain()` before a program exits, or messages that are still queued are lost.

### Reconnection

If an established connection is lost, the gateway tries to reconnect every second, unless created with `reconnect=False`. While it is reconnecting:

- Outgoing messages stay queued, and are sent in order once reconnected.
- Calls that are waiting keep waiting, until a response arrives or they time out.
- Subscriptions are kept, and so are received messages that have not been read.

The gateway closes, and does not reconnect, when `close()` is called, when the master container asks it to shut down, or when the connection is lost with `reconnect=False`.

## Advanced Usage

### Custom Connectors

Implement custom connectors by extending the `Connector` base class:

```python
from fjagepy import Connector

class MyCustomConnector(Connector):
    def __init__(self, url: str):
        self.url = url

    def connect(self):
        # Implementation
        pass

    def disconnect(self):
        # Implementation
        pass

    def send(self, msg: str):
        # Implementation
        pass

# Construct the connector yourself and hand it to the Gateway
gw = Gateway(connector=MyCustomConnector('ws://localhost:8080/ws'))
```

A connector defines its own constructor arguments; the Gateway simply uses the instance it is given. A connector that does not re-establish a lost connection by itself should override `reconnects()` to return `False`, so that the Gateway closes and pending calls fail when the connection is lost. Its `send()` should raise `ConnectionError` if the message cannot be written, and not block forever, since `close()` waits for it. It should also call `self._notify_connection(state)` when it connects or loses its connection, so that the Gateway knows when to queue messages and when to send them. The Gateway may call `disconnect()` from within the receive callback. `TCPConnector(hostname, port, reconnect_delay)` may also be constructed explicitly, which is the only way to set a custom `reconnect_delay`.

> **Note:** up to fjagepy 2.2.0, `connector` took a Connector *class* (`Gateway(connector=TCPConnector)`). It now takes an instance.

### Logging and Debugging

This library uses the standard [Python logging](https://docs.python.org/3/library/logging.html) system.

By default, the library does not emit logs to the console. To see logs, configure Python’s logging in your application:

```python
import logging

# Show all logs on stdout
logging.basicConfig(level=logging.DEBUG)

# Or, enable only logs from this library
logging.getLogger("fjagepy").setLevel(logging.DEBUG)
```

For troubleshooting, you can also send logs to a file:
```python
logging.basicConfig(filename="debug.log", level=logging.DEBUG)
```

### Context Manager Support

Use Gateway as a context manager for automatic cleanup:

```python
from fjagepy import Gateway

with Gateway('localhost', 5081) as gw:
    shell = gw.agent('shell')
    req = ShellExecReq()
    req.command = 'help'
    req.ans = True
    rsp = shell.request(req)
    print(rsp.output)
# Gateway automatically closed
```

### iPython / Jupyter Notebook Support

In Jupyter notebooks, AgentIDs and Messages are displayed in a human-readable format

```
In [1]: from fjagepy import *

In [2]: gw = Gateway("localhost", 5081)

In [3]: gw.agentForService(Services.SHELL)
Out[3]:
<<< websh >>>

Interactive Groovy shell

[org.arl.fjage.shell.ShellParam]
  language => Groovy
```

## Testing

Run the test suite:

```bash
# Install test dependencies
pip install -e ".[dev]"

# Run tests
pytest

# Run specific test file
pytest test/test_gateway.py

# Run with coverage
pytest --cov=fjagepy
```

Running `./gradlew test` from the main fjåge directory creates a venv in `build/pyvenv`, installs the test dependencies into it and runs these tests with it. The venv is created with `python3` (`python` on Windows), or with the interpreter named by the `PYTHON` environment variable.

### Test Requirements

Tests require a running fjåge container on `localhost:5081`. You can start one using:

```bash
# In the main fjåge directory
./gradlew --info -PmanualPyTest=true test --tests="org.arl.fjage.test.fjagepyTest"
```

## Examples

See the `examples/` directory an example of how to use the fjagepy gateway.

## Documentation

To build the documentation locally:

```bash
# Install documentation dependencies
pip install -e ".[docs]"
# Build docs
sphinx-build -b html docs/ ../../build/docs/pydocs/
# View in browser
open ../../build/docs/pydocs/index.html
```

## Compatibility

- **Python**: 3.10 or higher
- **fjåge**: Compatible with fjåge 1.7.x and 2.x
- **NumPy**: Optional dependency for array support
- **Operating Systems**: Linux, macOS, Windows

## Contributing

1. Fork the repository
2. Create a feature branch (`git checkout -b feature/amazing-feature`)
3. Make your changes
4. Add tests for new functionality
5. Run the test suite (`pytest`)
6. Commit your changes (`git commit -m 'Add amazing feature'`)
7. Push to the branch (`git push origin feature/amazing-feature`)
8. Open a Pull Request

## License

This project is licensed under the BSD 3-Clause License. See the [LICENSE](../../LICENSE) file for details.

## Support

- **Documentation**: [fjåge Documentation](https://org-arl.github.io/fjage/)
- **Issues**: [GitHub Issues](https://github.com/org-arl/fjage/issues)
- **Discussions**: [GitHub Discussions](https://github.com/org-arl/fjage/discussions)

## Related Projects

- **fjåge**: [Main fjåge framework](https://github.com/org-arl/fjage)
- **fjåge.js**: [JavaScript gateway](https://github.com/org-arl/fjage/tree/master/gateways/js)
- **Fjåge.jl**: [Julia gateway](https://github.com/org-arl/Fjage.jl)
- **fjåge-c**: [C gateway](https://github.com/org-arl/fjage/tree/master/gateways/c)
