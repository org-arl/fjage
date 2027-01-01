# fjåge gateway for C++

## Overview

A gateway lets a program that is not a fjåge agent talk to the agents in a running fjåge container. The program connects to the master container over TCP. It can then send messages to agents, receive messages, look up agents by the service they provide, subscribe to topics, and read or change agent parameters.

This document describes the C++ interface: the header `fjage.hpp`, which is used together with the C library `libfjage`. It assumes that the reader knows how fjåge gateways work in general. The behavior that all gateways share is set out in the gateway specification (fjåge project, 2026a), and fjåge itself is described in the developer's guide (fjåge project, 2026b).

The names follow the Groovy gateway: `gw.agentForService()`, `shell.request()`, `shell << msg`. Everything is in the namespace `fjage`.

## Setup

The header needs a C++17 compiler. It has no source files of its own, but it calls the C library, which is built from Rust sources and so needs Rust 1.85 or newer to build.

```sh
cd fjage-c
make
```

This builds `fjage-c/build/libfjage.a` and a shared library next to it. A program is compiled with the include folder and linked with the library:

```sh
c++ -std=c++17 -Ipath/to/fjage-c/include myprog.cpp path/to/fjage-c/build/libfjage.a -lm -o myprog
```

Linux needs `-lpthread -ldl` as well.

On Windows there is no `make`. The library is built with `cargo`, in the `gateways/rust-c` folder:

```sh
cargo build --release -p fjage-c
```

This builds `target/release/fjage_c.lib`, and `fjage_c.dll` next to it. A program built with Microsoft's compiler links `fjage_c.lib` and the Windows libraries `kernel32`, `advapi32`, `ntdll`, `userenv`, `ws2_32`, `dbghelp`, `bcrypt` and `synchronization`. The compiler option `/Zc:preprocessor` is required: without it, the macros in the headers do not compile. To use the DLL instead, link `fjage_c.dll.lib` and keep `fjage_c.dll` next to the program. `fjage-c/CMakeLists.txt` is a working example: it builds the library, the tests and the examples this way.

## Example

```cpp
#include <fjage.hpp>
#include <fjage/messages.hpp>
#include <iostream>

using namespace fjage;

int main() {
  try {

    Gateway gw("localhost", 5081);

    auto shell = gw.agentForService(Services::SHELL);
    if (!shell) {
      std::cout << "no agent provides the shell service\n";
      return 1;
    }

    auto language = shell->get<std::string>("language");
    if (language) std::cout << "the shell speaks " << *language << "\n";

    ShellExecReq req;
    req.command = "ps";

    auto rsp = shell->request(req, 1000);
    if (!rsp) std::cout << "no reply in time\n";
    else if (rsp->perf == Performative::AGREE) std::cout << "command accepted\n";
    else std::cout << "command not accepted: " << toString(rsp->perf) << "\n";

  } catch (const FjageError &ex) {
    std::cerr << ex.what() << "\n";
    return 1;
  }

  return 0;
}
```

More examples are in `examples/cpp`.

## Results

A call that fails throws an exception. The exception classes are listed under Errors.

A call that may have nothing to return gives a `std::optional`. `request()` returns an empty optional if no reply came in time, and `agentForService()` returns an empty optional if no agent provides the service. Neither throws.

`send()`, `drain()`, `subscribe()` and `unsubscribe()` return a `bool` and do not throw for a closed gateway.

Memory is managed by the classes. Nothing is released by hand.

Text is UTF-8. Text that is not valid UTF-8 is refused: a call that is given it throws `std::invalid_argument`, and a message that holds it is not sent. A received message that is not valid UTF-8 is dropped, and a warning is logged.

## Gateway

```cpp
Gateway(const std::string &hostname, int32_t port, const Options &options = Options());

void close();
AgentID getAgentID() const;
void setTimeout(int32_t millis);
void setDirectoryTimeout(int32_t millis);
bool drain(int32_t timeout = 5000);
void flush();
```

