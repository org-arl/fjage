# Rust gateway design

This document describes a new fjåge gateway written in Rust, with C and C++ interfaces built on top of it. It records what the gateway does, how each language sees it, and the order in which it is built. API names in the examples are proposals until the headers are written.

## Scope

The work covers the fjåge gateway only: a Rust crate, a C interface, a C++ interface, the seven fjåge messages in each language, tests and packaging.

A UnetSocket layer for the same three languages comes later. Nothing for it is built now, but the design leaves room for it, as described under "Unet layer".

The existing C gateway in `gateways/c` is unrelated to this work. No code or tests are taken from it. It stays in the repository for now and will be deprecated later. The new library reuses the names `fjage.h` and `libfjage`, because the two libraries are never used together.

## Sources

The gateway specification (fjåge project 2026a) and the JSON protocol it refers to (fjåge project 2026b) define the behavior. The specification is followed in its draft form, which adds named errors and connection states. Where they leave a choice to the implementation, the choice is stated in this document. Defaults for those choices were set after comparing the Java, Python and JavaScript gateways in this repository and the Julia gateway (Fjage.jl project 2026).

## Layers

The gateway has three layers.

The `fjage` Rust crate holds the whole gateway: connection, JSON protocol, message queues, directory queries and parameter access. It is published as a normal crate and is the Rust gateway.

The C layer is a second, small Rust crate, `fjage-c`. It exports C functions over the `fjage` crate and builds the `libfjage` binary. The C concerns are kept out of the `fjage` crate so that the Rust API does not take on the shape of the C one.

The C++ layer is a header that wraps the C functions in classes. It has no binary of its own.

Rust was chosen for the core because a Rust library needs only the system C library at run time, and because the compiler checks the thread safety rules that the design relies on.

## Files

Everything lives under `gateways/rust`.

- `fjage/` is the Rust crate. Its module `fjage::messages` (`fjage/src/messages.rs`) holds the seven fjåge messages.
- `fjage-derive/` is a small crate holding the macro behind the Rust message attribute. The `fjage` crate re-exports it, so users depend on `fjage` alone.
- `fjage-c/` is the C layer.
- `fjage-c/include/fjage.h` and `fjage-c/include/fjage.hpp` are the C and C++ gateway interfaces. They contain no message classes.
- `fjage-c/include/fjage/messages.h` and `fjage-c/include/fjage/messages.hpp` define the seven fjåge messages for C and C++.
- `examples/` holds the same example programs in Rust, C and C++, each built against the layers above in the way a user's program would be.
- `README.md` explains how to build and use the gateway.

## Gateway behavior

### Connection

The gateway connects over TCP. WebSocket is not supported.

A serial port connection is planned but not built yet. The connection is kept behind a small internal interface for reading and writing lines, so a serial port can be added beside TCP without changing the rest of the gateway. It will use the `serialport` crate (serialport-rs project, 2024), since serial code is hard to test here, least of all on Windows. The crate will sit behind a build switch, so a program that needs only TCP does not include it. Serial support will add one constructor that takes a device name, a baud rate and the framing settings.

One reader thread per gateway owns the read side of the connection. It answers `{"alive": true}` from the master, reconnects when the connection drops, and places incoming messages on a queue. Callers block on the queue with a timeout. No async runtime is used, because a gateway has a single connection.

The gateway agent's name is `gateway-` followed by a UUID written as 32 hexadecimal characters, with no dashes. On connecting, the gateway sends an `auth` action carrying this name, and credentials if the user supplied any. It then sends its subscription list.

On `action: shutdown` from the master, the gateway stops and does not reconnect. The gateway never sets `sentAt` on a message.

### Subscriptions

`subscribe()` and `unsubscribe()` update a list of topics kept in the gateway. The gateway tells the master about the list with the `wantsMessagesFor` action, and sends the list again after every reconnect.

The master sends a connection every message until it has read that connection's list, so a gateway that has just connected can be sent messages meant for others. The gateway therefore keeps an incoming message only if it is addressed to the gateway's own agent or to a topic in the list, as fjagepy does, and ignores the rest.

### Reconnection

When an established connection is lost, the gateway tries to connect again after a fixed delay, and keeps trying until it succeeds or is closed. There is no retry limit.

While the gateway is reconnecting:

- A call blocked in `receive()` or `request()` keeps waiting until its own timeout.
- A parameter call or directory query that is waiting keeps waiting, within its timeout. One that starts now queues its request and waits in the same way.
- A message passed to `send()` is placed on an outgoing queue and sent, in order, once the connection is back.

A setting called fail-fast changes the second point: with it on, a lost connection at once fails every waiting `request()`, parameter call and directory query with a connection-lost error. A waiting `receive()` is not affected, since it only reads the incoming queue.

