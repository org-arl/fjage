# fjåge gateway for C

## Overview

A gateway lets a program that is not a fjåge agent talk to the agents in a running fjåge container. The program connects to the master container over TCP. It can then send messages to agents, receive messages, look up agents by the service they provide, subscribe to topics, and read or change agent parameters.

This document describes the C interface: the header `fjage.h` and the library `libfjage`. It assumes that the reader knows how fjåge gateways work in general. The behavior that all gateways share is set out in the gateway specification (fjåge project, 2026a), and fjåge itself is described in the developer's guide (fjåge project, 2026b).

The function names follow the Groovy gateway. A method `gw.agentForService()` is the function `Gateway_agentForService(gw, ...)`.

## Setup

The library is built from Rust sources, so building it needs Rust 1.85 or newer. Using it needs only a C99 compiler.

```sh
cd fjage-c
make
```

This builds `fjage-c/build/libfjage.a` and a shared library next to it. A program is compiled with the include folder and linked with the library:

```sh
cc -std=c99 -Ipath/to/fjage-c/include myprog.c path/to/fjage-c/build/libfjage.a -lm -o myprog
```

Linux needs `-lpthread -ldl` as well. A program built with `-Wextra` also needs `-Wno-override-init`, because a message written with fields sets each given field twice. Clang needs it only where such a message is written inside the arguments of another macro.

On Windows there is no `make`. The library is built with `cargo`, in the `gateways/rust-c` folder:

```sh
cargo build --release -p fjage-c
```

This builds `target/release/fjage_c.lib`, and `fjage_c.dll` next to it. A program built with Microsoft's compiler links `fjage_c.lib` and the Windows libraries `kernel32`, `advapi32`, `ntdll`, `userenv`, `ws2_32`, `dbghelp`, `bcrypt` and `synchronization`. The compiler option `/Zc:preprocessor` is required: without it, the macros in the headers do not compile. To use the DLL instead, link `fjage_c.dll.lib` and keep `fjage_c.dll` next to the program. `fjage-c/CMakeLists.txt` is a working example: it builds the library, the tests and the examples this way.

## Example

```c
#include <fjage.h>
#include <fjage/messages.h>
#include <stdio.h>

int main(void) {
  Gateway *gw = new_Gateway("localhost", 5081, NULL, NULL);
  if (gw == NULL) return 1;

  AgentID *shell = Gateway_agentForService(gw, Services_SHELL, NULL);
  if (shell == NULL) {
    printf("no agent provides the shell service\n");
    fjage_free(gw);
    return 1;
  }

  char *language = AgentID_getString(shell, "language", NULL);
  if (language != NULL) printf("the shell speaks %s\n", language);
  fjage_free(language);

  Message *rsp = AgentID_request(shell, Message, new_ShellExecReq(.command = "ps"), 1000, NULL);

  if (rsp == NULL) printf("no reply in time\n");
  else if (rsp->perf == Performative_AGREE) printf("command accepted\n");
  else printf("command not accepted: %s\n", Performative_name(rsp->perf));

  fjage_free(rsp);
  fjage_free(shell);
  fjage_free(gw);
  return 0;
}
```

More examples are in `examples/c`.

## Names

Every name in the header starts with `fjage_` or `FJAGE_`, as in `fjage_Gateway` and `fjage_Gateway_send`. The same names are also defined without the prefix, as in `Gateway` and `Gateway_send`, and this document uses the short forms.

A program whose own names clash with the short ones defines `FJAGE_NO_SHORT_NAMES` before including the header, and uses the prefixed names.

Some names have no short form, each for a reason:

| Name | Reason |
|---|---|
| `fjage_free()` | `free` is the C library's function. |
| `fjage_new()` | `new` is too general a word, and a C++ keyword. `new_ShellExecReq()` and its like are the short forms. |
| `fjage_Options`, `fjage_Options_init()` | `Options` is a word a program is likely to use for its own settings. |
| `FJAGE_OK`, `FJAGE_ERR_...` | Short error names are likely to clash with those of other libraries. |
| `fjage_LogLevel`, `fjage_setLogLevel()`, `FJAGE_LOG_...` | Rarely needed, and `LOG_INFO` and `LOG_DEBUG` belong to `<syslog.h>`. |
| `fjage_FieldType` and its values, such as `FJAGE_INT32` | Rarely needed, and names such as `BOOL` and `FLOAT` clash with common headers. |
| `FJAGE_NO_INDEX` | Rarely needed, since the plain parameter calls take no index. |
| `fjage_String` | Many programs define a type called `String`. The word works inside a field list. |
| `fjage_MessageHeader`, `fjage_MessageFilter` | Needed only to write a filter for `Gateway_receiveIf()`. |
| `fjage_MessageType` | Needed only by a library that builds on this one. |
| `fjage_ShellExecReq_FIELDS` and its like | Needed only to define a child of one of the library's messages. |
| `FJAGE_MESSAGE`, `FJAGE_CHILD_MESSAGE` | The same macros serve C and C++, and `MESSAGE` alone is too general. |
| `FJAGE_NO_SHORT_NAMES` | It is the switch for short names. |

Names that end in an underscore, and other names in capitals that are not listed here, are for the library's own macros.

## Errors

A function that can fail takes `int *err` as its last argument, and stores one of the codes below there. `NULL` may be passed if the code is not wanted.