- The constructor connects to the master container. The first connection is tried once, and the constructor throws `ConnectionFailedError` if it does not succeed. With `credentials`, the constructor also waits for the master container to accept them, and throws the same way if the connection drops before it has answered. If the connection is lost later, the gateway connects again by itself, unless the `reconnect` option is off.
- `close()` sends what is still waiting to be sent, ends the connection, and wakes every call that is waiting on the gateway. It returns once the messages already handed to a live connection are written, or after the connect timeout if the master container stops reading; messages still waiting for a lost connection are dropped. Those calls, and later ones, throw `GatewayClosedError`. A closed gateway cannot be opened again.
- The destructor closes the gateway and releases it. No other thread may be using the gateway then.
- `getAgentID()` is the agent ID of the gateway itself.
- `setTimeout()` sets the default wait for `request()` and the wait for parameter access. `setDirectoryTimeout()` sets the wait for the lookup calls. Both take milliseconds, or -1 for no limit; any other negative value throws `std::invalid_argument`.
- If `credentials` are given and the master container refuses them, the constructor throws `ConnectionFailedError`. If it refuses them when the gateway connects again after a lost connection, the gateway closes, and the calls that are waiting and every later call throw `AuthFailureError`.
- A lookup or request that the master container refuses for lack of authentication throws `AuthFailureError`.
- `drain()` waits until the messages handed to the gateway so far are written to the connection, including those of requests and other calls. It returns `true` once they are, and `false` if the time runs out first or the gateway closes before they are written. While the gateway is reconnecting it waits for the connection. After a timeout the messages stay queued. `true` means the messages were written, not that an agent received them.
- `flush()` discards the messages that are waiting to be received.

A `Gateway` can be moved but not copied. One that has been moved from behaves as a closed gateway.

A gateway may be shared between threads. Any thread may send, receive or make requests at the same time, and each received message is given to exactly one caller. An agent ID may be shared between threads too. A message or a `Map` may be handed to another thread, but not used from two threads at once.

## Options

```cpp
Options options;
options.timeout = 500;

Gateway gw("localhost", 5081, options);
```

A new `Options` holds the defaults. `timeout` and `directoryTimeout` may be -1 for no limit. `reconnectDelay` and `connectTimeout` must be more than 0. With any other value, the constructor throws `std::invalid_argument`.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `queueSize` | `size_t` | 256 | Received messages kept until a caller takes them. When full, the oldest is dropped. |
| `sendQueueSize` | `size_t` | 256 | Messages kept for sending while the connection is down. When full, a new message is refused. The limit does not apply while the gateway is connected. |
| `reconnect` | `bool` | `true` | Connect again when the connection is lost. If off, a lost connection closes the gateway. |
| `reconnectDelay` | `int32_t` | 1000 | Wait between attempts to connect again, in milliseconds. |
| `connectTimeout` | `int32_t` | 10000 | Longest wait for one connection attempt, in milliseconds. Also the longest wait for the master container to take what is sent, after which the connection counts as lost. |
| `timeout` | `int32_t` | 1000 | Default wait for `request()`, and the wait for parameter access, in milliseconds. |
| `directoryTimeout` | `int32_t` | 6000 | Wait for the lookup calls, in milliseconds. |
| `credentials` | `std::optional<std::string>` | empty | Presented to the master container if it asks. |
| `failFast` | `bool` | `false` | Fail waiting request, parameter and lookup calls as soon as the connection is lost, instead of letting them wait out their timeout. |

## Timeouts

`request()` and the receive calls take a timeout in milliseconds, or one of three named values:

| Value | Meaning |
|---|---|
| `Gateway::NON_BLOCKING` | Return at once. |
| `Gateway::BLOCKING` | Wait until a message arrives or the gateway is closed. |
| `fjage::DEFAULT_TIMEOUT` | Wait for the gateway's request timeout. |

The timeout may be left out. `request()` then uses the gateway's request timeout, and the receive calls return at once.

Parameter access and the lookup calls take no timeout argument. They use the gateway's request timeout and directory timeout.

A timeout does not cancel a request. A request that was already sent, or is still waiting to be sent, may be carried out after the call has timed out. The same holds for a parameter that is being set.

## Agent IDs

An `AgentID` names an agent or a topic.