If reconnection is switched off, a lost connection closes the gateway. Calls that were waiting fail with a connection-lost error.

The first connection is attempted once. If it fails, no gateway is created.

### Sending

`send()` returns true when the message was written to the connection, or queued while reconnecting. It returns false when the gateway is closed, or when the message is certain not to be delivered because it has no recipient. It never blocks and never reports an error in any other way.

When the outgoing queue is full, the oldest message is dropped and the drop is logged, since that message was already reported as sent.

### Receiving

Messages that no caller is waiting for are kept on the incoming queue. When it is full, the oldest message is dropped.

`receive()` can filter by message class, by the ID of the message being replied to, or by a callback. A filter by class also matches registered child classes.

A message received without naming a class arrives as a generic message that keeps its fields and its original class name, and serializes back unchanged.

### Closing

`close()` sends `{"alive": false}`, closes the connection, discards the outgoing queue and wakes every blocked call. Those calls fail with a gateway-closed error.

On a closed gateway, `send()`, `subscribe()` and `unsubscribe()` return false, `close()` and `flush()` do nothing, and every other call fails with a gateway-closed error.

A `shutdown` request from the master also closes the gateway, and it does not connect again. Calls that were waiting fail with a connection-lost error.

### Failures

A failed call reports one of the errors that the specification names:

| Error | Cause |
|---|---|
| Timeout | A parameter call or directory query got no answer in time. |
| Parameter unavailable | The agent's answer does not contain the parameter. |
| Gateway closed | The gateway is closed, or was closed while the call was waiting. |
| Connection failed | The first connection could not be made. |
| Connection lost | The connection was lost while the call was waiting, and the gateway does not reconnect or fail-fast is on. Also a shutdown asked for by the master. |
| Protocol | An answer arrived, but not of the type expected. |

A wrong argument, such as a negative timeout that is not one of the named values, is reported as an invalid argument and nothing is sent.

Running out of time in `receive()` or `request()` is not a failure. The call returns no message.

A directory query that finds nothing is not a failure either: `agentForService()` returns no agent, and the list queries return an empty list.

Each language reports these errors in its own way: a `Result` in Rust, an error code in C, and an exception in C++. The cause is also written to the log.

The log has the levels error, warning, info and debug. A failed connection or a lost connection that closes the gateway is an error. A failed call, a dropped message or a field of the wrong type is a warning. A reconnection is info, and each JSON line sent or received is debug. The level is a setting for the whole process and starts at warning, so a healthy program prints nothing.

The Rust crate logs through the standard `log` crate (Rust Project Developers, 2024), so a Rust program uses whatever logger it already has. The C layer supplies a logger that writes to standard error, with the level set by `fjage_setLogLevel()`.

### Settings

Every number that governs the behavior above is a setting. Settings are passed in one options value when the gateway is created.

| Setting | Default | Changeable on a live gateway |
|---|---|---|
| Incoming queue size | 256 messages | no |
| Outgoing queue size | 256 messages | no |
| Reconnect | on | no |
| Reconnect delay | 1 s | no |
| Connect timeout | 10 s | no |
| Request timeout | 1000 ms | yes |
| Directory timeout | 6000 ms | yes |
| Credentials | none | no |
| Fail-fast | off | no |

### Timeouts

Only `receive()` and `request()` take a timeout argument. A timeout is given in milliseconds, or as one of three named values: do not block (0), block until a message arrives (-1), or use the gateway's request timeout.

Directory queries and parameter `get()` and `set()` take no timeout argument, in any of the three languages. Directory queries use the gateway's directory timeout, and parameter access uses its request timeout. A user who needs a different value changes the setting on the gateway.

### Encoding

Numeric arrays are decoded from both the plain JSON form and the compressed base64 form. The gateway encodes numeric arrays in base64 when sending.

In JSON, an array of complex numbers is a float array with real and imaginary parts alternating, together with a boolean field that has the same name and the suffix `__isComplex`. No fjåge message has a complex field, so the library has no special type for one. A message that needs one lists both fields, for example a float array `samples` and a boolean `samples__isComplex`. A better form can be added with the Unet layer, which has such messages.

JSON cannot carry a `NaN`. A float or double field that holds `NaN` is left out of the JSON when sending, as Fjage.jl does (Fjage.jl project, 2026). A field that is missing from an incoming message keeps its default value. A message can therefore use `NaN` as the default of a float field to mean that the field is not set.

When an incoming JSON value does not fit the type of a message field, for example a string where a number is expected, the field keeps its default value and the mismatch is logged. A newer fjåge that sends an unexpected value then does not break an older program.

### Thread safety

- A gateway may be shared between threads. Any thread may call send, receive or request on it at the same time.
- Each incoming message is delivered to exactly one caller. A request matches its reply by message ID, so a thread reading a parameter cannot take a notification that another thread is waiting for.
- A message belongs to one thread at a time. It may be handed to another thread but not used from two at once.
- A filter callback runs on the thread that called receive, never on the reader thread. A filter must not call back into the gateway.

