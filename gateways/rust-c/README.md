# fjåge gateway for Rust, C and C++

A gateway lets a program that is not a fjåge agent talk to the agents in a running fjåge container. The program connects to the container over TCP, and can then send messages to agents, receive messages, look up agents by the service they provide, and read or change agent parameters.

This folder holds one gateway that is usable from three languages. The gateway itself is written in Rust. The C interface is a thin layer over it, and the C++ interface is a header over the C one.

## Folders

| Folder | Contents | Who needs it |
|---|---|---|
| `fjage/` | The Rust gateway, as the crate `fjage` | Rust programs |
| `fjage-derive/` | The macro behind `#[fjage::message]`, used through `fjage` | Nobody directly |
| `fjage-c/` | The C library `libfjage`, and the C and C++ headers | C and C++ programs |
| `examples/` | The same seven example programs in `rust/`, `c/` and `cpp/` | Everyone, to learn from |
| `doc/` | The detailed interface of each language | Everyone, for reference |

A Rust program depends on the `fjage` crate and nothing else. A C or C++ program needs two things from `fjage-c/`: the folder `fjage-c/include/` and the library built in `fjage-c/build/`.

The files a user reads are few:

- `fjage-c/include/fjage.h` is the whole C interface, with a comment on each function.
- `fjage-c/include/fjage.hpp` is the whole C++ interface. It is header-only and uses the C library underneath.
- `fjage-c/include/fjage/messages.h` and `messages.hpp` define the messages that fjåge itself provides, such as `ShellExecReq` and `GetFileReq`. In Rust these are in the module `fjage::messages`.
- `doc/rust.md`, `doc/c.md` and `doc/cpp.md` describe the interface of each language in detail.

`Cargo.toml` and `Cargo.lock` in this folder tie the Rust crates together, and `target/` is where Rust puts what it builds.

## Requirements

- Rust 1.85 or newer, which provides `cargo`. It is needed for all three languages, because the C library is built from the Rust sources.
- For C, a C99 compiler. For C++, a C++17 compiler.
- A running fjåge container to connect to.

## Container

The examples expect a fjåge container on `localhost`, port 5081. Running `./fjage.sh` at the top of the fjåge repository starts one with a shell agent, which is all that the examples need. Each example takes a different port as its first argument.

## Rust

### Build

No separate build step is needed. Add the crate to the `Cargo.toml` of the program:

```toml
[dependencies]
fjage = { path = "/path/to/fjage/gateways/rust-c/fjage" }
```

### First program

```rust
use fjage::Gateway;
use fjage::messages::ShellExecReq;

fn main() -> fjage::Result<()> {
    let gw = Gateway::new("localhost", 5081)?;

    if let Some(shell) = gw.agent_for_service(fjage::services::SHELL)? {
        let req = ShellExecReq {
            command: Some("ps".into()),
            ..Default::default()
        };

        let rsp = shell.request::<fjage::GenericMessage>(&req, 1000)?;
        println!("{:?}", rsp.and_then(|m| m.perf));
    }

    gw.close();
    Ok(())
}
```

### Examples

```sh
cd examples/rust
cargo run --bin hello
cargo run --bin hello -- 1100     # a container on another port
```

## C

### Build

```sh
cd fjage-c
make
```

This builds `fjage-c/build/libfjage.a` and the shared library next to it (`libfjage.dylib` on macOS, `libfjage.so` on Linux). Nothing is installed on the system.

A program is compiled with the include folder and linked with the library:

```sh
cc -std=c99 -Ipath/to/fjage-c/include myprog.c path/to/fjage-c/build/libfjage.a -lm -o myprog
```

Linux needs `-lpthread -ldl` as well. A program built with `-Wextra` also needs `-Wno-override-init`: GCC otherwise warns each time a message is written with fields, as in `new_ShellExecReq(.command = "ps")`, because each field is first set to its default. `examples/c/Makefile` is a small, complete Makefile that can be copied.

On Windows the library is built with `cargo build --release -p fjage-c` in this folder, and used with Microsoft's compiler. The [C guide](doc/c.md#setup) has the details.

### First program