| Code | Meaning |
|---|---|
| `FJAGE_OK` | No error. |
| `FJAGE_ERR_TIMEOUT` | A parameter or lookup call got no answer in time. |
| `FJAGE_ERR_CLOSED` | The gateway is closed, or was closed during the call. |
| `FJAGE_ERR_CONNECTION_FAILED` | The first connection could not be made. |
| `FJAGE_ERR_CONNECTION_LOST` | The connection was lost during the call. |
| `FJAGE_ERR_PARAM_UNAVAILABLE` | The agent's answer does not contain the parameter. |
| `FJAGE_ERR_PROTOCOL` | An answer arrived, but not of the kind expected. |
| `FJAGE_ERR_INVALID_ARGUMENT` | An argument cannot be used, such as a `NULL` name. |
| `FJAGE_ERR_AUTH_FAILURE` | The master container refused a request for lack of authentication, or refused the credentials when the gateway connected again. |

`FJAGE_OK` is 0 and the error codes are negative.

Such a function returns `NULL` or `false` both when it fails and when it has nothing to return, and the code tells the two apart. For example, a request returns `NULL` with `FJAGE_OK` if no reply came in time, and `NULL` with `FJAGE_ERR_CLOSED` if the gateway was closed.

```c
int err = FJAGE_OK;
AgentID *shell = Gateway_agentForService(gw, Services_SHELL, &err);
if (shell == NULL && err != FJAGE_OK) printf("lookup failed: %d\n", err);
```

Text is UTF-8. Text that is not valid UTF-8 is refused: a call that is given it fails with `FJAGE_ERR_INVALID_ARGUMENT`, a message that holds it is not sent, and a map setter that is given it does not set the value. A received message that is not valid UTF-8 is dropped, and a warning is logged.

## Memory

Whatever the library returns as a pointer is released by the caller with one function:

```c
void fjage_free(void *ptr);
```

It releases a gateway, an agent ID, a message, a map, text, an array, and a list of strings or agent IDs together with its items.

Three things are not released by the caller:

- A message written in place, such as `new_ShellExecReq(.command = "ps")`, is an ordinary local value.
- What a message points to, such as `rsp->sender` or `rsp->contents`, belongs to the message and goes with it. So does the map from `Message_fields()`, and a map from `Map_getMap()` belongs to the map it came from.
- The gateway's own agent ID from `Gateway_getAgentID()` belongs to the gateway.

The library keeps track of what it has returned. `fjage_free(NULL)` does nothing. Given anything else that the library did not return, or that was already released, `fjage_free()` logs a warning and leaves it alone. This check is a help and not a guarantee: once the library has reused the memory of a released pointer for something new, releasing the old pointer again releases the new thing.

A pointer must not be used after it is released.

## Gateway

```c
Gateway *new_Gateway(const char *hostname, int32_t port, const fjage_Options *options, int *err);
void Gateway_close(Gateway *gw);
const AgentID *Gateway_getAgentID(const Gateway *gw);
void Gateway_setTimeout(Gateway *gw, int32_t millis);
void Gateway_setDirectoryTimeout(Gateway *gw, int32_t millis);
bool Gateway_drain(Gateway *gw, int32_t timeout);
void Gateway_flush(Gateway *gw);
```

- `new_Gateway()` connects to the master container. `options` may be `NULL` for the defaults. The first connection is tried once, and the function returns `NULL` with `FJAGE_ERR_CONNECTION_FAILED` if it does not succeed. With `credentials`, the function also waits for the master container to accept them, and fails the same way if the connection drops before it has answered. If the connection is lost later, the gateway connects again by itself, unless the `reconnect` option is off.
- `Gateway_close()` sends what is still waiting to be sent, ends the connection, and wakes every call that is waiting on the gateway. It returns once the messages already handed to a live connection are written, or after the connect timeout if the master container stops reading; messages still waiting for a lost connection are dropped. It does not release the gateway, so other threads that still use it get `FJAGE_ERR_CLOSED` and not a crash. A closed gateway cannot be opened again.
- `fjage_free(gw)` closes and releases the gateway. No thread may be using the gateway then, or use it afterwards.
- `Gateway_getAgentID()` is the agent ID of the gateway itself. It is borrowed, and valid until the gateway is released.
- `Gateway_setTimeout()` sets the default wait for a request and the wait for parameter access. `Gateway_setDirectoryTimeout()` sets the wait for the lookup calls. Both take milliseconds, or -1 for no limit; any other negative value is logged and ignored.
- If `credentials` are given and the master container refuses them, `new_Gateway()` returns `NULL` with `FJAGE_ERR_CONNECTION_FAILED`. If it refuses them when the gateway connects again after a lost connection, the gateway closes, and the calls that are waiting and every later call fail with `FJAGE_ERR_AUTH_FAILURE`.
- A lookup or request that the master container refuses for lack of authentication fails with `FJAGE_ERR_AUTH_FAILURE`.
- `Gateway_drain()` waits until the messages handed to the gateway so far are written to the connection, including those of requests and other calls. It returns `true` once they are, and `false` if the time runs out first or the gateway closes before they are written. While the gateway is reconnecting it waits for the connection. After a timeout the messages stay queued. `DEFAULT_TIMEOUT` is 5000 ms here. `true` means the messages were written, not that an agent received them.
- `Gateway_flush()` discards the messages that are waiting to be received.

A gateway may be shared between threads. Any thread may send, receive or make requests at the same time, and each received message is given to exactly one caller. An agent ID may be shared between threads too. A message or a map may be handed to another thread, but not used from two threads at once.