## Messages

### Typed messages

The compiled library contains no message classes. A message class is always defined in source code that is compiled into the user's program. The seven fjåge messages are defined this way too, through the same public mechanism that a user has for their own messages.

A message of a defined class is a proper typed structure in all three languages. The caller names the class it wants when it receives, and gets a structure of that class. The dictionary form is used only when the caller asks for a message of any class.

Parameter `get()` and `set()` need `ParameterReq` and `ParameterRsp` inside the core. The core builds and reads these as generic messages, so it still has no message classes of its own.

### Definitions

| Language | fjåge messages | User messages |
|---|---|---|
| Rust | module `fjage::messages` | any struct in the user's code |
| C | header `fjage/messages.h` | the user's own header or source file |
| C++ | header `fjage/messages.hpp` | the user's own header or source file |

In Rust, a message is a plain struct with an attribute that supplies the fully qualified class name, the parent class if any, and the default performative. The decoding code is generated for the struct when the program is compiled.

In C, a message is described once as a field list, and a macro turns the list into both the struct and a field table:

```c
#define MyStatusNtf_FIELDS(F)      \
    F(int32_t,     count,   0)     \
    F(String,      label,   NULL)  \
    F(array(float), samples, NULL)

FJAGE_MESSAGE(MyStatusNtf, "com.example.MyStatusNtf",
              Performative_INFORM, MyStatusNtf_FIELDS)
```

The field table lists the name, type and position of each field in the struct, as worked out by the user's own compiler. The library uses the table to decode JSON into the struct's memory and to encode from it. The struct layout therefore never becomes part of the library's binary interface, and a program built with an older header keeps working with a newer library.

A user who prefers not to use the macro can write the struct and the field table by hand. This form is documented as the fallback.

A child class starts its field list with the parent's list:

```c
#define ChildNtf_FIELDS(F)  \
    ParentNtf_FIELDS(F)     \
    F(int32_t, extra, 0)
```

The child struct then holds the parent's fields directly, so a user writes `ntf->count` in plain C99. Pointers are never cast between child and parent struct types. A caller who asks for the parent class receives a parent struct, with the actual class name available and a call that returns the same message as the child.

In C++, a message is a struct that inherits from `fjage::Message`, with one macro line that names the class and lists the fields to carry:

```cpp
struct MyStatusNtf : fjage::Message {
  int32_t count = 0;
  std::optional<std::string> label;
  std::vector<float> samples;
  FJAGE_MESSAGE(MyStatusNtf, "com.example.MyStatusNtf",
                fjage::Performative::INFORM, count, label, samples)
};
```

A field is a `bool`, `int32_t`, `int64_t`, `float`, `double`, `std::string`, a `std::vector` of `uint8_t`, `int32_t`, `int64_t`, `float`, `double` or `std::string`, or a `std::optional` of any of these. An empty `std::optional` is not sent, which is how a C++ message leaves out a string or an array. A child class inherits from its parent struct and uses `FJAGE_CHILD_MESSAGE`, which also names the parent and lists only the child's own fields. The macro takes up to 32 fields.

### Registration

The specification's `registerMessage()` binds a class name to a definition. Here the caller names the class it wants in each call, so a class with no parent needs no registration.

Registration is needed only for a child class, because it tells the library the parent of that class. Without it, a caller who asks for the parent class would not receive the child. In Rust the call is `Gateway::register_message::<T>()`, and in C it is `Gateway_registerMessage(T_type())`, once at startup for each child class. In C++ the definition macro registers each class by itself when the program starts.

### fjåge messages

The seven messages are `ShellExecReq`, `GetFileReq`, `PutFileReq`, `DeleteFileReq`, `GetFileRsp`, `ParameterReq` and `ParameterRsp`. They are written by hand, once per language. A test against a live container sends and receives each of them in each language, which catches a mistake in any copy.

## Rust interface

The Rust API follows the Groovy API, with method names in snake_case as Rust expects. This section is a draft: the names and forms below are fixed by use in the examples, and the internals are worked out while the crate is built.

### Results

Every call that can fail returns a `Result`. The error type is the enum `FjageError`, with one case for each error: `Timeout`, `ParameterUnavailable`, `GatewayClosed`, `ConnectionFailed`, `ConnectionLost`, `Protocol` and `InvalidArgument`.

Running out of time is not a failure. A call that waits returns `Ok(None)` when nothing arrived in time, which is the null that the other gateways return:

```rust
match gw.receive(1000)? {
    Some(msg) => println!("{}", msg.class_name()),
    None => println!("nothing yet"),
}
```

### Gateway

