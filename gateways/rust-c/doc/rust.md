# fjåge gateway for Rust

## Overview

A gateway lets a program that is not a fjåge agent talk to the agents in a running fjåge container. The program connects to the master container over TCP. It can then send messages to agents, receive messages, look up agents by the service they provide, subscribe to topics, and read or change agent parameters.

This document describes the Rust interface, the `fjage` crate. It assumes that the reader knows how fjåge gateways work in general. The behavior that all gateways share is set out in the gateway specification (fjåge project, 2026a), and fjåge itself is described in the developer's guide (fjåge project, 2026b).

The method names follow the Groovy gateway, written in snake_case as Rust expects: `agentForService()` is `agent_for_service()`.

## Setup

The crate needs Rust 1.85 or newer. Add it to the `Cargo.toml` of the program:

```toml
[dependencies]
fjage = { path = "/path/to/fjage/gateways/rust-c/fjage" }
```

## Example

```rust
use fjage::messages::ShellExecReq;
use fjage::{Gateway, GenericMessage, Performative};

fn main() -> fjage::Result<()> {
    let gw = Gateway::new("localhost", 5081)?;

    let Some(shell) = gw.agent_for_service(fjage::services::SHELL)? else {
        println!("no agent provides the shell service");
        return Ok(());
    };

    let language: String = shell.get("language")?;
    println!("the shell speaks {language}");

    let req = ShellExecReq {
        command: Some("ps".into()),
        ..Default::default()
    };

    match shell.request::<GenericMessage>(&req, 1000)? {
        Some(rsp) if rsp.perf == Some(Performative::Agree) => println!("command accepted"),
        Some(rsp) => println!("command not accepted: {:?}", rsp.perf),
        None => println!("no reply in time"),
    }

    gw.close();
    Ok(())
}
```

More examples are in `examples/rust`.

## Results

A call that can fail returns `fjage::Result<T>`, which is `Result<T, FjageError>`.

A call that may have nothing to return gives an `Option` inside the result. `request()` returns `Ok(None)` if no reply came in time, and `agent_for_service()` returns `Ok(None)` if no agent provides the service. Neither is an error.

`send()`, `drain()`, `subscribe()` and `unsubscribe()` return a `bool` and never fail with an error.

Text is UTF-8, as every Rust `String` is. A received message that is not valid UTF-8 is dropped, and a warning is logged.

## Gateway

```rust
Gateway::new(hostname: &str, port: u16) -> Result<Gateway>
Gateway::with_options(hostname: &str, port: u16, options: Options) -> Result<Gateway>
```

Both connect to the master container. The first connection is tried once, and the call fails with `FjageError::ConnectionFailed` if it does not succeed. With `Options::credentials`, the call also waits for the master container to accept them, and fails the same way if the connection drops before it has answered. If the connection is lost later, the gateway connects again by itself, unless `Options::reconnect` is off.

```rust
gw.close()
gw.agent_id() -> &AgentID
gw.set_timeout(timeout: Duration)
gw.set_directory_timeout(timeout: Duration)
gw.drain(timeout: impl Into<Timeout>) -> bool
gw.flush()
```

- `close()` sends what is still waiting to be sent, ends the connection, and wakes every call that is waiting on the gateway. It returns once the messages already handed to a live connection are written, or after the connect timeout if the master container stops reading; messages still waiting for a lost connection are dropped. A closed gateway cannot be opened again. Dropping the gateway also closes it.
- `agent_id()` is the agent ID of the gateway itself, which the container sees as an agent named `gateway-...`.
- `set_timeout()` sets the default wait for `request()` and the wait for parameter access. `set_directory_timeout()` sets the wait for the lookup calls. `Duration::MAX` means no limit.
- If `Options::credentials` are given and the master container refuses them, the call fails with `FjageError::ConnectionFailed`. If it refuses them when the gateway connects again after a lost connection, the gateway closes, and the calls that are waiting and every later call fail with `FjageError::AuthFailure`.
- A lookup or request that the master container refuses for lack of authentication fails with `FjageError::AuthFailure`.
- `drain()` waits until the messages handed to the gateway so far are written to the connection, including those of requests and other calls. It returns `true` once they are, and `false` if the time runs out first or the gateway closes before they are written. While the gateway is reconnecting it waits for the connection. After a timeout the messages stay queued. `Timeout::Default` is 5 seconds here. `true` means the messages were written, not that an agent received them.
- `flush()` discards the messages that are waiting to be received.