## Options

```c
fjage_Options options;
fjage_Options_init(&options);
options.timeout = 500;

Gateway *gw = new_Gateway("localhost", 5081, &options, NULL);
```

`fjage_Options_init()` fills in the defaults, and must be called before any field is changed. `new_Gateway()` fails with `FJAGE_ERR_INVALID_ARGUMENT` if it is given options that were not set up this way.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `queueSize` | `size_t` | 256 | Received messages kept until a caller takes them. When full, the oldest is dropped. |
| `sendQueueSize` | `size_t` | 256 | Messages kept for sending while the connection is down. When full, a new message is refused. The limit does not apply while the gateway is connected. |
| `reconnect` | `bool` | `true` | Connect again when the connection is lost. If off, a lost connection closes the gateway. |
| `reconnectDelay` | `int32_t` | 1000 | Wait between attempts to connect again, in milliseconds. |
| `connectTimeout` | `int32_t` | 10000 | Longest wait for one connection attempt, in milliseconds. Also the longest wait for the master container to take what is sent, after which the connection counts as lost. |
| `timeout` | `int32_t` | 1000 | Default wait for a request, and the wait for parameter access, in milliseconds. |
| `directoryTimeout` | `int32_t` | 6000 | Wait for the lookup calls, in milliseconds. |
| `credentials` | `const char *` | `NULL` | Presented to the master container if it asks. |
| `failFast` | `bool` | `false` | Fail waiting request, parameter and lookup calls as soon as the connection is lost, instead of letting them wait out their timeout. |

`timeout` and `directoryTimeout` may be -1 for no limit. `reconnectDelay` and `connectTimeout` must be more than 0. With any other value, `new_Gateway()` fails with `FJAGE_ERR_INVALID_ARGUMENT`.

The field `size` is set by `fjage_Options_init()` and must not be changed.

## Timeouts

Requests and the receive calls take a timeout in milliseconds, or one of three named values:

| Value | Meaning |
|---|---|
| `Gateway_NON_BLOCKING` | Return at once. |
| `Gateway_BLOCKING` | Wait until a message arrives or the gateway is closed. |
| `DEFAULT_TIMEOUT` | Wait for the gateway's request timeout. |

Parameter access and the lookup calls take no timeout argument. They use the gateway's request timeout and directory timeout.

A timeout does not cancel a request. A request that was already sent, or is still waiting to be sent, may be carried out after the call has timed out. The same holds for a parameter that is being set.

## Agent IDs

An `AgentID` names an agent or a topic.

```c
AgentID *Gateway_agent(Gateway *gw, const char *name);
AgentID *Gateway_topic(Gateway *gw, const char *name);
AgentID *Gateway_topicForAgent(Gateway *gw, const AgentID *agent, const char *name);

AgentID *AgentID_copy(const AgentID *aid);
const char *AgentID_getName(const AgentID *aid);
bool AgentID_isTopic(const AgentID *aid);
```

- `Gateway_agent()` names an agent, and `Gateway_topic()` names a topic.
- `Gateway_topicForAgent(gw, agent, NULL)` is the topic on which an agent publishes its notifications. With a name, it is the agent's topic of that name.
- `AgentID_copy()` makes a copy that the caller owns. It is the way to keep an agent ID that is borrowed, such as the `sender` of a message or one item of a list, for longer than the thing it belongs to.
- `AgentID_getName()` returns text that is borrowed, and valid while the agent ID is.

Each of the first four functions returns an agent ID to release with `fjage_free()`.

An agent ID remembers its gateway, so messages are sent and parameters are reached through the agent ID itself. An agent ID may outlive its gateway. Calls on it then fail with `FJAGE_ERR_CLOSED`.

## Lookup

```c
AgentID *Gateway_agentForService(Gateway *gw, const char *service, int *err);
AgentID **Gateway_agentsForService(Gateway *gw, const char *service, size_t *count, int *err);
AgentID **Gateway_agents(Gateway *gw, size_t *count, int *err);
char **Gateway_services(Gateway *gw, size_t *count, int *err);
bool Gateway_canLocateAgent(Gateway *gw, const AgentID *agent, int *err);
```

Each asks the master container and waits up to the directory timeout. With no answer in time, the call fails with `FJAGE_ERR_TIMEOUT`. It fails the same way, at once, if the connection is down and the send queue is full.

- `Gateway_agentForService()` returns `NULL` with `FJAGE_OK` if no agent provides the service.
- The three list functions return an array and store its length in `*count`. They return `NULL` on failure. One call to `fjage_free()` releases the array and its items.
- `Gateway_canLocateAgent()` tells whether the agent is in the master container, or in any container or gateway connected to it.

```c
size_t count = 0;
AgentID **agents = Gateway_agents(gw, &count, NULL);
for (size_t i = 0; i < count; i++)
  printf("%s\n", AgentID_getName(agents[i]));
fjage_free(agents);
```

The name of the shell service is `Services_SHELL`.

## Messages

A message is a struct. Every message struct starts with the same six common fields:

| Field | Type | Meaning |
|---|---|---|
| `messageID` | `const char *` | Unique ID. Set by the library when the message is sent, if it is `NULL`. |
| `perf` | `Performative` | The performative. |
| `recipient` | `const AgentID *` | The agent or topic the message is for. |
| `sender` | `const AgentID *` | Set by the gateway on a received message. |
| `inReplyTo` | `const char *` | The ID of the message this one answers. |
| `sentAt` | `int64_t` | Time of sending, in milliseconds, when the container provides it. |

