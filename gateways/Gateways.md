# fjåge Gateway API specification

All fjåge Gateway implementations should provide the following classes and methods where the language permits. In languages such as C that do not support classes natively, the corresponding methods may be functions on appropriate structures.

In the signatures below, arguments in parentheses are optional.

## Errors and connection state

### Error types

Gateways report failures with the following error types. Languages with exceptions must throw these as exceptions (or reject the returned promise in asynchronous APIs), and should make them unchecked where the language distinguishes checked exceptions. All error types must share a common base type `FjageError`. A language may add its own parent types, but must keep these names.

| Error | Raised when |
|---|---|
| `FjageTimeoutError` | A parameter or directory operation gets no response within its timeout, or cannot be sent because the outgoing queue is full. |
| `ParameterUnavailableError` | The agent's `ParameterRsp` does not contain a requested parameter, because the agent does not have it, the index is not valid, or the agent could not get or set it. |
| `GatewayClosedError` | An operation that uses the connection or the incoming queue is called on a closed gateway, or is pending when `close()` is called. Some methods return `false` or do nothing instead, as described in [Connection state](#connection-state). |
| `ConnectionFailedError` | The first connection attempt to the master container fails. |
| `ConnectionLostError` | An established connection fails and the operation cannot complete, either because the gateway will not reconnect or because fail-fast on disconnect is enabled. |
| `ProtocolError` | A response arrives but is not of the expected type, for example a `ParameterReq` answered by something other than a `ParameterRsp`. |
| `AuthFailureError` | The master container denies a `request()`, parameter or directory operation, by responding with `auth: false`. |

A timeout in `receive()` or `request()` is not an error. These methods return `null`, or the language's equivalent, when no message arrives in time.

Languages without exceptions must report these errors through their native mechanism, such as status codes or result types. [LanguageMappings.md](LanguageMappings.md) gives guidance on how each language may represent the error types, `null` and the other details of this contract.

Invalid arguments, such as a `null` parameter name or value in `set()`, are not reported with these types. Gateways must reject them with the language's own invalid-argument error, without sending a request. The exception is `send()`, which returns `false` if the message has no recipient or the `AgentID` has no owner. [LanguageMappings.md](LanguageMappings.md) suggests that error for each language.

### Timeouts

- Timeouts are in milliseconds. A timeout of 0 means do not block, and -1 means block indefinitely. A timeout of 0 is only useful for `receive()` and `drain()`.
- The default timeouts of `request()`, parameter and directory operations may be configured at the gateway level. The _AgentID_ convenience methods (`request()`, `<<`, `get()`, `set()`) use the gateway's default request timeout when no timeout is given.
- A timeout does not cancel the request. A request that was already sent, or is still queued, may be carried out after the operation has timed out.

### Connection state

A gateway is always in one of four states: connecting, connected, reconnecting or closed.

```mermaid
stateDiagram-v2
    [*] --> Connecting
    Connecting --> Connected: first connection succeeds
    Connecting --> Closed: first connection fails (pending operations fail with ConnectionFailedError)
    Connected --> Reconnecting: connection lost, reconnect enabled (pending operations keep waiting, or fail with ConnectionLostError if fail-fast is enabled)
    Connected --> Closed: connection lost, reconnect disabled (pending operations fail with ConnectionLostError)
    Connected --> Closed: shutdown from master (pending operations fail with ConnectionLostError)
    Reconnecting --> Connected: reconnected
    Reconnecting --> Closed: reconnection abandoned (pending operations fail with ConnectionLostError)
    Connecting --> Closed: close()
    Connected --> Closed: close()
    Reconnecting --> Closed: close()
    Closed --> [*]
```

- The gateway makes a single attempt to connect to the master container. The attempt succeeds when the transport is open, for example when a TCP connection is established or a serial port is opened. If it fails, the gateway closes. A target that does not exist is not retried.
- Automatic reconnection, if supported, applies only after the first connection has succeeded.
- `send()` may write an outgoing message to the transport itself, or put it in a queue to be written later. While connecting or reconnecting, it must queue the message until the gateway is connected. The queue may be bounded, and each gateway chooses its size. When a bounded queue is full, `send()` returns `false` and does not queue the message. Messages already in the queue are kept. Any messages still in the queue when the gateway closes are discarded.
- `request()`, parameter and directory operations started while connecting or reconnecting queue their outgoing message in the same way, and wait for a response until their normal timeout.
- If the queue is full, `request()`, parameter and directory operations give the same result as when no response arrives: `request()` returns `null`, and the others throw `FjageTimeoutError`. They may do so immediately, without waiting for the timeout, and must do so if the timeout is -1.
- When the connection is lost and the gateway reconnects, pending operations keep waiting by default, until a response arrives or their timeout expires. A gateway may offer an option to fail pending `request()`, parameter and directory operations immediately with `ConnectionLostError`. Pending `receive()` calls are not affected, since they only read the gateway's local queue.
- Subscriptions are kept when the connection is lost. The gateway must send its current subscriptions to the master container each time it connects, before any queued messages.
- When the master sends `action: shutdown`, the gateway closes and does not reconnect. Pending operations fail with `ConnectionLostError`.
- When the gateway closes for any reason, every pending operation fails, with `ConnectionFailedError`, `ConnectionLostError` or `GatewayClosedError` depending on the cause. The exception is a pending `drain()`, which returns `true` if its messages were all written before the connection closed, and `false` otherwise. After that, `send()`, `drain()`, `subscribe()`, `unsubscribe()` and `AgentID.send()` return `false`, `close()` and `flush()` do nothing, and every other operation that uses the connection or the incoming queue throws `GatewayClosedError`.

### Conformance

This error handling contract is new. Gateways adopt it in their next major release.

| Gateway | Status |
|---|---|
| JavaScript | Conforming, from fjage.js 3.0.0. See its [README](js/README.md#timeouts-and-errors). |
| Python | Pending, next major release. |
| Java | Pending. Requires changes to `AgentID.request()`/`get()`/`set()` and the `SlaveContainer` directory queries, which agents also use, so it needs a fjåge major release. Also, while a `receive()` is waiting on one thread, a `request()` on another is not sent until it returns, so it can block for longer than its timeout. `close()` discards queued messages without trying to send them, and there is no `drain()`. |
| C | Pending. |
| Julia | Pending. |

Until a gateway conforms, it may return `null` or an empty value on timeout, or for an unavailable parameter, instead of throwing.

## Gateway class

### JSON messages

A fjåge Gateway connects to a fjåge master container and sends and receives messages to and from it. Each gateway contains a gateway agent that handles all messages sent to the gateway. A gateway agent must handle messages with the following actions:

- `action: agents`: reply with gateway agent information in the format `{agentIDs: [<>], agentTypes: [<>]}`.
- `action: agentForService`: reply with no agent, in the format `{agentID: <>}`, since gateway agents do not register services.
- `action: agentsForService`: reply with an empty list, in the format `{agentIDs: []}`.
- `action: services`: reply with an empty list, in the format `{services: []}`.
- `action: containsAgent`: reply with `true` if the gateway agent has the same `agentID` as the one in the message, in the format `{answer: <true/false>}`.
- `action: send`: parse and process the message according to the gateway logic.
- `action: shutdown`: close and stop the gateway.

Only the master container sends `action: containsAgent`. It asks a connected container or gateway whether that container itself has the agent. Gateways must not send it. To check whether an agent is visible, a gateway uses `action: agents` instead. See [`canLocateAgent()`](#canlocateagent--agentid-int-timeout---boolean).

All gateway agents must use names prefixed with `gateway-`. This prefix is reserved for gateway agents; non-gateway agents must not use it. A gateway should form its name from `gateway-` followed by a random identifier, such as a UUID, generated once when the gateway is created and kept across reconnections. Values that can repeat between processes, such as an object hash, a process ID or an unseeded random number, should not be used.

A master container may classify a connection presenting exactly one `gateway-`-prefixed agent as a lightweight gateway connection. Once classified:

- The master will not direct directory queries (`agents`, `services`, `agentForService`, `agentsForService`, `containsAgent`) at the connection.
- The gateway agent's name is included in the master's directory listings from the cached classification, so it remains visible to other agents.

Gateway agents must not register services. The master does not route service queries to gateway connections, so any services registered by a gateway agent would not be discoverable.

If a gateway's agent name collides with an existing agent known to the master, the master sends `action: shutdown` on that connection and closes it. If the name is that of another gateway connection, the master treats the new connection as the same gateway reconnecting: it sends `action: shutdown` on the older connection and closes that one instead. A compliant gateway must terminate on receiving `shutdown` and must not reconnect. The master logs a warning identifying the collision.

### `Gateway()` :: String hostname, Int port -> Gateway

- Creates a gateway connecting to the master container specified by the arguments.
- Must accept `String hostname, Int port` arguments for TCP connections.
- May support `String devname, Int baud, String settings` arguments if serial connections are supported.
- Must make a single attempt to connect to the master container. If it fails, the gateway closes and the failure is reported as `ConnectionFailedError`: thrown from the constructor in synchronous languages, or through `ready` in asynchronous languages.
- May reconnect automatically if an established connection to the master container fails. See [Connection state](#connection-state).
- Must respond to JSON message `{"alive": true}` from the master container with `{"alive": true}` as soon as possible to indicate that the gateway is alive.

### `ready` :: Promise

- Required in languages where the gateway connects asynchronously, such as JavaScript.
- Resolves once the first connection to the master container succeeds.
- Rejects with `ConnectionFailedError` if the first connection attempt fails.
- Rejects with `GatewayClosedError` if `close()` is called before the first connection succeeds.
- Messages sent before `ready` resolves are queued. If the connection fails, they are discarded.

### `getAgentID()` :: Void -> AgentID

- Returns the _AgentID_ associated with the gateway.
- May be implemented as a property `agentID` on the _Gateway_.

### `close()` :: Void -> Void

- Closes the _Gateway_.
- From the moment `close()` is called, `send()`, `drain()`, `subscribe()`, `unsubscribe()` and `AgentID.send()` must return `false`, `close()` and `flush()` must do nothing, and every other operation that uses the connection or the incoming queue must throw `GatewayClosedError`. This includes calls made while `close()` is still sending queued messages.
- Must immediately wake every pending operation, which then fails with `GatewayClosedError`. The exception is a pending `drain()`, which keeps waiting until its messages are written or discarded, or its timeout expires.
- If connected, must make a best effort to send the queued outgoing messages, and then send a `{"alive": false}` message to the master container, before closing the connection. May block while doing so.
- If not connected, must discard the queued outgoing messages without waiting for a connection. Code that needs them to be sent should call `drain()` first.

### `send()` :: Message -> Boolean

- Sends a _Message_ to the recipient indicated in the message.
- Must not **block** waiting for the message to be delivered or answered. May write the message to the transport itself, or queue it to be written later.
- If it writes to the transport itself, must give up after a limited time if the transport does not accept the message. `request()` must still return within its timeout.
- Must return `true` if the message was written to the transport or queued.
- Must return `false` if the gateway is closed, if the outgoing queue is full, or if the message has no recipient and so cannot be delivered.
- `true` does not guarantee delivery.
- Should not set the message's `sentAt` field. If it is not set, the container sets it when it receives the message.

### `receive()` :: (Object filter), (Int timeout) -> Message

- Returns a _Message_ received by the gateway agent.
- May accept optional filter and timeout arguments.
- May support a `Message` subclass, or the language-equivalent type, as a filter for messages of a specific class.
- May support a `String id` as a filter for a response to a specific message `id`.
- May support a `Callback` as a user-defined filter function.
- Must not **block** if timeout is 0.
- Must **block** indefinitely if timeout is -1.
- Must **block** for up to timeout milliseconds otherwise.
- Must default timeout to 0 milliseconds if not specified.
- Must return `null` if no message arrives within the timeout.
- Must throw `GatewayClosedError` if the gateway is closed. If the gateway closes while waiting, must throw the error for the cause of the close, as described in [Connection state](#connection-state).

### `request()` :: Message, (Int timeout) -> Message

- Sends a request and waits for a response.
- Must **block** indefinitely if timeout is -1.
- Must **block** for up to timeout milliseconds otherwise.
- Must default timeout to 1000 milliseconds if not specified.
- The default timeout may be configurable at the gateway level.
- Must return `null` if no response arrives within the timeout.
- Must return `null` if the outgoing queue is full. May return immediately, without waiting for the timeout, and must do so if the timeout is -1.
- Must get the response to its message, even if a pending `receive()` also matches it.
- Must throw `AuthFailureError` if the master container denies the request.
- Must throw the language's invalid-argument error, without sending a request, if the message has no recipient.
- Must throw `GatewayClosedError` if the gateway is closed. If the gateway closes while waiting, must throw the error for the cause of the close, as described in [Connection state](#connection-state).
- May throw `ConnectionLostError` if the connection is lost while waiting and fail-fast on disconnect is enabled.

### `agents()` :: (Int timeout) -> [AgentID]

- Finds all agents visible through the gateway.
- Must default timeout to 6000 milliseconds if not specified, unless configured at the gateway level.
- Returns an array/list.
- Must throw `FjageTimeoutError` if no response arrives within the timeout.
- Must throw `AuthFailureError` if the master container denies the query.

### `canLocateAgent()` :: AgentID, (Int timeout) -> Boolean

- Checks if an agent is visible through the gateway: in the master container, or in any container or gateway connected to it.
- Must get the list of visible agents with `action: agents` and check whether the agent is in it. Must not use `action: containsAgent`, which only checks the master container's own agents.
- Must default timeout to 6000 milliseconds if not specified, unless configured at the gateway level.
- Must return `false` if the agent is not visible.
- Must throw `FjageTimeoutError` if no response arrives within the timeout.
- Must throw `AuthFailureError` if the master container denies the query.
- May keep an existing `containsAgent()` method as a deprecated alias for `canLocateAgent()`.

### `services()` :: (Int timeout) -> [String]

- Finds all services visible through the gateway.
- Must default timeout to 6000 milliseconds if not specified, unless configured at the gateway level.
- Returns an array/list.
- Must throw `FjageTimeoutError` if no response arrives within the timeout.
- Must throw `AuthFailureError` if the master container denies the query.

### `topic()` :: AgentID/String topic, (String topic2) -> AgentID

- Returns an object representing a named notification topic for an agent.
- Convenience method that creates an _AgentID_ with a reference to this _Gateway_ object.
- Optional if the language doesn't support self-referencing.
- May ignore the second argument if the first argument is a `String`.
- Must create a topic if the first argument is a `String`.
- Must create an agent topic if the first argument is an `AgentID`.
- Must create a named topic for an agent if the first argument is an `AgentID` and the second argument is a `String`.

### `agent()` :: String -> AgentID

- Returns an object representing a named agent.
- Convenience method that creates an _AgentID_ with a reference to this _Gateway_ object from a `String`.
- Optional if the language doesn't support self-referencing.

### `subscribe()` :: AgentID -> Boolean

- Subscribes the gateway to receive all messages sent to the given topic.
- Must return `true` if the gateway is subscribed to the topic, including when it already was.
- Must return `false` if the gateway is closed.
- Must return `false`, without adding the subscription, if the outgoing queue is full.

### `unsubscribe()` :: AgentID -> Boolean

- Unsubscribes the gateway from a given topic.
- Must return `true` if a subscription was removed, and `false` if there was none or the gateway is closed.
- Must return `false`, without removing the subscription, if the outgoing queue is full.

### `agentForService()` :: String service, (Int timeout) -> AgentID

- Finds an agent that provides a named service.
- Must default timeout to 6000 milliseconds if not specified, unless configured at the gateway level.
- Must return `null` if no agent provides the service.
- Must throw `FjageTimeoutError` if no response arrives within the timeout.
- Must throw `AuthFailureError` if the master container denies the query.

### `agentsForService()` :: String service, (Int timeout) -> [AgentID]

- Finds all agents that provide a named service.
- Must default timeout to 6000 milliseconds if not specified, unless configured at the gateway level.
- Returns an array/list.
- Must return an empty array/list if no agent provides the service.
- Must throw `FjageTimeoutError` if no response arrives within the timeout.
- Must throw `AuthFailureError` if the master container denies the query.

### `drain()` :: (Int timeout) -> Boolean

- Waits for all outgoing messages queued before the call to be written to the transport, including those from `request()` and other operations.
- Must **block** until they are all written, or until the timeout expires.
- Must default timeout to 5000 milliseconds if not specified.
- While connecting or reconnecting, must wait for the connection, up to the timeout.
- Must return `true` if the messages were all written, and `false` if the timeout expires first or the gateway is closed. If `close()` is called while waiting, must return `true` if `close()` writes the messages before the timeout expires, and `false` otherwise.
- `true` does not guarantee delivery.
- Must not discard messages when the timeout expires. They stay in the queue.

### `flush()` :: Void -> Void

- Flushes the gateway's incoming queue.
- Must do nothing if the gateway is closed.

### `registerMessage()` :: String className, Class messageClass -> Class

- Registers a `Message` subclass for serialization and deserialization under a **fully qualified** class name.
- Should be a static method of `Gateway` in languages that support static methods.
- Serializing an instance of the registered class must set the JSON `clazz` field to `className`.
- Deserializing JSON whose `clazz` field matches `className` must create an instance of `messageClass`.
- Should return the registered class in languages that can return classes.
- Languages that support annotations or decorators may provide `@message` instead of, or in addition to, `registerMessage()`.
- Implementations may also support lookup by unqualified class name during deserialization.
- When deserializing a received JSON message, the gateway must first look for a registered class whose name matches the JSON `clazz` field.
- If no registered class matches, the gateway may use the language's reflection capabilities to find the class by name.
- If the class is still unknown, the gateway may use either of these language-dependent fallbacks:
    - Create a generic `Message` and add every field from the JSON message to it, in languages that support arbitrary object fields.
    - Create a `GenericMessage` with a `Map<String, Object>` field containing the fields from the JSON message.
- Whichever fallback is used, the message must retain the original `clazz` value as its class name. Re-serializing the message must emit the same `clazz` value.
- In languages that support subclassing, `registerMessage()` and equivalent annotations or decorators may accept a parent class when `messageClass` cannot represent that relationship itself.

## AgentID class

### `AgentID()` :: String name, (Boolean isTopic) -> AgentID

- Creates an AgentID for an agent or topic.
- Must set `Boolean isTopic` to `false` if unspecified.

### `getName()` :: Void -> String

- Gets the name of the agent or topic.
- May be implemented as a `name` property on the _AgentID_ object.
- For a topic, the name does not include the `#` prefix that is added when serializing. See [Notes](#notes).

### `isTopic()` :: Void -> Boolean

- Returns true if the AgentID represents a topic.
- May be implemented as an `isTopic` property on the _AgentID_ object.

### `send()` :: Message -> Boolean

- Convenience method that sends a _Message_ to the agent represented by this ID.
- Must return the result of the gateway's `send()`.
- Optional if the language doesn't support self-referencing.

### `request()` :: Message, (Int timeout) -> Message

- Convenience method that sends a _Message_ to the agent represented by this ID and waits for a response.
- May accept an optional timeout. If not specified, must use the gateway's default request timeout (1000 milliseconds unless configured).
- Optional if the language doesn't support self-referencing.

### `<<` :: Message -> Message

- Convenience method that sends a _Message_ to the agent represented by this ID and waits for a response, using the gateway's default request timeout (1000 milliseconds unless configured).
- Overloads the left shift operator.
- Optional if the language doesn't support operator overloading.
- Optional if the language doesn't support self-referencing.

### `get()` :: String name, (Int index), (Int timeout) -> Object

- Gets a parameter value from the agent that the AgentID refers to.
- Convenience method that replaces sending a ParameterReq to get a parameter from an agent.
- `index` defaults to -1, meaning the parameter is not indexed. Other values are passed to the agent unchanged. The agent defines what an index means, including whether indexing starts at 0 or 1.
- If `name` is `null`, must return all parameters reported by the agent, as `ParameterReq` does, or an empty collection if the agent reports none. If an index is given, these are the parameters at that index. A language with no convenient type for this result, such as C, may treat a `null` name as an invalid argument instead.
- Getting several named parameters in one call is not specified here; use `ParameterReq` directly. Gateways may offer it as an extension.
- Must be provided as a method. Gateways may also offer property access as a shorthand. See [Dynamic parameter access](#dynamic-parameter-access).
- May accept an optional timeout. If not specified, must use the gateway's default request timeout (1000 milliseconds unless configured).
- For a named parameter, must return `null` only if the agent's `ParameterRsp` contains the parameter with a `null` value.
- For a named parameter, must throw `ParameterUnavailableError` if the agent's `ParameterRsp` does not contain it. A response contains the parameter if its `param` field, or a key in its `values` field, names it. Names match with or without their qualifier, so `x` matches `com.example.MyParams.x`.
- Must not return `null` to report an error.
- Must throw `FjageTimeoutError` if no response arrives within the timeout. This includes agents that do not respond to `ParameterReq` at all.
- Must throw `ProtocolError` if the response is not a `ParameterRsp`.
- Must throw `AuthFailureError` if the master container denies the request.

### `set()` :: String name, Object value, (Int index), (Int timeout) -> Object

- Sets a parameter value on the agent that the AgentID refers to.
- Convenience method that replaces sending a ParameterReq to set a parameter on an agent.
- Must be provided as a method. Gateways may also offer property assignment as a shorthand. See [Dynamic parameter access](#dynamic-parameter-access).
- Must return the value reported by the agent in its response. This may differ from the requested value, for example when the agent adjusts the value. Callers that care must compare the two.
- A read-only parameter may be reported with its current value, or left out of the response, depending on how the agent defines it. In the second case `set()` throws `ParameterUnavailableError`.
- Must throw the language's invalid-argument error if `name` or `value` is `null`, without sending a request. A `ParameterReq` entry with a `null` value is a get request, so the agent would return the current value without changing it. See [#144](https://github.com/org-arl/fjage/issues/144).
- Index, timeout and error behavior, and when `null` is returned, are the same as for `get()` with a named parameter.

### Dynamic parameter access

- Gateways may offer property access as a shorthand for `get()` and `set()`, with the parameter name as the property name. Indexed parameters are accessed by indexing the AgentID, for example `agent[index].property` and `agent[index].property = value`.
- Property access is a convenience and may keep returning `null` on timeout or error instead of throwing. Some languages cannot return the agent-reported value from an assignment. Code that needs the error behavior or the reported value must call `get()` or `set()`.
- Property access must not send a request for names reserved by the language or its tooling. Those names must behave as an ordinary missing attribute in that language. [LanguageMappings.md](LanguageMappings.md) gives the reserved names for each language.

### AgentID without an owner

An AgentID created directly, rather than by a gateway, may have no gateway to use. No request is sent in this case.

- `send()` must return `false`.
- `request()`, `<<`, `get()` and `set()` must throw the language's invalid-argument error. Property access may return `null` instead.

### Notes

- When serializing an AgentID that represents a topic, its name must be prefixed with `#`.
- `request()` and `<<` follow the same timeout and error behavior as `Gateway.request()`.

## MessageClass class (deprecated)

### `MessageClass()` :: String -> Class

- Creates an unqualified message class based on a fully qualified name.
- Deprecated. Existing implementations may retain it for compatibility, but new custom message classes must use `registerMessage()` or `@message` where available.

## Message class

### `Message()` :: (Message inReplyTo), (Performative perf) -> Message

- Creates a response message.
- Custom message types should subclass _Message_ and use `registerMessage()` or `@message` where available, so the gateway can serialize and deserialize them with the correct type.

## JSON protocol

- Gateways must support encoding and decoding messages to and from the [fjåge JSON Protocol](https://org-arl.github.io/fjage/protocol.html).

### Custom JSON fields

- Must add a `boolean` field with the suffix `__isComplex` and value `true` if the message contains an array of complex numbers. For example, if `signal` is a complex array, add `signal__isComplex = true` to the JSON message. This applies only to languages that support complex numbers natively.

- fjåge containers may encode numerical arrays in a compressed [base64](https://en.wikipedia.org/wiki/Base64) format. Gateways must support decoding the [compressed base64 representation](https://org-arl.github.io/fjage/protocol.html#json-message-without-base64-encoding-to-transmit-a-signal) of numerical arrays. For example, a numerical array normally encoded in JSON as follows:

```json
"values": {
    "org.arl.unet.nodeinfo.NodeInfoParam.location": [100, 200]
}
```

It may instead use the following JSON structure:

```json
"values": {
    "org.arl.unet.nodeinfo.NodeInfoParam.location": {
        "clazz": "[D",
        "data": "AAAAAAAAWUAAAAAAAABpQA=="
    }
}
```

The `clazz` field should identify the type of the encoded base64 array.

```
"[B": byte array (Int8)
"[S": short array (Int16)
"[I": integer array (Int32)
"[J": long array (Int64)
"[F": float array (Float32)
"[D": double array (Float64)
```

- Gateways may support encoding numerical arrays in the compressed base64 format if required.

- An `AgentID` must be encoded as a string. If it refers to a topic, the string must be prefixed with `#`. When decoding, fields such as `message.sender` and `message.recipient` may be decoded into AgentID objects if the language supports them.

### Parameter responses

- An agent answering a `ParameterReq` must include every requested parameter it has, even when its value is `null`, and must leave out parameters it does not have or could not get. When it cannot set a parameter, for example because it is read-only, it may report the current value or leave the parameter out. Gateways rely on this to tell a `null` value apart from an unavailable parameter. See `AgentID.get()`.

## Predefined messages

A fjåge Gateway may export predefined message types for the messages defined by fjåge. These are:

- `org.arl.fjage.shell.ShellExecReq`
- `org.arl.fjage.shell.GetFileReq`
- `org.arl.fjage.shell.PutFileReq`
- `org.arl.fjage.shell.DeleteFileReq`
- `org.arl.fjage.param.ParameterReq`
- `org.arl.fjage.shell.GetFileRsp`
- `org.arl.fjage.param.ParameterRsp`