A `Gateway` can be shared between threads, for example in an `Arc`. Any thread may send, receive or make requests at the same time, and each received message is given to exactly one caller. An `AgentID` can be shared or sent between threads too.

## Options

`Options` implements `Default`, so a program names only the fields it changes:

```rust
let options = Options {
    timeout: Duration::from_millis(500),
    ..Default::default()
};
let gw = Gateway::with_options("localhost", 5081, options)?;
```

| Field | Type | Default | Meaning |
|---|---|---|---|
| `queue_size` | `usize` | 256 | Received messages kept until a caller takes them. When full, the oldest is dropped. |
| `send_queue_size` | `usize` | 256 | Messages kept for sending while the connection is down. When full, a new message is refused. The limit does not apply while the gateway is connected. |
| `reconnect` | `bool` | `true` | Connect again when the connection is lost. If off, a lost connection closes the gateway. |
| `reconnect_delay` | `Duration` | 1 s | Wait between attempts to connect again. Must be more than zero. |
| `connect_timeout` | `Duration` | 10 s | Longest wait for one connection attempt. Also the longest wait for the master container to take what is sent, after which the connection counts as lost. |
| `timeout` | `Duration` | 1 s | Default wait for `request()`, and the wait for parameter access. |
| `directory_timeout` | `Duration` | 6 s | Wait for the lookup calls. |
| `credentials` | `Option<String>` | `None` | Presented to the master container if it asks. |
| `fail_fast` | `bool` | `false` | Fail waiting request, parameter and lookup calls as soon as the connection is lost, instead of letting them wait out their timeout. |

## Timeouts

`request()` and the receive calls take a timeout as `impl Into<Timeout>`. A number is a count of milliseconds, and a `Duration` is also accepted.

| Value | Meaning |
|---|---|
| `Timeout::NonBlocking`, or `0` | Return at once. |
| `Timeout::Blocking` | Wait until a message arrives or the gateway is closed. |
| `Timeout::Default` | Wait for the gateway's request timeout. |
| `Timeout::Millis(n)`, or `n` | Wait for `n` milliseconds. |

Parameter access and the lookup calls take no timeout argument. They use the gateway's request timeout and directory timeout.

A timeout does not cancel a request. A request that was already sent, or is still waiting to be sent, may be carried out after the call has timed out. The same holds for a parameter that is being set.

## Agent IDs

An `AgentID` names an agent or a topic.

```rust
gw.agent(name: &str) -> AgentID
gw.topic(name: &str) -> AgentID
gw.topic_for_agent(agent: &AgentID, name: Option<&str>) -> AgentID

aid.name() -> &str
aid.is_topic() -> bool
```

- `gw.agent()` names an agent, and `gw.topic()` names a topic.
- `gw.topic_for_agent(&agent, None)` is the topic on which an agent publishes its notifications. With `Some("data")` it is the agent's topic of that name.
- An `AgentID` prints as its name, with `#` in front for a topic.

An agent ID that comes from a gateway, or from a message that the gateway received, remembers the gateway. It can send, make requests and reach parameters by itself, as shown in the sections below.

`AgentID::new(name)` and `AgentID::new_topic(name)` build an agent ID with no gateway. Such an ID can only name a recipient or a topic. Its own `send()` returns `false`, and its `request()` and parameter calls fail with `FjageError::InvalidArgument`. For an agent ID whose gateway has been dropped, `send()` returns `false` and the other calls fail with `FjageError::GatewayClosed`.

## Lookup

```rust
gw.agent_for_service(service: &str) -> Result<Option<AgentID>>
gw.agents_for_service(service: &str) -> Result<Vec<AgentID>>
gw.agents() -> Result<Vec<AgentID>>
gw.services() -> Result<Vec<String>>
gw.can_locate_agent(agent: &AgentID) -> Result<bool>
```