`Performative` has the values `Performative_REQUEST`, `_AGREE`, `_REFUSE`, `_FAILURE`, `_INFORM`, `_CONFIRM`, `_DISCONFIRM`, `_QUERY_IF`, `_NOT_UNDERSTOOD`, `_CFP`, `_PROPOSE` and `_CANCEL`, and `Performative_NONE` for none. `Performative_name(perf)` gives the name as text.

There are three kinds of message.

### fjåge messages

The messages that fjåge itself defines are in `fjage/messages.h`: `ShellExecReq`, `GetFileReq`, `GetFileRsp`, `PutFileReq`, `DeleteFileReq`, `ParameterReq` and `ParameterRsp`. Each has a `new_...` form that builds a message in place:

```c
GetFileReq *req = new_GetFileReq(.filename = "log.txt", .offset = 100);
```

The fields that are not named keep their defaults. The message is an ordinary local value: it is valid until the end of the enclosing block, and it is not released. The library copies what it needs when the message is sent.

### Message definitions

A program defines a message class of its own from a list of its fields:

```c
typedef enum { Units_UNSET, Units_CELSIUS, Units_FAHRENHEIT } Units;
static const char *const Units_names[] = {NULL, "CELSIUS", "FAHRENHEIT"};

#define WeatherForecastReq_FIELDS(F) \
  F(String,      city,    NULL)      \
  F(String,      country, NULL)      \
  F(int32_t,     days,    1)         \
  F(enum(Units), units,   Units_UNSET)

FJAGE_MESSAGE(WeatherForecastReq, "org.example.WeatherForecastReq", Performative_REQUEST);

#define new_WeatherForecastReq(...) FJAGE_NEW_(WeatherForecastReq, __VA_ARGS__)
```

Each line of the list gives the type, the name and the default of one field. The list of a message `T` must be named `T_FIELDS`. `FJAGE_MESSAGE` turns the list into the struct `WeatherForecastReq`, and takes the fully qualified Java class name and the performative that a new message starts with. The master container must have the Java or Groovy class of that name.

The last line is optional. It gives the Groovy-like `new_WeatherForecastReq(...)`. Without it, the message is built with `fjage_new(WeatherForecastReq, ...)`.

- **Field names.** A field is sent under the name it has in the list, so the names are those of the Java class. A fourth item on the line gives another name to send the field under, for a name that C does not allow: `F(bool, auto_, false, "auto")`.
- **Field types.** A field is an `int32_t`, `int64_t`, `float`, `double`, `bool`, `String`, `AgentID`, `enum(E)`, `MaybeBool`, `MaybeInt` or `MaybeLong`, an `array(T)` where `T` is `uint8_t`, `int32_t`, `int64_t`, `float`, `double` or `String`, or a `list(T)` where `T` is `int32_t`, `int64_t`, `float` or `double`. `String` and `AgentID` are written only in a field list, and make fields of type `const char *` and `const AgentID *`.
- **Enums.** An enum travels as the name of its value, as fjåge sends enums. A field `enum(Priority)` needs the names in an array called `Priority_names`, in the order of the values, which count from 0:

  ```c
  typedef enum { Priority_NORMAL, Priority_HIGH } Priority;
  static const char *const Priority_names[] = {"NORMAL", "HIGH"};
  ```

  The names are those that Java sends for that enum. A plain Java enum is sent by its short name, as above. An enum that implements `Parameter`, or whose class is registered with `EnumTypeAdapter`, is sent with its class name, so its names are written in full:

  ```c
  static const char *const Mode_names[] = {"org.example.Mode.IDLE", "org.example.Mode.ACTIVE"};
  ```

  An enum field that may have no value has one more value for that, with `NULL` as its name. That value is not sent:

  ```c
  typedef enum { Priority_UNSET, Priority_NORMAL, Priority_HIGH } Priority;
  static const char *const Priority_names[] = {NULL, "NORMAL", "HIGH"};
  ```

  A received name that is not in the array is logged, and the field is unset. If the array has no `NULL` name, the field cannot be unset and has its default.
- **Optional values.** `MaybeBool`, `MaybeInt` and `MaybeLong` hold a Java `Boolean`, `Integer` or `Long`, which may have no value. Each is a small struct with two members, `isSet` and `value`. `SomeBool()`, `SomeInt()` and `SomeLong()` make one that is set, and `UnsetBool()`, `UnsetInt()` and `UnsetLong()` make one that is unset. `Some(x, fallback)` gives the value of `x`, or `fallback` if `x` is unset:

  ```c
  #define StatusNtf_FIELDS(F)       \
    F(MaybeBool, armed, UnsetBool()) \
    F(MaybeInt, retries, SomeInt(3)) \
    F(MaybeLong, timeout, UnsetLong())
  FJAGE_MESSAGE(StatusNtf, "org.example.StatusNtf", Performative_INFORM);

  StatusNtf *ntf = fjage_new(StatusNtf, .armed = SomeBool(true), .timeout = SomeLong(5000));
  ntf->retries = UnsetInt();

  if (ntf->timeout.isSet) printf("%lld\n", (long long)ntf->timeout.value);
  int32_t retries = Some(ntf->retries, 1);
  ```

  A value that is unset is not sent, and its `value` is `false` or 0. The default in the field list is written with one of the six functions and a constant. Setting `value` alone does not set the field; use the functions.