```cpp
AgentID gw.agent(const std::string &name) const;
AgentID gw.topic(const std::string &name) const;
AgentID gw.topicForAgent(const AgentID &agent) const;
AgentID gw.topicForAgent(const AgentID &agent, const std::string &name) const;

const std::string &aid.getName() const;
bool aid.isTopic() const;
std::string aid.toString() const;
```

- `gw.agent()` names an agent, and `gw.topic()` names a topic.
- `gw.topicForAgent(agent)` is the topic on which an agent publishes its notifications. With a name, it is the agent's topic of that name.
- `toString()` is the name, with `#` in front for a topic.
- Two agent IDs are equal if they have the same name and are both topics or both agents.

An agent ID that comes from a gateway, or from a message that the gateway received, remembers the gateway. It can send, make requests and reach parameters by itself, as shown in the sections below. It may outlive its gateway. Its calls then fail as on a closed gateway.

```cpp
explicit AgentID(std::string name, bool topic = false);
```

This constructor builds an agent ID with no gateway. Such an ID can only name a recipient or a topic. Its own `send()` returns `false`, and its `request()`, `get()`, `set()` and `getAll()` throw `std::invalid_argument`.

## Lookup

```cpp
std::optional<AgentID> gw.agentForService(const std::string &service) const;
std::vector<AgentID> gw.agentsForService(const std::string &service) const;
std::vector<AgentID> gw.agents() const;
std::vector<std::string> gw.services() const;
bool gw.canLocateAgent(const AgentID &agent) const;
```

Each asks the master container and waits up to the directory timeout. With no answer in time, the call throws `FjageTimeoutError`. It throws the same way, at once, if the connection is down and the send queue is full.

`canLocateAgent()` tells whether the agent is in the master container, or in any container or gateway connected to it.

The name of the shell service is `Services::SHELL`.

## Messages

Every message class derives from `Message`, which holds the six common fields:

| Field | Type | Meaning |
|---|---|---|
| `messageID` | `std::string` | Unique ID, set when the message is created. |
| `perf` | `Performative` | The performative. |
| `recipient` | `std::optional<AgentID>` | The agent or topic the message is for. |
| `sender` | `std::optional<AgentID>` | Set by the gateway on a received message. |
| `inReplyTo` | `std::optional<std::string>` | The ID of the message this one answers. |
| `sentAt` | `int64_t` | Time of sending, in milliseconds, when the container provides it. |

```cpp
Message();
explicit Message(Performative perf);
Message(const AgentID &recipient, Performative perf);
Message(const Message &request, Performative perf);

virtual const char *getClassName() const;
```

The last constructor makes a reply to `request`: it is addressed to the sender of `request`, and its `inReplyTo` is set. `getClassName()` gives the fully qualified fjåge class name.

A message is passed by reference, as `const Message &`. Copying a message of another class into a variable of type `Message` keeps only the six common fields, as C++ does for any derived class copied into its base.

`Performative` is an `enum class` with the values `REQUEST`, `AGREE`, `REFUSE`, `FAILURE`, `INFORM`, `CONFIRM`, `DISCONFIRM`, `QUERY_IF`, `NOT_UNDERSTOOD`, `CFP`, `PROPOSE` and `CANCEL`, and `NONE` for none. `toString(perf)` gives the name as text.

There are three kinds of message.

### fjåge messages

The messages that fjåge itself defines are in `fjage/messages.hpp`: `ShellExecReq`, `GetFileReq`, `GetFileRsp`, `PutFileReq`, `DeleteFileReq`, `ParameterReq` and `ParameterRsp`. Each is a struct whose fields are set after it is created:

```cpp
GetFileReq req;
req.filename = "log.txt";
req.offset = 100;
```

### Message definitions

A program defines a message class of its own as a struct that derives from `Message`:

```cpp
struct WeatherForecastReq : Message {
  std::optional<std::string> city;
  std::optional<std::string> country;
  int32_t days = 1;
  std::optional<Units> units;

  FJAGE_MESSAGE(
      WeatherForecastReq,
      "org.example.WeatherForecastReq",
      Performative::REQUEST,
      city,
      country,
      days,
      units)
};
```