```c
#include <fjage.h>
#include <fjage/messages.h>
#include <stdio.h>

int main(void) {
  Gateway *gw = new_Gateway("localhost", 5081, NULL, NULL);
  if (gw == NULL) return 1;

  AgentID *shell = Gateway_agentForService(gw, Services_SHELL, NULL);
  if (shell != NULL) {
    Message *rsp = AgentID_request(shell, Message, new_ShellExecReq(.command = "ps"), 1000, NULL);
    if (rsp != NULL) printf("%s\n", Performative_name(rsp->perf));
    fjage_free(rsp);
  }

  fjage_free(shell);
  fjage_free(gw);
  return 0;
}
```

### Examples

```sh
cd fjage-c && make
cd ../examples/c && make
./build/hello
./build/hello 1100
```

## C++

### Build

The C++ interface uses the same library as C, so the build is the same: `make` in `fjage-c`. A program is compiled as C++17:

```sh
c++ -std=c++17 -Ipath/to/fjage-c/include myprog.cpp path/to/fjage-c/build/libfjage.a -lm -o myprog
```

### First program

```cpp
#include <fjage.hpp>
#include <fjage/messages.hpp>
#include <iostream>

int main() {
  try {

    fjage::Gateway gw("localhost", 5081);

    auto shell = gw.agentForService(fjage::Services::SHELL);
    if (shell) {
      fjage::ShellExecReq req;
      req.command = "ps";

      auto rsp = shell->request(req, 1000);
      if (rsp) std::cout << fjage::toString(rsp->perf) << "\n";
    }

  } catch (const fjage::FjageError &ex) {
    std::cerr << ex.what() << "\n";
    return 1;
  }

  return 0;
}
```

### Examples

```sh
cd fjage-c && make
cd ../examples/cpp && make
./build/hello
```

## Examples

Each example exists in all three languages and does the same thing in each, so the three versions can be read side by side.

| Example | Subject |
|---|---|
| `hello` | Connecting, and listing the agents and services in the container |
| `shell` | Requests with the messages that fjåge defines: run a command, write, read and delete a file |
| `generic` | A message with freely named fields, sent between two gateways and answered |
| `custom` | Message classes defined by the program |
| `topics` | Publishing on a topic and subscribing to it |
| `parameters` | Reading and changing agent parameters |
| `errors` | Each kind of failure and how it is reported |

All but `custom` work against the plain container that `./fjage.sh` starts. `custom` needs a container that has the two example classes and a `weather` agent, and otherwise reports that it got no reply.

## Use

The three interfaces follow the fjåge Groovy API and offer the same calls. Names follow each language: `agent_for_service` in Rust, `Gateway_agentForService` in C and `agentForService` in C++.

### Connection

Creating a gateway connects to the container. The first connection is tried once, and creating the gateway fails if it does not succeed. If the connection is lost later, the gateway connects again by itself. Messages sent in the meantime are kept and sent once the connection is back.

`close()` sends what is still waiting to be sent, ends the connection and wakes any call that is waiting on the gateway. A gateway that has been closed cannot be opened again.

A gateway may be shared between threads. Each received message is given to exactly one caller.

### Agents

An agent is addressed by an agent ID. `gw.agent("name")` makes the ID of an agent whose name is known. `agent_for_service()` asks the container for an agent that provides a service, and `agents_for_service()` for all of them. `agents()` and `services()` list what the container has, and `can_locate_agent()` tells whether an agent exists.

An agent ID made by a gateway remembers that gateway, so messages can be sent through the ID itself: `shell.request(...)`, `shell.send(...)`.

### Messages

There are three kinds of message, and the `shell`, `custom` and `generic` examples show one each.

- The messages that fjåge defines are ready to use: `fjage::messages` in Rust, `fjage/messages.h` in C and `fjage/messages.hpp` in C++.
- A program defines a message class of its own in a few lines. The definition gives the fully qualified Java class name, the performative a new message starts with, and the fields. The container must have the Java or Groovy class of the same name.
- A generic message carries any fields by name and needs no definition.

In Rust, a field named `min_temp` is sent as `minTemp`, which is the name the Java class uses.

An array of numbers is sent in a packed form that Java reads only into an array of primitives, such as `int[]`. A field that is a `List<Integer>` or a `Double[]` in the Java class must be marked as a list, or Java drops the whole message: `#[list]` in Rust, `list(int32_t)` in C, and `FJAGE_LIST(hops)` in C++.