- **Agent IDs.** An `AgentID` field works as `sender` and `recipient` do. In a received message it belongs to the message, and can be used to reach that agent, for example with `AgentID_request()`. To send one, point the field at any agent ID; the library copies it.
- **Arrays.** An array field is a small struct with two members, `data` and `length`: `outlook.data[i]` is an item, and `outlook.length` is the number of items. The types are `ByteArray`, `IntArray`, `LongArray`, `FloatArray`, `DoubleArray` and `StringArray`. `Bytes()`, `Ints()`, `Longs()`, `Floats()`, `Doubles()` and `Strings()` make one from a pointer and a count:

  ```c
  StatusNtf *ntf = fjage_new(StatusNtf, .data = Bytes(buffer, 3));
  ntf->samples = Floats(signal, n);
  ```

  An array whose `data` is `NULL` is unset. The default of an array field is always an unset array, written `NULL` in the field list.
- **Lists.** A field that is a Java `List` or an array of boxed numbers, such as `List<Integer>` or `Double[]`, is written `list(T)` and not `array(T)`:

  ```c
  #define RouteNtf_FIELDS(F)   \
    F(list(int32_t), hops, NULL) \
    F(array(float), samples, NULL)
  ```

  An `array(T)` of numbers is sent in a packed form that only a Java array of primitives such as `int[]` can read, so Java drops the whole message if the field is a list. `list(T)` makes the same struct member as `array(T)`, and is used in the same way, but is always sent as a plain list. A list whose `data` is not `NULL` and whose `length` is 0 is sent as an empty list. A `NaN` in the list is sent as `null`, and a `null` in a received list of `float` or `double` is read as `NaN`. A list cannot be complex. The word changes only how the field is sent: either form is read on receipt.
- **Complex arrays.** A `FloatArray` or `DoubleArray` may hold complex numbers, and has a third member, `isComplex`, that says so. `data` then holds the real and imaginary part of each number in turn, and `length` counts the complex numbers, so `data` has twice as many entries. The pointer can be cast to a pointer to complex numbers:

  ```c
  if (ntf->samples.isComplex) {
    const float complex *z = (const float complex *)ntf->samples.data;
    for (size_t i = 0; i < ntf->samples.length; i++)
      printf("%g%+gi\n", crealf(z[i]), cimagf(z[i]));
  }
  ```

  `ComplexFloats()` and `ComplexDoubles()` make a complex array from a pointer to complex numbers, or to their parts in turn, and the count of complex numbers. A program that reads `data[i]` up to `length` without looking at `isComplex` sees only the first half of the numbers.
- **Defaults.** The default in the field list is the value a new message starts with.
- **Absent fields.** A field is unset if it is a `String`, `AgentID` or array that is `NULL`, a `float` or `double` that is `NaN`, an enum value whose name is `NULL`, or a `MaybeBool`, `MaybeInt` or `MaybeLong` that is not set. An unset field is not sent. An infinite `float` or `double` is sent as Java sends it. A field that is missing from a received message is unset, whatever its default, as a Java field that is `null`. A field of a type that cannot be unset, such as an `int32_t`, has its default.

A child class is defined with `FJAGE_CHILD_MESSAGE`, which also takes the parent. Its field list starts with the parent's list:

```c
#define DetailedForecastReq_FIELDS(F) \
  WeatherForecastReq_FIELDS(F)        \
  F(bool, hourly, false)

FJAGE_CHILD_MESSAGE(
    DetailedForecastReq,
    WeatherForecastReq,
    "org.example.DetailedForecastReq",
    Performative_REQUEST);

Gateway_registerMessage(DetailedForecastReq_type());
```

After `Gateway_registerMessage()`, a caller who asks to receive the parent class also receives the child class. A class with no parent does not need to be registered.

### Generic messages

`Message` is a message of any class. It has the six common fields, and its other fields are held in a map and reached by name. It needs no definition.

```c
Message *new_Message(const char *clazz, Performative perf);
const char *Message_getClassName(msg);
T *Message_as(T, msg);
```

- `new_Message()` makes a message of the given class, such as `"org.arl.fjage.GenericMessage"`. Unlike the `new_...` forms above, it is made by the library and is released with `fjage_free()`.
- `Message_getClassName()` gives the fully qualified class name of any message. The text is borrowed.
- `Message_as(T, msg)` gives the same message as a `T *`, or `NULL` if its class is neither `T` nor a child of `T`. The result is a copy of the message as it is at the call: a later change to either is not seen in the other. It belongs to `msg` and goes with it.

The other fields of a message are a map, described in the next section. `Message_fields(msg)` gives that map. It belongs to the message, and is valid until the message is released. Only a message that came from the library has one; for a message written in place the result is `NULL`. Change a message either through its struct or through its map, not both: text and arrays that the map has already returned are not read again from the struct.

Each map getter and setter also has a short form that takes the message, for reading or setting one field:

```c
int32_t count = 0;
if (Message_getInt(msg, "count", &count)) printf("%d\n", count);
Message_setString(msg, "label", "north");
```

`Message_getInt(msg, ...)` is the same as `Map_getInt(Message_fields(msg), ...)`, and so on for every getter and setter.

## Maps

A `Map` holds values by name. The fields of a message are a map, and so are all the parameters of an agent.

```c
Map *new_Map(void);
Map *Map_copy(const Map *map);
size_t Map_size(const Map *map);
const char *Map_key(const Map *map, size_t index);
bool Map_getType(const Map *map, const char *key, fjage_FieldType *type);
```