Each asks the master container and waits up to the directory timeout. With no answer in time, the call fails with `FjageError::Timeout`. It fails the same way, at once, if the connection is down and the send queue is full.

`can_locate_agent()` tells whether the agent is in the master container, or in any container or gateway connected to it.

The name of the shell service is in `fjage::services::SHELL`.

## Messages

Every message has the same six common fields:

| Field | Type | Meaning |
|---|---|---|
| `message_id` | `String` | Unique ID, set when the message is created. |
| `perf` | `Option<Performative>` | The performative. |
| `recipient` | `Option<AgentID>` | The agent or topic the message is for. |
| `sender` | `Option<AgentID>` | Set by the gateway when the message is sent. |
| `in_reply_to` | `Option<String>` | The ID of the message this one answers. |
| `sent_at` | `Option<i64>` | Time of sending, in milliseconds, when the container provides it. |

`Performative` has the values `Request`, `Agree`, `Refuse`, `Failure`, `Inform`, `Confirm`, `Disconfirm`, `QueryIf`, `NotUnderstood`, `Cfp`, `Propose` and `Cancel`. `perf.name()` gives the fjåge name, such as `"QUERY_IF"`, and `Performative::from_name()` reads it back.

All message types implement the `Message` trait. There are three kinds.

### fjåge messages

The messages that fjåge itself defines are in `fjage::messages`: `ShellExecReq`, `GetFileReq`, `GetFileRsp`, `PutFileReq`, `DeleteFileReq`, `ParameterReq` and `ParameterRsp`. Each is a struct with `Default`:

```rust
let req = GetFileReq {
    filename: Some("log.txt".into()),
    ..Default::default()
};
```

### Message definitions

A program defines a message class of its own with the `#[fjage::message]` attribute:

```rust
#[fjage::message("org.example.WeatherForecastReq", perf = Request)]
struct WeatherForecastReq {
    city: Option<String>,
    country: Option<String>,
    #[default(1)]
    days: i32,
    units: Option<Units>,
}
```