`Units` is an enum, described under field types below.

The macro takes the struct, the fully qualified Java class name, the performative that a new message starts with, and the fields to carry. The master container must have the Java or Groovy class of that name. A message can carry up to 64 fields.

- **Field names.** A field is sent under its member name, so the names are those of the Java class. `FJAGE_NAMED(auto_, "auto")` in the list of fields gives another name to send a member under, for a name that C++ does not allow.
- **Field types.** A field is a `bool`, `int32_t`, `int64_t`, `float`, `double` or `std::string`, a `std::vector` of `uint8_t`, `int32_t`, `int64_t`, `float`, `double` or `std::string`, or a `std::optional` of any of these. Any other whole-number type, such as `uint16_t` or `long`, also works where `int32_t` does, but not inside a `std::vector`; reading a number that does not fit the type gives no value, and setting a `uint64_t` too large for an `int64_t` throws `std::out_of_range`. An agent ID is held as a `std::optional<AgentID>`; one in a received message can be used to reach that agent.
- **Complex arrays.** `FloatArray` and `DoubleArray` are for an array of `float` or `double` that may hold complex numbers. Each holds either a `std::vector<float>` or a `std::vector<std::complex<float>>` (or the same of `double`), and is made from either. `isComplex()` tells which, `real()` and `complex()` give the vector, and `size()` gives the number of values. `real()` and `complex()` throw `std::bad_variant_access` if the array is of the other kind. A field that is a plain `std::vector<float>` or `std::vector<double>` is always real: if a complex array arrives for it, a warning is logged and the field is unset, or keeps its initial value if it is not a `std::optional`. Only an array that is a field of a message is sent as complex: one inside a `Map` is sent as its real and imaginary parts in turn, and a warning is logged.
- **Lists.** A field that is a Java `List` or an array of boxed numbers, such as `List<Integer>` or `Double[]`, is written `FJAGE_LIST(hops)` in the list of fields. Without it, a `std::vector` of numbers is sent in the packed form that only a Java array of primitives such as `int[]` can read, and Java drops the whole message. `FJAGE_LIST` goes on a `std::vector` of `int32_t`, `int64_t`, `float` or `double`, or a `std::optional` of one, and does not compile on another type. To also send the member under another name, write `FJAGE_LIST(FJAGE_NAMED(auto_, "auto"))`. An empty vector is sent as an empty list. A `NaN` in the list is sent as `null`, and a `null` in a received list of `float` or `double` is read as `NaN`. The mark changes only how the field is sent: either form is read on receipt.
- **Enums.** An enum is also a field type, and travels as the name of its value, as fjåge sends enums. It needs two functions declared next to it, `const char *toString(E value)` and `bool fromString(const char *name, E &value)`; without them it does not compile. The names are those that Java sends for that enum: the short name, such as `HIGH`, for a plain Java enum, and the name with its class, such as `org.example.Mode.ACTIVE`, for an enum that implements `Parameter` or whose class is registered with `EnumTypeAdapter`.
- **Optional values.** A Java `Boolean`, `Integer` or `Long`, or an enum that may have no value, is held as a `std::optional`.
- **Defaults.** A field starts with the value its member is given in the struct.
- **Absent fields.** A field is unset if it is an empty `std::optional`, or a `float` or `double` that is `NaN`. An unset field is not sent. An infinite `float` or `double` is sent as Java sends it. A field that is missing from a received message is unset, whatever value its member starts with, as a Java field that is `null`. So is a field whose received value does not fit its type, such as an enum name that `fromString()` does not know, which is also logged. A field of a type that cannot be unset, such as an `int32_t`, keeps its initial value.

A child class derives from its parent and lists only its own fields:

```cpp
struct DetailedForecastReq : WeatherForecastReq {
  bool hourly = false;

  FJAGE_CHILD_MESSAGE(
      DetailedForecastReq,
      WeatherForecastReq,
      "org.example.DetailedForecastReq",
      Performative::REQUEST,
      hourly)
};
```

A caller who asks to receive the parent class then also receives the child class, as a parent. No registration call is needed.