- `new_Map()` makes an empty map, and `Map_copy()` makes a copy of a map. Both are released with `fjage_free()`.
- `Map_size()` and `Map_key()` list the names in the map. `Map_key()` returns `NULL` past the end.
- `Map_getType()` stores the type of a value, and returns `false` if the map has no value of that name. The types are `FJAGE_BOOL`, `FJAGE_INT32`, `FJAGE_INT64`, `FJAGE_DOUBLE`, `FJAGE_STRING`, `FJAGE_BYTE_ARRAY`, `FJAGE_INT_ARRAY`, `FJAGE_LONG_ARRAY`, `FJAGE_FLOAT_ARRAY`, `FJAGE_DOUBLE_ARRAY`, `FJAGE_STRING_LIST`, `FJAGE_MAP`, and `FJAGE_LIST` for a list of mixed values, which has no getter.

```c
bool Map_getBool(const Map *map, const char *key, bool *value);
bool Map_getInt(const Map *map, const char *key, int32_t *value);
bool Map_getLong(const Map *map, const char *key, int64_t *value);
bool Map_getDouble(const Map *map, const char *key, double *value);
const char *Map_getString(const Map *map, const char *key);
const int32_t *Map_getInts(const Map *map, const char *key, size_t *count);
const Map *Map_getMap(const Map *map, const char *key);
AgentID *Map_getAgentID(const Map *map, const char *key);
bool Map_isComplex(const Map *map, const char *key);

void Map_setInt(Map *map, const char *key, int32_t value);
void Map_setString(Map *map, const char *key, const char *value);
void Map_setInts(Map *map, const char *key, const int32_t *values, size_t count);
void Map_setMap(Map *map, const char *key, const Map *value);
void Map_setAgentID(Map *map, const char *key, const AgentID *value);
void Map_setComplex(Map *map, const char *key, bool complex);
```

The array getters are `Map_getBytes`, `_getInts`, `_getLongs`, `_getFloats`, `_getDoubles` and `_getStrings`. There is a setter for each getter, with `set` in place of `get`.

- `Map_isComplex()` tells whether an array of float or double holds complex numbers. `Map_getFloats()` and `Map_getDoubles()` then give the real and imaginary part of each number in turn, and count those parts. To set a complex array, set the parts with `Map_setFloats()` or `Map_setDoubles()` and then call `Map_setComplex()` with `true`. The array must be of float or double and have an even number of parts. Only an array that is a field of a message is sent as complex: one inside a map is sent as its parts in turn, and a warning is logged.
- A getter returns `false`, or `NULL`, if the value is absent or of another type. A number is read as any number type that can hold it.
- Java sends some values, such as an enum or an agent ID held in a map or as a parameter value, as a map with the two keys `clazz` and `data`. `Map_getType()` gives `FJAGE_MAP` for such a value, and `Map_getMap()` gives that map. The getters for a `bool`, a number, text and an agent ID read its `data`. Put back unchanged with `Map_setMap()`, it reaches Java as the type it came from.
- Text, arrays, maps and keys that a map returns are borrowed, and valid until the map is changed or released.
- A setter copies what it is given. Setting text, an array or a map to `NULL` removes the value.
- `Map_getAgentID()` returns a new agent ID, to release with `fjage_free()`. One from the fields of a received message can be used to reach that agent.
- A map from `Map_getMap()` is a copy. Changing it does not change the map it came from, until it is put back with `Map_setMap()`.

This prints every value of a map that is text or a number:

```c
for (size_t i = 0; i < Map_size(map); i++) {
  const char *key = Map_key(map, i);
  double number = 0;

  if (Map_getString(map, key) != NULL) printf("%s = %s\n", key, Map_getString(map, key));
  else if (Map_getDouble(map, key, &number)) printf("%s = %g\n", key, number);
}
```

## Sending

```c
bool Gateway_send(gw, msg);
bool AgentID_send(aid, msg);
```

`Gateway_send()` sends the message to the recipient named in it. `AgentID_send()` sends it to that agent or topic, whatever the message names. `msg` is a pointer to a message of any type.

Both return at once, and the library sends the message in the background. They return `false` if the message cannot be delivered for certain: the gateway is closed, the message has no recipient, the message holds text that is not UTF-8, or the connection is down and the send queue is full. `true` means the message was accepted, not that the agent received it. While the gateway is reconnecting, accepted messages are kept and sent once the connection is back.

A message with a `NULL` `messageID` is given an ID when it is sent.

## Requests

```c
T *Gateway_request(gw, T, msg, int32_t timeout, int *err);
T *AgentID_request(aid, T, msg, int32_t timeout, int *err);
```

A request sends the message and waits for the reply to it. `T` is the type of reply the caller expects, and `Message` accepts any class. The result is a `T *` to release with `fjage_free()`.

| Result | Code | Meaning |
|---|---|---|
| A reply | `FJAGE_OK` | The reply. |
| `NULL` | `FJAGE_OK` | No reply came in time. Also the result, at once, if the connection is down and the send queue is full. |
| `NULL` | `FJAGE_ERR_PROTOCOL` | A reply came, but of another class than `T`. |
| `NULL` | `FJAGE_ERR_INVALID_ARGUMENT` | The message has no recipient, or holds text that is not UTF-8. Nothing is sent. |
| `NULL` | `FJAGE_ERR_AUTH_FAILURE` | The master container refused the request for lack of authentication. |

The reply goes to the request that is waiting for it, even if another thread is waiting in a receive call that would accept it.