```rust
Gateway::new(hostname, port) -> Result<Gateway>
Gateway::with_options(hostname, port, options) -> Result<Gateway>
Gateway::register_message::<T>()

gw.agent_id() -> &AgentID
gw.agent(name) -> AgentID
gw.topic(name) -> AgentID
gw.topic_for_agent(&agent, name) -> AgentID
gw.subscribe(&topic) -> bool
gw.unsubscribe(&topic) -> bool
gw.agent_for_service(service) -> Result<Option<AgentID>>
gw.agents_for_service(service) -> Result<Vec<AgentID>>
gw.agents() -> Result<Vec<AgentID>>
gw.services() -> Result<Vec<String>>
gw.can_locate_agent(&agent) -> Result<bool>
gw.set_timeout(duration)
gw.set_directory_timeout(duration)
gw.flush()
gw.close()
```

`Options` is a struct with public fields and a `Default`, so a user writes only what differs:

```rust
let options = Options { reconnect: false, ..Default::default() };
let gw = Gateway::with_options("localhost", 1100, options)?;
```

`can_locate_agent` asks the master for its list of agents and looks for the agent in it. The gateway never sends the `containsAgent` action, which only covers the master's own container.

A gateway may be used from several threads through a shared reference. It closes when `close()` is called or when it goes out of scope.

### Send and receive

```rust
gw.send(&msg) -> bool
gw.request::<T>(&msg, timeout) -> Result<Option<T>>
gw.receive(timeout) -> Result<Option<GenericMessage>>
gw.receive_by_type::<T>(timeout) -> Result<Option<T>>
gw.receive_reply::<T>(message_id, timeout) -> Result<Option<T>>
gw.receive_if(|msg: &T| ..., timeout) -> Result<Option<T>>
```

The four receive forms carry the same names as in C. `T` is the message type wanted, and `GenericMessage` accepts any class. `receive_reply` takes a message that is both a reply to the given ID and of the type wanted.

`request` takes the first reply to its message, whatever its class. If that reply is not of the type wanted, the call fails with a protocol error that names the class and performative of the reply. A caller who expects replies such as a plain `AGREE` or `REFUSE` asks for a `GenericMessage`.

A timeout is a number of milliseconds, a `Duration`, or one of `Timeout::NonBlocking`, `Timeout::Blocking` and `Timeout::Default`.

### Agents and parameters

```rust
agent.name() -> &str
agent.is_topic() -> bool
agent.send(&msg) -> bool
agent.request::<T>(&msg, timeout) -> Result<Option<T>>
agent.get::<T>(param) -> Result<T>
agent.get_indexed::<T>(param, index) -> Result<T>
agent.get_all() -> Result<BTreeMap<String, Value>>
agent.get_all_indexed(index) -> Result<BTreeMap<String, Value>>
agent.set(param, value) -> Result<Value>
agent.set_indexed(param, index, value) -> Result<Value>
```

One `get` and one `set` serve every parameter type, because Rust picks the type from the variable:

```rust
let interval: i32 = weather.get("interval")?;
let gains: Vec<f32> = modem.get("gains")?;
weather.set("units", "metric")?;
```

The types are the same as in C: boolean, 32-bit and 64-bit integer, double, string, and arrays of bytes, integers, floats, doubles and strings. `set` returns the value the agent reports after the change.

Parameter access always needs an answer, so here a missing answer is an error. The call fails with `Timeout` if the agent does not reply in time, with `ParameterUnavailable` if the agent's answer does not contain the parameter, and with `Protocol` if the answer is not a `ParameterRsp` or the value is of another type.

A parameter may exist and have no value. A caller who expects that asks for an `Option`, as in `agent.get::<Option<i32>>("x")`, and gets `None`.

`get_all` returns every parameter the agent reports, under the names the agent uses.

### Message definitions

A message is a plain struct with one attribute that gives the class name and the default performative:

```rust
#[fjage::message("com.example.WeatherForecastReq", perf = Request)]
pub struct WeatherForecastReq {
    pub city: Option<String>,
    pub days: i32,
    #[default(-1.0)]
    pub min_temperature: f64,
}
```

- The attribute adds the fields every message has: `message_id`, `perf`, `recipient`, `sender`, `in_reply_to` and `sent_at`. A user then writes `req.recipient`, as in the other languages.
- Field names are written in snake_case and sent in camelCase, so `min_temperature` is `minTemperature` in the JSON. A field whose JSON name does not follow this rule gives the name explicitly.
- A field that may be absent is an `Option`. A float that holds `NaN` is also left out when sending.
- A field starts at zero, empty or `None` unless it gives a default.
- A child class names its parent in the attribute and repeats the parent's fields.

A message is built by naming the fields that differ from their defaults:

```rust
let req = WeatherForecastReq { city: Some("Singapore".into()), ..Default::default() };
```