### Sending

`send()` hands a message to the gateway and returns at once. It returns false if the message cannot be delivered for certain: the gateway is closed, the message has no recipient, or the connection is down and the send queue is full. True means the message was accepted, not that the agent received it.

`drain()` waits until the messages handed to the gateway so far are written to the connection, and tells whether they were. A program that must know its messages went out calls it before `close()`.

`request()` sends a message and waits for the reply to it. The caller names the class of reply it expects. If no reply arrives in time, the result is empty; this is not an error.

### Receiving

There are four ways to receive, each with a timeout:

- `receive()` takes the next message of any class.
- `receive_by_type()` takes the next message of one class, or of a class derived from it.
- `receive_reply()` takes the reply to a message that was sent earlier.
- `receive_if()` takes the next message that a function supplied by the caller accepts.

A gateway receives messages addressed to its own agent ID, and messages published on the topics it has subscribed to. Anything else that the container sends it is ignored.

### Timeouts

A timeout is a number of milliseconds, or one of three named values.

| Meaning | Rust | C | C++ |
|---|---|---|---|
| Return at once | `Timeout::NonBlocking` or `0` | `Gateway_NON_BLOCKING` | `Gateway::NON_BLOCKING` |
| Wait until a message arrives | `Timeout::Blocking` | `Gateway_BLOCKING` | `Gateway::BLOCKING` |
| The gateway's request timeout | `Timeout::Default` | `DEFAULT_TIMEOUT` | `fjage::DEFAULT_TIMEOUT` |

In C++ the timeout may be left out: `request()` then uses the gateway's request timeout, and the receive calls return at once.

Only `request()` and the receive calls take a timeout. Parameter access uses the gateway's request timeout (1 s unless changed), and the lookup calls use its directory timeout (6 s unless changed). Both can be changed on the gateway.

### Topics

`gw.topic("name")` makes a topic. A message sent to a topic goes to every agent and gateway subscribed to it. `subscribe()` and `unsubscribe()` control which topics the gateway listens to. `unsubscribe()` returns false if the gateway was not subscribed to the topic. `topic_for_agent()` gives the topic on which an agent publishes its notifications.

### Parameters

`get()` reads a parameter of an agent, and `set()` changes one and gives back the value the agent reports afterwards. Parameters with an index, such as `gain` of channel 1, use forms of the same calls that also take the index.

- Rust: `let gain: f64 = agent.get("gain")?;` The type of the variable chooses the type read. `get_all()` reads every parameter.
- C: one function for each type, such as `AgentID_getDouble()` and `AgentID_setString()`. `AgentID_getAll()` reads every parameter into a `Map`.
- C++: `agent.get<double>("gain")` returns a `std::optional`, which is empty only if the parameter has no value. `agent.getAll()` reads every parameter into a `Map`.

### Failures

Running out of time in `request()` or a receive call, and a lookup that finds nothing, are normal results and not failures. The kinds of failure are the same in all three languages.

| Failure | Rust `FjageError` | C code |
|---|---|---|
| First connection did not succeed | `ConnectionFailed` | `FJAGE_ERR_CONNECTION_FAILED` |
| Connection lost and not coming back | `ConnectionLost` | `FJAGE_ERR_CONNECTION_LOST` |
| Gateway already closed | `GatewayClosed` | `FJAGE_ERR_CLOSED` |
| No answer to a parameter or lookup call | `Timeout` | `FJAGE_ERR_TIMEOUT` |
| Agent does not have the parameter | `ParameterUnavailable` | `FJAGE_ERR_PARAM_UNAVAILABLE` |
| Answer that makes no sense | `Protocol` | `FJAGE_ERR_PROTOCOL` |
| Bad argument | `InvalidArgument` | `FJAGE_ERR_INVALID_ARGUMENT` |
| Refused for lack of authentication | `AuthFailure` | `FJAGE_ERR_AUTH_FAILURE` |

In Rust, a call that can fail returns `fjage::Result`.

In C, a call that can fail takes `int *err` as its last argument and stores `FJAGE_OK` or one of the codes there. `NULL` may be passed if the reason is not wanted. The result of the call is returned as usual, so `NULL` with `FJAGE_OK` means "nothing", and `NULL` with another code means the call failed.