A child class received as its parent is still the child: `getClassName()` gives the child's class name, and sending the message on sends the child's class and all of its fields. The parent class only shows the parent's fields; receive the child class, or a `GenericMessage`, to read the others. The text from `getClassName()` is valid for as long as the message is.

### Generic messages

A `GenericMessage` is a message of any class, with fields that are read and set by name. It needs no definition, and it is what `receive()` gives when no class is asked for.

```cpp
explicit GenericMessage(Performative perf = Performative::INFORM);
GenericMessage(const AgentID &recipient, Performative perf);
GenericMessage(const std::string &className, Performative perf);

template <class T> std::optional<T> get(const std::string &field) const;
template <class T> GenericMessage &set(const std::string &field, const T &value);
template <class T> std::optional<T> as() const;
Map fields() const;
```

- The first two constructors make a message of the fjåge class `org.arl.fjage.GenericMessage`. The third makes a message of any class that has no C++ class.
- `get<T>()` gives a field as a `T`, or an empty optional if the field is absent or of another type. `T` is any type that a message field can have, or a `Map`.
- `fields()` gives a copy of all the fields, other than the six common ones, as a `Map`.
- `set()` sets a field, and returns the message so that calls can be chained.
- `as<T>()` gives the same message as a `T`, or an empty optional if its class is neither `T` nor a child of `T`.

```cpp
GenericMessage req(station, Performative::REQUEST);
req.set("city", "London");
req.set("days", std::vector<int32_t>{1, 2, 3});

auto city = req.get<std::string>("city");
```

## Maps

A `Map` holds values by name: all the parameters of an agent, the fields of a generic message, or a map that either of them holds.

```cpp
Map();
size_t map.size() const;
std::vector<std::string> map.keys() const;
bool map.contains(const std::string &key) const;
template <class T> std::optional<T> map.get(const std::string &key) const;
template <class T> Map &map.set(const std::string &key, const T &value);
```

`get<T>()` and `set()` work as they do on a generic message. `T` is any type that a message field can have, or a `Map` for a map held inside another. A `Map` is copied like any value, and a map got from another map is a copy of its own.

Java sends some values, such as an enum or an agent ID held in a map or as a parameter value, as a map with the two keys `clazz` and `data`. `get<Map>()` gives that map. `get<T>()` for a `bool`, a number, a `std::string`, an `AgentID` or an enum gives its `data`. Put back unchanged with `set()`, it reaches Java as the type it came from.

```cpp
Map where;
where.set("site", "reef").set("depth", 30);

GenericMessage msg;
msg.set("where", where);

auto depth = msg.get<Map>("where")->get<int32_t>("depth");
```

## Sending

```cpp
bool gw.send(const Message &msg);
bool aid.send(const Message &msg) const;
```

`gw.send()` sends the message to the recipient named in it. `aid.send()` sends it to that agent or topic, whatever the message names.

Both return at once, and the library sends the message in the background. They return `false` if the message cannot be delivered for certain: the gateway is closed, the message has no recipient, the message holds text that is not UTF-8, the agent ID has no gateway, or the connection is down and the send queue is full. `true` means the message was accepted, not that the agent received it. While the gateway is reconnecting, accepted messages are kept and sent once the connection is back.

## Requests

```cpp
template <class T = GenericMessage>
std::optional<T> gw.request(const Message &msg, int32_t timeout = DEFAULT_TIMEOUT);

template <class T = GenericMessage>
std::optional<T> aid.request(const Message &msg, int32_t timeout = DEFAULT_TIMEOUT) const;

std::optional<GenericMessage> aid.operator<<(const Message &msg) const;
```

A request sends the message and waits for the reply to it. `T` is the class of reply the caller expects. Left out, it is `GenericMessage`, which accepts any class.

- A filled optional is the reply.
- An empty optional means no reply came in time. It is also the result, at once, if the connection is down and the send queue is full.
- `ProtocolError` means a reply came, but of another class than `T`.
- `std::invalid_argument` means the message has no recipient or holds text that is not UTF-8, or the agent ID has no gateway. Nothing is sent.
- `AuthFailureError` means the master container refused the request for lack of authentication.