`Gateway::register_message::<T>()` is needed only for a child class, so that a filter by the parent class matches it. Every other message works without registration, because the caller names the type in `receive_by_type::<T>()` or `request::<T>()`.

### Generic messages

`GenericMessage` holds a message of any class as a class name and a set of named values:

```rust
let mut msg = GenericMessage::new("org.arl.fjage.GenericMessage", Performative::Inform);
msg.recipient = Some(weather.clone());
msg.set("text", "hello");
msg.set("data", vec![1, 2, 3]);
gw.send(&msg)?;

if let Some(ntf) = gw.receive(5000)? {
    println!("{} {:?}", ntf.class_name(), ntf.get("text"));
    let forecast: Option<WeatherForecastNtf> = ntf.to();
}
```

A named value is a `Value`, an ordinary Rust enum. It has one case for each JSON type, and one for each kind of numeric array, so that a large array such as a recorded signal stays compact and keeps its element type when a message is sent on. It is the crate's own type, so the JSON library can be changed later without breaking users. Unlike in C, nested lists and maps are fully usable.

### Dependencies

The crate depends on the `log` crate for logging, and on a small set of crates for the message attribute, which is a compile-time tool and adds nothing to the built program. JSON is read and written with the `serde_json` crate (Tolnay, 2024). The base64 form of numeric arrays is handled by a short piece of the crate's own code, checked against the standard test values. The gateway reads JSON from the network, where input may be broken or cut off, and a widely used and well tested reader is safer there than new code.

Rust dependencies are compiled into the library. A C or C++ user gets one library file and the headers, and needs neither Rust nor any other package. A dependency costs them only some size in the library file. A Rust user sees the dependencies in the build. The Rust API can stay at a 0.x version and change while experience is gained.

## C interface

### Handles

Handles are pointers to incomplete struct types: a gateway, an agent ID and a message each have their own type. The compiler then rejects a message passed where a gateway is expected.

An agent ID keeps a reference to the gateway that created it. Sending, requesting and parameter access need only the agent ID. The sender and recipient of a received message are agent IDs of this kind, so a reply can be sent through `msg->sender`. They are released with the message; `AgentID_copy` makes a copy that outlives it.

### Naming

An exported name is always `fjage_` followed by the short name, for example `fjage_Gateway`, `fjage_new_Gateway`, `fjage_Gateway_agentForService` and `fjage_GetFileReq`. Macros that define things, such as `FJAGE_MESSAGE`, are in upper case.

The header also defines the short names, which follow the Groovy and Java names. Names such as `Gateway` and `Message` are common in other libraries, so a user whose program has a clash switches the short names off with `#define FJAGE_NO_SHORT_NAMES` before including the header.

The short names follow fixed rules.

| Groovy | C |
|---|---|
| `new X(...)` | `new_X(...)` |
| `obj.method(...)` | `X_method(obj, ...)`, same camelCase name |
| `X.CONSTANT` | `X_CONSTANT` |
| `obj.field` | `obj->field` |
| named argument `filename: 'a'` | `.filename = "a"` |
| `aid << msg` | `AgentID_request(aid, ...)` |

### Timeout values

C has no optional arguments, so `receive` and `request` always take a timeout. The three named values are `Gateway_NON_BLOCKING` (0), `Gateway_BLOCKING` (-1) and `DEFAULT_TIMEOUT` (-2), which stands for the gateway's request timeout. Any other negative value is an invalid argument.

### Error codes

A function that can fail takes `int *err` as its last argument and stores an error code there. A caller who does not need the code passes `NULL`. The codes are `FJAGE_OK` (0) and the negative values `FJAGE_ERR_TIMEOUT`, `FJAGE_ERR_CLOSED`, `FJAGE_ERR_CONNECTION_FAILED`, `FJAGE_ERR_CONNECTION_LOST`, `FJAGE_ERR_PARAM_UNAVAILABLE`, `FJAGE_ERR_PROTOCOL` and `FJAGE_ERR_INVALID_ARGUMENT`.

The function still returns its result directly. It returns `NULL` or false both when it fails and when it has nothing to return, and the code tells the two apart:

```c
int err;
GetFileRsp *rsp = AgentID_request(shell, GetFileRsp, req, 1000, &err);
if (rsp == NULL && err == FJAGE_OK) printf("no reply in time\n");
if (rsp == NULL && err == FJAGE_ERR_CLOSED) printf("gateway closed\n");
```

The code is the caller's own variable, so threads that share a gateway do not disturb each other.

`send`, `subscribe` and `unsubscribe` return a `bool` and take no error argument. `new_Gateway` returns `NULL` with `FJAGE_ERR_CONNECTION_FAILED` if the first connection fails.

### Message use