In C++, a failed call throws. Each failure has a class derived from `fjage::FjageError`: `ConnectionFailedError`, `ConnectionLostError`, `GatewayClosedError`, `FjageTimeoutError`, `ParameterUnavailableError`, `ProtocolError` and `AuthFailureError`. A bad argument throws `std::invalid_argument`.

### Options

A gateway takes an optional set of options when it is created: `Gateway::with_options()` in Rust, the third argument of `new_Gateway()` in C (after `fjage_Options_init()`), and the third constructor argument in C++.

| Option | Default | Meaning |
|---|---|---|
| Queue size | 256 | Received messages kept until a caller takes them |
| Send queue size | 256 | Messages kept for sending while the connection is down; when full, a new message is refused |
| Reconnect | on | Connect again when the connection is lost |
| Reconnect delay | 1 s | Wait between attempts to connect again |
| Connect timeout | 10 s | Longest wait for one connection attempt, and for the master container to take what is sent |
| Request timeout | 1 s | Default wait for `request()`, and the wait for parameter access |
| Directory timeout | 6 s | Wait for the lookup calls |
| Credentials | none | Presented to the container if it asks |
| Fail-fast | off | Fail waiting calls as soon as the connection is lost, instead of waiting out their timeout |

### Logging

The gateway logs problems, such as a lost connection or a call that failed.

The C and C++ interfaces write the log to standard error. `fjage_setLogLevel()` in C and `fjage::setLogLevel()` in C++ choose how much: `FJAGE_LOG_OFF`, `FJAGE_LOG_ERROR`, `FJAGE_LOG_WARN` (the default), `FJAGE_LOG_INFO` or `FJAGE_LOG_DEBUG`.

The Rust crate logs through the standard `log` crate, so its messages go to whatever logger the program has set up, and nowhere if it has none.

### C names

The C names are short by default: `Gateway`, `AgentID_send`, `Message_getString`. Each is also available with the prefix `fjage_`, as in `fjage_Gateway`. A program whose own names clash with the short ones defines `FJAGE_NO_SHORT_NAMES` before including the header and uses the prefixed names. Some names have no short form, such as `fjage_free`, `fjage_new` and the `FJAGE_ERR_...` codes. The [C guide](doc/c.md#names) lists them, with the reason for each.

### C memory

C++ and Rust release everything by themselves. In C, the rule is that whatever the library returns is released by the caller with `fjage_free()`. That one function releases a gateway, an agent ID, a message, text, an array, and a list of strings or agent IDs together with its items.

```c
size_t count = 0;
AgentID **agents = Gateway_agents(gw, &count, NULL);
char *language = AgentID_getString(shell, "language", NULL);

fjage_free(agents);
fjage_free(language);
fjage_free(gw);
```

Three things are not released by the caller:

- A message written in place, such as `new_ShellExecReq(.command = "ps")`, is an ordinary local value.
- Fields inside a message, such as `rsp->contents`, belong to the message and go with it.
- The gateway's own agent ID from `Gateway_getAgentID()` belongs to the gateway.

The library keeps track of what it has returned. If `fjage_free()` is given `NULL` it does nothing. If it is given anything else that the library did not return, or that was released already, it logs a warning and leaves it alone. This check is a help and not a guarantee: once the library has reused the memory of a released pointer for something new, releasing the old pointer again releases the new thing.

`Gateway_close()` closes the gateway but does not release it, so that other threads still using it get an error and not a crash. `fjage_free()` on a gateway closes and releases it, and must be called only when no thread is using the gateway.

## Tests

`cargo test` in this folder runs the Rust tests, which use a small stand-in for the container and need nothing else running.

The tests against a real container are run by Gradle from the top of the fjåge repository:

```sh
./gradlew test --tests "org.arl.fjage.test.fjagersTest"
```

This starts a container and runs the Rust, C and C++ test programs against it. The C and C++ tests are built with `make`, or with CMake on Windows, where the examples are built too and the C test also runs against the DLL.

## Status

The Rust gateway and the C and C++ interfaces are built and tested on macOS with Clang, on Linux with GCC and on Windows with Microsoft's compiler. The examples are built with their Makefiles on macOS and Linux, and with CMake on Windows. Only TCP connections are supported.