The reply goes to the request that is waiting for it, even if another thread is waiting in a receive call that would accept it.

`aid << msg` is the same as `aid.request(msg)`, as in Groovy:

```cpp
auto rsp = *shell << req;
auto file = shell->request<GetFileRsp>(get);
```

## Receiving

```cpp
template <class T = GenericMessage>
std::optional<T> gw.receive(int32_t timeout = NON_BLOCKING);

template <class T = GenericMessage>
std::optional<T> gw.receiveReply(const std::string &messageID, int32_t timeout = NON_BLOCKING);

template <class T = GenericMessage>
std::optional<T> gw.receiveReply(const Message &msg, int32_t timeout = NON_BLOCKING);

template <class T = GenericMessage>
std::optional<T> gw.receiveIf(const std::function<bool(const T &)> &filter, int32_t timeout = NON_BLOCKING);
```

- `receive()` takes the next message of any class. `receive<T>()` takes the next message of class `T`, or of a child class of `T`.
- `receiveReply()` takes the reply to the given message, or to the message with the given ID.
- `receiveIf()` takes the next message of class `T` that the filter accepts. The filter runs while the gateway is locked, so it must be quick, must not use the gateway, and must not wait for another thread that uses the gateway. It sees each message once per call. An exception thrown by the filter is thrown from `receiveIf()`, and the message that the filter was given is discarded.

Each returns an empty optional if no such message arrives in time. Messages that a call does not take stay in the queue for other calls.

```cpp
auto urgent = gw.receiveIf<StatusNtf>([](const StatusNtf &ntf) { return ntf.level > 2; }, 5000);
```

A gateway receives messages addressed to its own agent ID, and messages published on the topics it has subscribed to.

## Topics

```cpp
bool gw.subscribe(const AgentID &topic);
bool gw.unsubscribe(const AgentID &topic);
```

`subscribe()` returns `false` only if the gateway is closed. `unsubscribe()` also returns `false` if the gateway was not subscribed to the topic. Given the agent ID of an agent, they act on that agent's notification topic.

```cpp
AgentID news = gw.topic("news");
gw.subscribe(news);

while (auto msg = gw.receive(1000)) {
  auto headline = msg->get<std::string>("headline");
  std::cout << headline.value_or("?") << "\n";
}
```

## Parameters

```cpp
template <class T>
std::optional<T> aid.get(const std::string &param, int32_t index = NO_INDEX) const;

template <class T>
std::optional<T> aid.set(const std::string &param, const T &value, int32_t index = NO_INDEX) const;

Map aid.getAll(int32_t index = NO_INDEX) const;
```

`T` is a `bool`, `int32_t`, `int64_t`, `float`, `double` or `std::string`, or a `std::vector` of `uint8_t`, `int32_t`, `int64_t`, `float`, `double` or `std::string`. Other whole-number types work as they do in message fields. The index is given for a parameter that has one, such as `gain` of channel 1.

`get<T>()` reads a parameter. The result is empty only if the parameter has no value.

`getAll()` reads every parameter of the agent into a `Map`, or every indexed parameter when given an index. The keys are the names that the agent reports, which are qualified, such as `org.example.AmplifierParam.gain`. `get<T>()` and `contains()` on this map also accept the short name, `gain`. The exact name is tried first, and the short name is found only if exactly one qualified name ends in it. `set()` and `keys()` always use the full name.