A message to be sent is built with the macro `fjage_new`, which takes the message type and then the fields to set, for example `fjage_new(GetFileReq, .filename = "log.txt")`. It works for any defined message with no extra step.

The Groovy-like form `new_GetFileReq(...)` needs one extra line for each message, because a C macro cannot define another macro:

```c
#define new_GetFileReq(...) FJAGE_NEW_(GetFileReq, __VA_ARGS__)
```

`fjage/messages.h` carries this line for each of the seven fjåge messages. A user who defines a message adds the line, or uses `fjage_new` directly.

Both forms expand to a C99 struct literal that first sets the defaults and then applies the fields given by the caller. The result is a pointer that is valid until the end of the enclosing block, so it can be written inline in a call. It must not be returned from a function, and it can only be used inside a function, not to set a file-level constant.

C has no overloading, so each filter has its own function: `Gateway_receive(gw, timeout)` takes any message, `Gateway_receiveByType(gw, T, timeout)` takes a message of one class, `Gateway_receiveReply` takes the reply to a message ID, and `Gateway_receiveIf` takes a callback.

A received message is returned already decoded, as a pointer to its struct. The library allocates the struct together with its strings and arrays. An array field `x` has its length in `x_length`.

`Gateway_receive` returns a `Message`, which stands for a message of any class. `new_Message(clazz, perf)` makes one of a class that has no struct, such as `org.arl.fjage.GenericMessage`. `Message_getClassName` gives the actual class, and `Message_as(T, msg)` gives the same message as a struct of type `T`. Its fields are read and written by name, with one function per type, for example `Message_getDouble(msg, "temperature", &t)` and `Message_setString(msg, "text", "hello")`. The types are boolean, 32-bit and 64-bit integer, double and string, and arrays of bytes, integers, floats, doubles and strings. The same functions reach a field that a message struct does not list, such as the `value` field of `ParameterRsp`, whose type depends on the parameter. Fields are set by name only on a message that the library allocated, not on one built with `fjage_new`.

A value nested inside another value, such as a list of maps, cannot be read from C. This can be added later if a need appears.

### Parameters

Parameters are read and written by name, with an optional index, through one function per type, for example `AgentID_getInt` and `AgentID_setFloats`. The types are the same as for message fields. Indexed parameters such as `agent[1].name` use the same functions with the index given.

A getter for a single value returns true and stores the value through a pointer. A getter for text or an array returns the value itself. When a getter returns false or `NULL`, the error code says why: `FJAGE_OK` means the parameter exists but has no value, and `FJAGE_ERR_PARAM_UNAVAILABLE` means the agent does not have it.

A setter returns true if the agent's answer contains the parameter. A setter for a single value can also store the value the agent reports, which may differ from the one asked for.

Reading all parameters of an agent in one call is not offered in C, since the reply is a map of mixed values. A `NULL` parameter name is an invalid argument, and a caller who wants all parameters sends a `ParameterReq`.

### Memory

- Whatever the library returns as a pointer, the caller releases with `fjage_free()`. The one function serves a gateway, an agent ID, a message, text, an array, and a list of strings or agent IDs with its items.
- The library records each pointer it returns and what it is. `fjage_free()` looks the pointer up, so it needs no count for a list, and it leaves alone and logs a pointer that the library did not return or has already released. A function for each type would let the compiler check the type, but could not catch a second release or the release of a borrowed pointer, which are the costlier mistakes.
- A message built with `new_X()` lives in the caller's block and is not released. The library copies what it needs when the message is sent.
- `Gateway_close` closes the gateway and wakes blocked calls, but does not release it, so other threads can still call it safely and get `FJAGE_ERR_CLOSED`. `fjage_free` on the gateway releases it, and must be called only when no other thread is using it.
- An agent ID may outlive its gateway. Calls on it then fail with `FJAGE_ERR_CLOSED`.
- A handle must not be used after it is released. This cannot be enforced in C and remains the caller's obligation.

### Settings

`new_Gateway(host, port, options, err)` takes an options struct, or `NULL` for the default settings. The user first fills the struct with defaults through an init function and then changes what is needed.

## C++ interface

The C++ header `fjage.hpp` mirrors the Groovy API in the namespace `fjage` and calls the C functions. It needs C++17 and has no binary of its own. C++ users include the `.hpp` headers and never see the C macros, because the struct literals in those macros are not valid C++.

### Classes

`Gateway` connects in its constructor, and is closed and released when it goes out of scope. `close()` closes it earlier and leaves the object safe to call. It can be moved but not copied. `AgentID` is a small value that can be copied freely. `Message` is the base of every message class and holds the common fields `messageID`, `perf`, `recipient`, `sender`, `inReplyTo` and `sentAt`. A message gets its ID when it is constructed, as in Java. `GenericMessage` is a message of any class, with `get<T>(name)` and `set(name, value)` for its fields, `getClassName()` and `as<T>()`, which gives the same message as a defined class. It can be moved but not copied.