`Units` is an enum, described under [Enums](#enums).

The attribute takes the fully qualified Java class name and the performative that a new message starts with. The master container must have the Java or Groovy class of that name.

The attribute adds the six common fields to the struct and implements `Message`, `Default`, `Clone` and `Debug` for it.

- **Field names.** A field `min_temp` is sent as `minTemp`, the name the Java class uses. `#[name("type")]` on a field gives another name, for a name that is a Rust keyword or does not follow the pattern.
- **Field types.** A field is a `bool`, `i32`, `i64`, `f32`, `f64`, `String`, `Vec<u8>`, `Vec<i16>`, `Vec<i32>`, `Vec<i64>`, `Vec<f32>`, `Vec<f64>`, `Vec<String>`, `Vec<Value>`, `BTreeMap<String, Value>` or `Value`, or an `Option` of any of these. An agent ID is held as an `Option<AgentID>`. One in a received message belongs to the gateway the message came through, so it can be used to reach that agent. An enum marked with `#[fjage::enumeration]` is also a field type.
- **Complex arrays.** `FloatArray` and `DoubleArray` are for an array of `f32` or `f64` that may hold complex numbers. Each is an enum with two cases, `Real(Vec<f32>)` and `Complex(Vec<Complex<f32>>)` (or the same of `f64`). `Complex<T>` is a small struct with the members `re` and `im`. A field that is a plain `Vec<f32>` or `Vec<f64>` is always real: if a complex array arrives for it, a warning is logged and the field is unset, or keeps its default if it is not an `Option`. Only an array that is a field of a message is sent as complex: one inside a map or list is sent as its real and imaginary parts in turn, and a warning is logged.
- **Lists.** A field that is a Java `List` or an array of boxed numbers, such as `List<Integer>` or `Double[]`, is marked with `#[list]`. Without the mark, a `Vec` of numbers is sent in the packed form that only a Java array of primitives such as `int[]` can read, and Java drops the whole message. `#[list]` goes on a `Vec<i32>`, `Vec<i64>`, `Vec<f32>` or `Vec<f64>`, or an `Option` of one, and on no other type. An empty `Vec` is sent as an empty list. A `NaN` in the list is sent as `null`, and a `null` in a received list of `f32` or `f64` is read as `NaN`. The mark changes only how the field is sent: either form is read on receipt.
- **Optional values.** A Java `Boolean`, `Integer` or `Long`, or an enum that may have no value, is held as an `Option`.
- **Defaults.** A field starts with its `Default` value, or with the value given in `#[default(...)]`.
- **Absent fields.** A field is unset if it is `None`, or an `f32` or `f64` that is `NaN`. An unset field is not sent. An infinite `f32` or `f64` is sent as Java sends it. A field that is missing from a received message is unset, whatever its default, as a Java field that is `null`. A received value that does not fit the type of the field, such as an enum name that is not known, is logged, and the field is unset. A field of a type that cannot be unset, such as an `i32`, keeps its default.

A child class names its parent, and lists every field it carries, including those of the parent:

```rust
#[fjage::message("org.example.DetailedForecastReq", perf = Request, parent = WeatherForecastReq)]
struct DetailedForecastReq {
    city: Option<String>,
    hourly: bool,
}

Gateway::register_message::<DetailedForecastReq>();
```

After `register_message()`, a caller who asks to receive the parent class also receives the child class. A class with no parent does not need to be registered.

A child class received as its parent is still the child: `class_name()` gives the child's class name, and sending the message on sends the child's class and all of its fields. The parent struct only shows the parent's fields; receive the child type, or a `GenericMessage`, to read the others. The attribute keeps what it needs for this in a hidden field named `received_as`, so a message cannot have a field of that name.

### Enums

fjåge sends an enum as the name of its value. `#[fjage::enumeration]` on a Rust enum makes it a value that a message field can hold.

```rust
#[fjage::enumeration]
pub enum Priority {
    Normal,
    VeryHigh,
}

#[fjage::enumeration("org.example.Mode")]
pub enum Mode {
    Idle,
    Active,
}

#[fjage::message("org.example.StatusNtf", perf = Inform)]
pub struct StatusNtf {
    pub priority: Option<Priority>,
    pub mode: Option<Mode>,
}
```

- **Names.** A value `VeryHigh` is sent as `VERY_HIGH`, the name the Java enum uses. An underscore goes before each capital letter that follows a small letter or a digit, or that starts a new word after a run of capitals, so `Qam16` is sent as `QAM16` and `HTTPServer` as `HTTP_SERVER`. `#[name("...")]` on a value gives another name, and is needed where that rule does not give the Java name: `Mode2D` would be sent as `MODE2_D`, and `IoT` as `IO_T`.
- **Class name.** Java sends a plain enum by its short name, and `#[fjage::enumeration]` alone does the same. Java sends an enum that implements `Parameter`, or whose class is registered with `EnumTypeAdapter`, with its class name, as in `org.example.Mode.ACTIVE`. Such an enum gives its Java class name in the attribute.
- **Traits.** The attribute implements `Clone`, `Copy`, `Debug`, `PartialEq` and `Eq`. A field that is not an `Option` also needs `Default`, which can be derived.
- **Generic messages.** `msg.set("mode", Mode::Active)` and `msg.get_as::<Mode>("mode")` work as for other values.

### Generic messages

A `GenericMessage` is a message of any class, held as a class name and a set of named values. It needs no definition.

```rust
GenericMessage::default()
GenericMessage::new(class_name: &str, perf: Performative) -> GenericMessage
GenericMessage::reply_to(msg: &GenericMessage, class_name: &str, perf: Performative) -> GenericMessage

msg.class_name() -> &str
msg.get(field: &str) -> Option<&Value>
msg.get_as<T: FromValue>(field: &str) -> Option<T>
msg.set(field: &str, value: impl Into<Value>)
msg.remove(field: &str) -> Option<Value>
msg.fields() -> impl Iterator<Item = (&str, &Value)>
msg.to<T: Message>() -> Option<T>
```

- `default()` is a message of the fjåge class `org.arl.fjage.GenericMessage` with the performative `Inform`.
- `reply_to()` makes a reply, addressed to the sender of `msg` and with `in_reply_to` set.
- `get_as()` gives a field as a Rust type, or `None` if the field is absent or of another type.
- `to()` gives the same message as a typed message, or `None` if it is of another class.

A typed message becomes a generic one with `msg.encode()`. `class_name()` and `encode()` belong to the `Message` trait, so a program that calls them needs `use fjage::Message`.

### Values

`Value` holds the value of a field or parameter of any type:

```rust
pub enum Value {
    Null,
    Bool(bool),
    Int(i64),
    Float(f64),
    String(String),
    Bytes(Vec<u8>),
    Shorts(Vec<i16>),
    Ints(Vec<i32>),
    Longs(Vec<i64>),
    Floats(Vec<f32>),
    Doubles(Vec<f64>),
    ComplexFloats(Vec<Complex<f32>>),
    ComplexDoubles(Vec<Complex<f64>>),
    List(Vec<Value>),
    Map(BTreeMap<String, Value>),
}
```

The Rust types listed under field types convert to a `Value` with `into()`, and back through the `FromValue` trait. That is what lets `set("days", 3)` and `let days: i32 = msg.get_as("days")?` work without naming `Value`.

Java sends some values, such as an enum or an agent ID held in a map or as a parameter value, as a map with the two keys `clazz` and `data`. Read as a `Value`, such a value is that map. Read as a `bool`, a number, a `String`, an `AgentID` or an enum, it is its `data`. Sent back unchanged, it reaches Java as the type it came from.

## Sending

```rust
gw.send(msg: &impl Message) -> bool
aid.send(msg: &impl Message) -> bool
```

`gw.send()` sends the message to the recipient named in it. `aid.send()` sends it to that agent or topic, whatever the message names.

Both return at once, and the crate sends the message in the background. They return `false` if the message cannot be delivered for certain: the gateway is closed, the message has no recipient, the agent ID has no gateway, or the connection is down and the send queue is full. `true` means the message was accepted, not that the agent received it. While the gateway is reconnecting, accepted messages are kept and sent once the connection is back.

## Requests

```rust
gw.request<T: Message>(msg: &impl Message, timeout: impl Into<Timeout>) -> Result<Option<T>>
aid.request<T: Message>(msg: &impl Message, timeout: impl Into<Timeout>) -> Result<Option<T>>
```

A request sends the message and waits for the reply to it. `T` is the class of reply the caller expects, and `GenericMessage` accepts any class.

- `Ok(Some(reply))` is the reply.
- `Ok(None)` means no reply came in time. It is also the result, at once, if the connection is down and the send queue is full.
- `Err(FjageError::Protocol)` means a reply came, but of another class than `T`.
- `Err(FjageError::InvalidArgument)` means the message has no recipient, or the agent ID has no gateway. Nothing is sent.
- `Err(FjageError::AuthFailure)` means the master container refused the request for lack of authentication.

The reply goes to the request that is waiting for it, even if another thread is waiting in a receive call that would accept it.

## Receiving

```rust
gw.receive(timeout: impl Into<Timeout>) -> Result<Option<GenericMessage>>
gw.receive_by_type<T: Message>(timeout: impl Into<Timeout>) -> Result<Option<T>>
gw.receive_reply<T: Message>(message_id: &str, timeout: impl Into<Timeout>) -> Result<Option<T>>
gw.receive_if<T: Message>(filter: impl Fn(&T) -> bool, timeout: impl Into<Timeout>) -> Result<Option<T>>
```

- `receive()` takes the next message of any class.
- `receive_by_type()` takes the next message of class `T`, or of a registered child class of `T`.
- `receive_reply()` takes the reply to the message with the given ID.
- `receive_if()` takes the next message of class `T` that the filter accepts. The filter runs while the gateway is locked, so it must be quick, must not call the gateway, and must not wait for another thread that uses the gateway. It sees each message once per call.

Each returns `Ok(None)` if no such message arrives in time. Messages that a call does not take stay in the queue for other calls.

A gateway receives messages addressed to its own agent ID, and messages published on the topics it has subscribed to.

## Topics

```rust
gw.subscribe(topic: &AgentID) -> bool
gw.unsubscribe(topic: &AgentID) -> bool
```

`subscribe()` returns `false` only if the gateway is closed. `unsubscribe()` also returns `false` if the gateway was not subscribed to the topic. Given the agent ID of an agent, they act on that agent's notification topic.

```rust
let news = gw.topic("news");
gw.subscribe(&news);

while let Some(msg) = gw.receive(1000)? {
    println!("{:?}", msg.get("headline"));
}
```

## Parameters

```rust
aid.get<T: FromValue>(param: &str) -> Result<T>
aid.get_indexed<T: FromValue>(param: &str, index: i32) -> Result<T>
aid.get_all() -> Result<Parameters>
aid.get_all_indexed(index: i32) -> Result<Parameters>
aid.set(param: &str, value: impl Into<Value>) -> Result<Value>
aid.set_indexed(param: &str, index: i32, value: impl Into<Value>) -> Result<Value>
```

`get()` reads a parameter. The type asked for is the type of the result:

```rust
let language: String = shell.get("language")?;
let gain: Option<f64> = amplifier.get("gain")?;
```

A parameter that has no value reads as `None` when an `Option` is asked for, and as an error otherwise.

`set()` changes a parameter and returns the value that the agent reports afterwards, which may differ from the one asked for. A number that is `NaN` or infinite, or a `Value::Null`, cannot be set, and the call fails with `FjageError::InvalidArgument`.

The `_indexed` forms reach a parameter with an index, such as `gain` of channel 1. `get_all()` reads every parameter of the agent into a `Parameters`, which works as a `BTreeMap<String, Value>`. The keys are the names that the agent reports, which are qualified, such as `org.example.AmplifierParam.gain`. Its `get()`, `get_as()` and `contains_key()` also accept the short name, `gain`. The exact name is tried first, and the short name is found only if exactly one qualified name ends in it. `key()` gives the full name for a short one, and `into_map()` gives the plain map.

A parameter whose value is a Java enum is read with `get::<String>()`, which gives the name of the value in the form that Java sends for that enum, such as `HIGH` or `org.example.Mode.ACTIVE`, or with `get::<E>()` for an enum `E` marked with `#[fjage::enumeration]`. It is set the same way, if the agent accepts the name as text. Read as a `Value`, it is the map with `clazz` and `data` described under [Values](#values), and setting that map back sets the enum.

```rust
let all = amplifier.get_all()?;
let gain: Option<f64> = all.get_as("gain");
```

| Error | Meaning |
|---|---|
| `FjageError::ParameterUnavailable` | The agent's answer does not contain the parameter. |
| `FjageError::Timeout` | The agent did not answer in time, or the connection is down and the send queue is full. |
| `FjageError::Protocol` | The value is not of the type asked for, or the answer is not a parameter response. |
| `FjageError::InvalidArgument` | The agent ID has no gateway, or the value is `Value::Null` or a number that is `NaN` or infinite. |

## Errors

```rust
pub enum FjageError {
    Timeout,
    ParameterUnavailable(String),
    GatewayClosed,
    ConnectionFailed(std::io::Error),
    ConnectionLost,
    Protocol(String),
    InvalidArgument(String),
    AuthFailure(String),
}
```

| Error | Meaning |
|---|---|
| `Timeout` | A parameter or lookup call got no answer in time. |
| `ParameterUnavailable` | The agent's answer does not contain the parameter. |
| `GatewayClosed` | The gateway is closed, or was closed while the call was waiting. |
| `ConnectionFailed` | The first connection could not be made. |
| `ConnectionLost` | The connection was lost for good while the call was waiting, or was lost with `fail_fast` on. |
| `Protocol` | An answer arrived, but not of the kind expected. |
| `InvalidArgument` | An argument cannot be used, such as a request with no recipient. |
| `AuthFailure` | The master container refused a request for lack of authentication, or refused the credentials when the gateway connected again. |

`FjageError` implements `std::error::Error` and `Display`.

## Logging

The crate logs through the standard `log` crate. Its messages go to whatever logger the program has set up, and nowhere if it has none.

## References

fjåge project (2026a). *fjåge Gateway API specification*. `gateways/Gateways.md` in the fjåge repository. https://github.com/org-arl/fjage/blob/master/gateways/Gateways.md

fjåge project (2026b). *fjåge developer's guide*. https://org-arl.github.io/fjage/