## Receiving

```c
Message *Gateway_receive(gw, int32_t timeout, int *err);
T *Gateway_receiveByType(gw, T, int32_t timeout, int *err);
T *Gateway_receiveReply(gw, T, const char *messageID, int32_t timeout, int *err);
T *Gateway_receiveIf(gw, T, fjage_MessageFilter filter, void *context, int32_t timeout, int *err);
```

- `Gateway_receive()` takes the next message of any class.
- `Gateway_receiveByType()` takes the next message of class `T`, or of a registered child class of `T`.
- `Gateway_receiveReply()` takes the reply to the message with the given ID.
- `Gateway_receiveIf()` takes the next message of class `T` that the filter accepts.

Each returns `NULL` with `FJAGE_OK` if no such message arrives in time. The message returned is released with `fjage_free()`. Messages that a call does not take stay in the queue for other calls.

A filter is a function of this form, written with the prefixed type names:

```c
static bool is_urgent(const fjage_MessageHeader *msg, void *context) {
  const StatusNtf *ntf = (const StatusNtf *)msg;
  return ntf->level > *(double *)context;
}
```

It is given each candidate as a struct of type `T`, and the `context` pointer that was passed to `Gateway_receiveIf()`. It runs on the calling thread while the gateway is locked, so it must be quick, must not call the gateway, and must not wait for another thread that uses the gateway. It sees each message once per call.

A gateway receives messages addressed to its own agent ID, and messages published on the topics it has subscribed to.

## Topics

```c
bool Gateway_subscribe(Gateway *gw, const AgentID *topic);
bool Gateway_unsubscribe(Gateway *gw, const AgentID *topic);
```

`Gateway_subscribe()` returns `false` only if the gateway is closed. `Gateway_unsubscribe()` also returns `false` if the gateway was not subscribed to the topic. Given the agent ID of an agent, they act on that agent's notification topic.

```c
AgentID *news = Gateway_topic(gw, "news");
Gateway_subscribe(gw, news);

Message *msg;
while ((msg = Gateway_receive(gw, 1000, NULL)) != NULL) {
  printf("%s\n", Message_getString(msg, "headline"));
  fjage_free(msg);
}

fjage_free(news);
```

## Parameters

There is one getter and one setter for each type, and each has two forms. The plain form, such as `AgentID_getInt()`, is for a parameter without an index. The indexed form has `Indexed` in its name, such as `AgentID_getIndexedInt()`, and takes the index after the parameter name, for a parameter that has one, such as `gain` of channel 1. The two forms are otherwise the same, and the lists below show the plain ones.

### Getters

```c
bool AgentID_getBool(const AgentID *aid, const char *param, bool *value, int *err);
bool AgentID_getInt(const AgentID *aid, const char *param, int32_t *value, int *err);
bool AgentID_getLong(const AgentID *aid, const char *param, int64_t *value, int *err);
bool AgentID_getDouble(const AgentID *aid, const char *param, double *value, int *err);

char *AgentID_getString(const AgentID *aid, const char *param, int *err);

int32_t *AgentID_getInts(const AgentID *aid, const char *param, size_t *count, int *err);
char **AgentID_getStrings(const AgentID *aid, const char *param, size_t *count, int *err);

bool AgentID_getIndexedInt(const AgentID *aid, const char *param, int32_t index, int32_t *value, int *err);
```

The array getters are `AgentID_getBytes`, `_getInts`, `_getLongs`, `_getFloats`, `_getDoubles` and `_getStrings`, each returning an array of its item type and storing the length in `*count`.

A scalar getter returns `true` and stores the value in `*value`. When it returns `false`, `*value` is left unchanged. The text and array getters return the value itself, to release with `fjage_free()`.

| Result | Code | Meaning |
|---|---|---|
| `true`, or a value | `FJAGE_OK` | The value of the parameter. |
| `false`, or `NULL` | `FJAGE_OK` | The parameter has no value. |
| `false`, or `NULL` | `FJAGE_ERR_PARAM_UNAVAILABLE` | The agent does not have the parameter. |
| `false`, or `NULL` | `FJAGE_ERR_TIMEOUT` | The agent did not answer in time, or the connection is down and the send queue is full. |

A value of another type than the one asked for gives `FJAGE_ERR_PROTOCOL`.

### All parameters

```c
Map *AgentID_getAll(const AgentID *aid, int *err);
Map *AgentID_getAllIndexed(const AgentID *aid, int32_t index, int *err);
```

`AgentID_getAll()` reads every parameter of the agent into a map, and `AgentID_getAllIndexed()` every indexed parameter at `index`. The keys are the names that the agent reports, which are qualified, such as `org.example.AmplifierParam.gain`. A getter on this map also accepts the short name, `gain`. The exact name is tried first, and the short name is found only if exactly one qualified name ends in it. Setters and `Map_key()` always use the full name. The map is released with `fjage_free()`. On failure the result is `NULL`, with the codes that the getters use.