An `AgentID` that comes from a gateway, or from a message that a gateway received, can send, make requests and reach parameters. One that the user builds from a name alone, as in `AgentID("echo")`, only names a recipient.

### Calls

The message class wanted is a template argument, and the timeout is a default argument. `gw.receive<T>(timeout)` returns the next message of class `T` or of a child of `T`, and `gw.receive(timeout)` returns a `GenericMessage` of any class. `receiveReply<T>(msg)` and `receiveIf<T>(filter)` follow the C functions of the same names. `request<T>(msg)` is offered by both `Gateway` and `AgentID`, and `aid << msg` is a request that returns a `GenericMessage`. The timeout defaults to the gateway's request timeout for `request` and to 0 for the receive calls.

Parameters are read with `aid.get<T>(name, index)` and written with `aid.set(name, value, index)`, with the index left out for a plain parameter. `get` is empty only when the parameter has no value, and `set` returns the value the agent reports after the change. Reading all parameters in one call is not offered, for the same reason as in C.

### Results

A failed call throws. The errors are classes with the names the specification gives: `FjageTimeoutError`, `ParameterUnavailableError`, `GatewayClosedError`, `ConnectionFailedError`, `ConnectionLostError` and `ProtocolError`. All derive from `FjageError`, which derives from `std::runtime_error`. A wrong argument throws `std::invalid_argument`.

A result that may be absent without any failure is a `std::optional`: a message from `receive` or `request` when none arrives in time, the agent from `agentForService` when none provides the service, and a parameter that has no value. `send`, `subscribe` and `unsubscribe` return `bool` and do not throw.

An `AgentID` built from a name alone throws `std::invalid_argument` when asked to make a request or reach a parameter, and returns false from `send`.

### Layout

A C++ message is not laid out like a C struct, so the C++ header does not use the C field tables. To send, it makes a library message of the right class, sets each field by name and sends that. To receive, it asks the library for a message of the wanted class and reads each field by name. The C functions it uses are the ones that end in an underscore in `fjage.h`.

## Examples

The same task in four languages. The Groovy version is the reference.

```groovy
def gw = new Gateway('localhost', 1100)
def shell = gw.agentForService(Services.SHELL)
def rsp = shell << new GetFileReq(filename: 'log.txt')
println rsp.contents.length
gw.close()
```

Rust:

```rust
let gw = Gateway::new("localhost", 1100)?;
let shell = gw.agent_for_service(Services::SHELL)?.expect("no shell agent");
let req = GetFileReq { filename: Some("log.txt".into()), ..Default::default() };
if let Some(rsp) = shell.request::<GetFileRsp>(&req, Timeout::Default)? {
    println!("{}", rsp.contents.map_or(0, |c| c.len()));
}
```

C:

```c
Gateway *gw = new_Gateway("localhost", 1100, NULL, NULL);
if (gw == NULL) return 1;
AgentID *shell = Gateway_agentForService(gw, Services_SHELL, NULL);

GetFileRsp *rsp = AgentID_request(shell, GetFileRsp,
    new_GetFileReq(.filename = "log.txt"), DEFAULT_TIMEOUT, NULL);
if (rsp != NULL) printf("%zu\n", rsp->contents_length);

fjage_free(rsp);
fjage_free(shell);
fjage_free(gw);
```

C++:

```cpp
fjage::Gateway gw("localhost", 1100);
auto shell = gw.agentForService(fjage::Services::SHELL);
if (!shell) return 1;
fjage::GetFileReq req;
req.filename = "log.txt";
auto rsp = shell->request<fjage::GetFileRsp>(req);
if (rsp && rsp->contents) std::cout << rsp->contents->size() << "\n";
```

In C++ the timeout on `request` and `receive` is a default argument, so it is left out here. As the specification requires, it defaults to the gateway's request timeout for `request` and to 0 for `receive`.

## Platforms

Development and testing happen on macOS and Linux, with clang and GCC. Windows support follows later.

The C header keeps to plain C99 and avoids compiler extensions. The C++ header needs C++17.

The first targets are 64-bit: x86-64 and 64-bit ARM. Three rules keep 32-bit targets possible later.

- Integer fields use fixed-width types. A Java `long` is `int64_t` in C and `i64` in Rust, and a Java `int` is `int32_t` and `i32`. The C type `long` is never used, since its size differs between systems.
- Sizes and lengths are `size_t` in C and `usize` in Rust, with no assumption about their width. A length read from JSON is checked before it is converted.
- No pointer is stored in an integer, and field tables hold positions as `size_t`.