A parameter whose value is a Java enum is read with `get<std::string>()`, which gives the name of the value in the form that Java sends for that enum, such as `HIGH` or `org.example.Mode.ACTIVE`, or with `get<E>()` for an enum `E` that has `toString()` and `fromString()`. It is set the same way, if the agent accepts the name as text. In the map from `getAll()`, it is a map with `clazz` and `data`, as described under [Maps](#maps), and `get<std::string>()` on it gives the name.

`set()` changes a parameter and returns the value that the agent reports afterwards, which may differ from the one asked for. Text given as a string literal comes back as a `std::string`. A number that is `NaN` or infinite cannot be set, and the call throws `std::invalid_argument`.

```cpp
auto language = shell.get<std::string>("language");
auto gain = amplifier.set("gain", 2.5, 1);
```

| Exception | Meaning |
|---|---|
| `ParameterUnavailableError` | The agent's answer does not contain the parameter. |
| `FjageTimeoutError` | The agent did not answer in time, or the connection is down and the send queue is full. |
| `ProtocolError` | The value is not of the type asked for, or the answer is not a parameter response. |

## Errors

Each failure has a class of its own, derived from `fjage::FjageError`, which derives from `std::runtime_error`:

| Exception | Meaning |
|---|---|
| `FjageTimeoutError` | A parameter or lookup call got no answer in time. |
| `ParameterUnavailableError` | The agent's answer does not contain the parameter. |
| `GatewayClosedError` | The gateway is closed, or was closed while the call was waiting. |
| `ConnectionFailedError` | The first connection could not be made. |
| `ConnectionLostError` | The connection was lost for good while the call was waiting, or was lost with `failFast` on. |
| `ProtocolError` | An answer arrived, but not of the kind expected. |
| `AuthFailureError` | The master container refused a request for lack of authentication, or refused the credentials when the gateway connected again. |

An argument that cannot be used, such as a request with no recipient or a port number out of range, throws `std::invalid_argument`, which is not a `FjageError`.

## Logging

The library logs problems, such as a lost connection or a call that failed, to standard error.

```cpp
void setLogLevel(fjage_LogLevel level);
```

The levels are `FJAGE_LOG_OFF`, `FJAGE_LOG_ERROR`, `FJAGE_LOG_WARN`, `FJAGE_LOG_INFO` and `FJAGE_LOG_DEBUG`. The level applies to the whole process, and is `FJAGE_LOG_WARN` until set.

## Layered headers

A header can build on `fjage.hpp`, over C functions of its own that use the handles of `fjage.h` (see [Layered libraries](c.md#layered-libraries) in the C guide). The namespace `fjage::native` is for such a header. A program that only uses the gateway needs none of this.

```cpp
namespace fjage::native {
  Gateway borrowGateway(fjage_Gateway *handle);
  template <class T = GenericMessage> std::optional<T> takeMessage(void *msg);
  void check(int err, const std::string &what);

  class MessageStruct {
  public:
    explicit MessageStruct(const Message &msg, fjage_Gateway *gw = nullptr);
    fjage_MessageHeader *get() const;
  };
}
```

- `borrowGateway()` gives a `Gateway` for a handle that is owned elsewhere. It neither closes the connection nor releases the handle when it goes out of scope, and it must not be used once the owner has released the handle. `close()` on it does close the connection.
- `takeMessage<T>()` gives a `T` from a library message and releases that message. It is empty for a null pointer. The C function that produced the message must have been given the type of the class, `T::fjageType()`, which every message class has as a public static function.
- `MessageStruct` gives the library's struct for a message, to pass to a C function for the length of one call. The struct points into the message, so it is valid only while the `MessageStruct` and the message both live, and the message must not change in between. `get()` gives the struct, or a null pointer if it could not be made. The gateway handle is needed only when the recipient of the message is an agent ID that did not come from a gateway; without the handle, such a recipient is left out.
- `check()` does nothing for `FJAGE_OK`. For any other code it throws the exception that the gateway throws for it (see [Errors](#errors)), with `what` at the start of its text.

For an agent ID, the functions of `fjage.h` are enough. To make an `AgentID` from a `fjage_AgentID *`, read `fjage_AgentID_getName()` and `fjage_AgentID_isTopic()` and ask the gateway for that agent or topic with `agent()` or `topic()`. To get a handle for an `AgentID`, call `fjage_Gateway_agent()` or `fjage_Gateway_topic()` with its name, and release the result with `fjage_free()`.

## References

fjåge project (2026a). *fjåge Gateway API specification*. `gateways/Gateways.md` in the fjåge repository. https://github.com/org-arl/fjage/blob/master/gateways/Gateways.md

fjåge project (2026b). *fjåge developer's guide*. https://org-arl.github.io/fjage/