A parameter whose value is a Java enum is read as text with `AgentID_getString()`, and gives the name of the value in the form that Java sends for that enum, such as `HIGH` or `org.example.Mode.ACTIVE`. It is set with `AgentID_setString()`, if the agent accepts the name as text. In the map from `AgentID_getAll()`, it is a map with `clazz` and `data`, as described under [Maps](#maps), and `Map_getString()` on it gives the name.

### Setters

```c
bool AgentID_setBool(const AgentID *aid, const char *param, bool value, bool *actual, int *err);
bool AgentID_setInt(const AgentID *aid, const char *param, int32_t value, int32_t *actual, int *err);
bool AgentID_setLong(const AgentID *aid, const char *param, int64_t value, int64_t *actual, int *err);
bool AgentID_setDouble(const AgentID *aid, const char *param, double value, double *actual, int *err);

bool AgentID_setString(const AgentID *aid, const char *param, const char *value, int *err);

bool AgentID_setInts(const AgentID *aid, const char *param, const int32_t *values, size_t count, int *err);

bool AgentID_setIndexedDouble(const AgentID *aid, const char *param, int32_t index, double value, double *actual, int *err);
```

The array setters are `AgentID_setBytes`, `_setInts`, `_setLongs`, `_setFloats`, `_setDoubles` and `_setStrings`, each taking an array and its length.

A setter returns `true` if the agent's answer contains the parameter. The value that the agent reports afterwards may differ from the one asked for. A scalar setter stores the reported value in `*actual`, if `actual` is not `NULL`. A number that is `NaN` or infinite, or text or an array that is `NULL`, cannot be set, and the call fails with `FJAGE_ERR_INVALID_ARGUMENT`.

```c
double actual = 0;
int err = FJAGE_OK;
if (AgentID_setIndexedDouble(amplifier, "gain", 1, 2.5, &actual, &err)) printf("gain is now %g\n", actual);
else if (err == FJAGE_ERR_PARAM_UNAVAILABLE) printf("the agent has no gain\n");
```

## Logging

The library logs problems, such as a lost connection or a call that failed, to standard error.

```c
void fjage_setLogLevel(fjage_LogLevel level);
```

The levels are `FJAGE_LOG_OFF`, `FJAGE_LOG_ERROR`, `FJAGE_LOG_WARN`, `FJAGE_LOG_INFO` and `FJAGE_LOG_DEBUG`. The level applies to the whole process, and is `FJAGE_LOG_WARN` until set.

## Layered libraries

A library can build on this one and export C functions of its own, which return and accept the handles of `fjage.h`. Such a library is written in Rust, depends on the `fjage` and `fjage-c` crates, and has the line `use fjage_c as _;` so that its own static or shared library also exports every function of `fjage.h`. A program that only uses the gateway needs none of this.

The module `fjage_c::handles` converts between the Rust values of the `fjage` crate and the handles of `fjage.h`:

```rust
pub fn borrowed_gateway(gw: &Gateway) -> *mut CGateway;
pub fn agent_id_to_c(aid: AgentID) -> *mut CAgentID;
pub unsafe fn agent_id_from_c<'a>(handle: *const CAgentID) -> Option<&'a AgentID>;
pub unsafe fn message_to_c(msg: GenericMessage, kind: *const CType) -> *mut c_void;
pub unsafe fn message_from_c(msg: *mut c_void) -> Option<GenericMessage>;
pub unsafe fn options_from_c(options: *const COptions) -> fjage::Result<Options>;
pub fn error_code(e: &FjageError) -> c_int;
pub fn hand_out<T: Send + 'static>(object: Box<T>) -> *mut T;
pub fn text_to_c(text: &str) -> *mut c_char;
pub unsafe extern "C" fn fjage_free(ptr: *mut c_void);
```

`CGateway`, `CAgentID`, `COptions` and `CType` are the Rust names of `fjage_Gateway`, `fjage_AgentID`, `fjage_Options` and `fjage_MessageType`.

- `borrowed_gateway()` gives a `Gateway *` for a gateway that the library owns in Rust. The handle shares the connection, so every gateway function of `fjage.h` works on it. Releasing it with `fjage_free()` does not close the connection, but `Gateway_close()` on it does. Once the owner has closed the gateway, calls on the handle fail with `FJAGE_ERR_CLOSED`.
- `agent_id_to_c()` gives an `AgentID *` that the program releases with `fjage_free()`. `agent_id_from_c()` gives the Rust agent ID behind a handle, or `None` for `NULL`.
- `message_to_c()` gives the struct of the given message type, as `Gateway_receiveByType()` does, for the program to release with `fjage_free()`. It gives `NULL` if the message is not of that type's class or of a child of it. A typed Rust message becomes a `GenericMessage` with `encode()`.
- `message_from_c()` gives the message in a struct that the program built or received, read as `Gateway_send()` reads it: a struct without a message ID is given one. The struct stays the program's, and the result is a copy. It gives `None` for `NULL` or for something that is not a message.
- `options_from_c()` reads an `Options` struct, and gives the defaults for `NULL`.
- `error_code()` gives the `FJAGE_ERR_...` code of an error.
- `hand_out()` hands an object of the library's own to the program, which releases it with `fjage_free()`. That drops the object. Its `Drop` may itself call `fjage_free()`, for example to release a borrowed gateway handle that it holds.
- `text_to_c()` gives a copy of the text that the program releases with `fjage_free()`.
- `fjage_free()` is the function of `fjage.h`, callable from Rust.

Each of these starts the library's logging, as every function of `fjage.h` does. A function of the layered library should catch panics with `std::panic::catch_unwind`, since a panic must not cross into C.

## References

fjåge project (2026a). *fjåge Gateway API specification*. `gateways/Gateways.md` in the fjåge repository. https://github.com/org-arl/fjage/blob/master/gateways/Gateways.md

fjåge project (2026b). *fjåge developer's guide*. https://org-arl.github.io/fjage/