On Windows, C functions are called the same way by every compiler, so one DLL serves MSVC, clang and MinGW. The only part that depends on the user's compiler is the header, and there only the two C macros. MSVC is intended to work, but it is not tested during the first stage. If MSVC rejects a macro, the by-hand message definition remains available, and the problem is dealt with when Windows support is taken up.

## Testing

A new Gradle gateway test starts a real `MasterContainer` and drives the gateway against it, in the manner of the existing JavaScript and Python gateway tests. All tests are written new for this gateway.

The Rust crate has its own tests against a small stand-in for the master, written in the test itself. These cover the protocol details and reconnection, including queued sends and the subscription list after a reconnect.

The Gradle test `fjagersTest` starts a real `MasterContainer` and runs three test programs against it: the Rust live tests, a C program and a C++ program. The C and C++ programs are built by `fjage-c/Makefile` and run with the address and undefined behavior checkers of the compiler switched on.

No fjåge message has a parent class, so the tests define a parent and child pair of their own to check receiving by parent class. These two classes also exist on the Java side of the test. The master decodes every message it relays, and a class that its JVM does not have reaches the other gateway as a plain `org.arl.fjage.Message` with its fields dropped.

## Build order

First, write the two C macros and a small C file that uses them, and compile it with clang on macOS. The header design depends on these macros, so they are checked before anything is built on them. The same file is compiled with GCC when Linux testing starts.

Then write `fjage.h` by hand, before any Rust, and translate two or three examples from the fjåge documentation against it. The header is the product for C users, and settling handles, naming, ownership and failure reporting first keeps Rust internals out of it.

Then build the `fjage` crate with the seven messages, and test it against a live container.

Then add the C layer and `fjage/messages.h`, with panics caught at the boundary and turned into failed calls, followed by the two C++ headers.

Then build a throwaway second crate that includes the C layer and exports its functions again, to confirm that a later Unet library can be built this way.

Last, set up release builds for macOS and Linux on 64-bit targets, and write the documentation.

## Unet layer

The later UnetSocket layer repeats the three layers on top of fjåge. The following parts of this design exist for its sake.

- Message registration works from a second crate and carries parent classes, since many UnetStack messages have parents.
- The UnetStack schema generator will write message definitions in exactly the forms used here: attributed structs for Rust, field lists for C, and described structs for C++. Generated and hand-written messages are the same kind of thing.
- Because struct layouts are not part of the binary interface, a UnetStack release that adds a field does not force C programs to be recompiled.
- A single Unet binary will contain the fjåge C layer as well, and a program links only one of the two libraries. The build order includes an early test of this.

Typed parameter functions generated from the UnetStack parameter definitions also belong to that stage.

## Remarks

- The master learns of a new gateway a moment after the connection opens. A message sent to that gateway from elsewhere in that moment is lost. The tests wait for the new gateway's first directory answer before they send to it.
- The master sets `sentAt` on every message, but leaves it out when it writes a `GenericMessage` to JSON. A generic message relayed between gateways therefore arrives without it.
- The draft specification says C functions return a status and give their result through a pointer. This library returns the result and gives the error code through a pointer, and a change to the specification has been proposed to match.
- In C and C++, `get` with no parameter name does not return all parameters, as the specification asks. Rust offers `get_all`.
- The specification lists an optional timeout on each directory query. Leaving it out is allowed, and the gateway's directory timeout setting takes its place.
- Rust and C++ can later offer a view of a complex array as complex numbers over the same memory, without changing how it is stored.

- Building a message sets defaults and then lets the caller override them. C99 defines this, but clang warns about it by default and GCC does under `-Wextra`. The library's macros silence the warning within their own expansion only. The header never changes warning settings for the rest of the user's file.
- The warning still appears when a message is built inside an argument to a macro from elsewhere, such as `assert(AgentID_send(aid, new_X(...)))`. Building the message on the line before and passing the pointer avoids it.
- A table of the same field can be compiled into more than one source file of a program. Registration is by class name, so the duplicates are harmless.
- Prebuilt Linux binaries must be built against an old C library version so that they run on older boards.

## References

Fjage.jl project (2026). *Fjage.jl*. Master branch, accessed 27 December 2026. https://github.com/org-arl/Fjage.jl

fjåge project (2026a). *fjåge Gateway API specification*. `gateways/Gateways.md` and `gateways/LanguageMappings.md`, draft in pull request 459, accessed 28 December 2026. https://github.com/org-arl/fjage/pull/459

fjåge project (2026b). *fjåge JSON protocol*. Accessed 27 December 2026. https://org-arl.github.io/fjage/protocol.html

Rust Project Developers (2024). *log: a lightweight logging facade for Rust*. https://crates.io/crates/log

serialport-rs project (2024). *serialport: a cross-platform serial port library for Rust*. https://crates.io/crates/serialport

Tolnay, D. (2024). *serde_json: a JSON serialization file format for Rust*. https://crates.io/crates/serde_json
