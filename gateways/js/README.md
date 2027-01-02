# fjåge JavaScript Gateway (fjage.js)

![npm](https://img.shields.io/npm/v/fjage)

A fjåge Gateway implementation in JavaScript supports both browser (WebSocket) and Node.js (TCP) based connections to a fjåge [Master Container](https://org-arl.github.io/fjage/remote.html#master-and-slave-containers).

## Versions

fjage.js is available separately as the [fjage npm package](https://www.npmjs.com/package/fjage).

See the [release notes](ReleaseNotes.md) for release history and unreleased changes. JavaScript gateway [release tags](https://github.com/org-arl/fjage/tags) use the `fjagejs-v<version>` prefix.

### fjage.js v2.0.0

fjage.js v2.0.0 enables automatic registration of subscriptions with the master container using `WANTS_MESSAGES_FOR` action. This is done everytime a fjage.js client subscribes to a topic. A change in fjåge to support a non-aggregating `WebSocketConnector` enable  this performance improvement in fjage.js. This is a breaking change from fjage.js v1.x.x, where all messages were sent to all fjage.js clients.

The change doesn't affect the usage of fjage.js in the browser, but it does make **fjage.js ≥2.0.0 incompatible with fjåge < 2.0.0**.

## Installation

```sh
$ npm install fjage
```

## Documentation

The API documentation of the latest version of fjage.js is published at https://org-arl.github.io/fjage/jsdoc/

## Usage

A distribution-ready bundle is available for types of module systems commonly used in the JS world. Examples of how to use it for the different module systems are available in the [examples](/examples) directory.

At runtime, fjage.js will check its context (browser or Node.js) and accordingly use the appropriate `Connector` for connecting to the master container.

### [CommonJS](dist/cjs)

```js
const { Performative, AgentID, Message, Gateway, ShellExecReq } = require('fjage');
const shell = new AgentID('shell');
const gw = new Gateway({
    hostname: 'localhost',
    port : '5081',
});
```

### [ECMAScript modules](dist/esm)

```js
import { Performative, AgentID, Message, Gateway, ShellExecReq } from 'fjage'
const shell = new AgentID('shell');
const gw = new Gateway({
    hostname: 'localhost',
    port : '5081',
});
```

### [UMD](dist)
```js
<script src="fjage.min.js"></script>
<script>
    const shell = new fjage.AgentID('shell');
    const gw = new fjage.Gateway({
        hostname: 'localhost',
        port : '8080',
        pathname: '/ws/'
    });
</script>
```

### Connecting

The gateway connects in the background and makes a single attempt. Await `ready` to find out whether it worked:

```js
const gw = new Gateway({ hostname: 'localhost', port: 1100 });
try {
    await gw.ready;
} catch (err) {
    console.log(err.name);      // ConnectionFailedError
}
```

Using `ready` is optional. Messages sent before the connection opens are queued. If the first connection fails, the gateway closes and does not retry.

After the first connection, the gateway reconnects whenever the connection is lost, unless `keepAlive` is `false`. It tries once a second. Messages sent in the meantime are queued, and pending operations keep waiting until their timeout. Set `cancelPendingOnDisconnect` to `true` to make pending `request()`, parameter and directory calls reject as soon as the connection is lost.

The gateway closes for good when you call `close()`, when the master container asks it to shut down, or when a connection that will not be re-established is lost. Everything that is pending then rejects, except `drain()`. After that, `send()`, `drain()`, `subscribe()` and `unsubscribe()` return `false`, and all other calls that need the connection or the incoming queue reject with `GatewayClosedError`.

### Sending and closing

`send()` queues the message and returns `true`, without waiting for it to be sent. The queue holds 128 messages while there is no connection, and 16 MiB while the master container is connected but not reading. Messages in the queue are kept if the connection is lost, and sent after the gateway reconnects. Only those already handed to the socket can be lost. When it is full:

- `send()`, `subscribe()` and `unsubscribe()` return `false` and change nothing. `subscribe()` still returns `true` for a topic that is already subscribed.
- `request()` resolves to `null`, and parameter and directory calls reject with `FjageTimeoutError`, as on a timeout but right away.

`close()` sends what is queued before it closes the connection, as far as possible. If there is no connection, it discards the queue. Use `drain()` first to make sure that everything is sent:

```js
gw.send(msg);
await gw.drain();       // true once all messages are written, false after 5 seconds or if they are lost
gw.close();
```

`drain()` waits only for messages that were queued before you call it. If there is no connection, it also waits until the gateway connects and has sent its subscriptions, even if no messages are queued. If `close()` is called meanwhile, it resolves to `true` if `close()` sends them in time.

`flush()` is different. It discards received messages that were not consumed yet.

### Finding agents and services

```js
await gw.agents();                          // all agents visible through the gateway
await gw.services();                        // all services visible through the gateway
await gw.canLocateAgent(gw.agent('shell')); // true if the agent is visible, in any connected container
await gw.agentForService('org.arl.fjage.shell.Services.SHELL');     // null if there is none
```

`containsAgent()` is a deprecated alias of `canLocateAgent()`.

### Timeouts and errors

`receive()` and `request()` resolve to `null` if no message arrives in time. All other failures reject with one of these errors, which extend `FjageError`:

| Error | Reason |
|---|---|
| `FjageTimeoutError` | A parameter or directory call got no response within its timeout, or could not be sent because the queue is full. |
| `ParameterUnavailableError` | The agent's response does not contain the parameter. |
| `ProtocolError` | The response is not of the expected type. |
| `AuthFailureError` | The master container denied the request, as the connection is not allowed to send it. |
| `GatewayClosedError` | The gateway is closed, or `close()` was called while the call was pending. |
| `ConnectionFailedError` | The first connection to the master container failed. |
| `ConnectionLostError` | The connection was lost while the call was pending, and the gateway will not reconnect or `cancelPendingOnDisconnect` is set. |

Invalid arguments, such as a request without a recipient or on an `AgentID` that no gateway created, `set()` without a parameter name or with a `null` value, or an index that is not an integer, reject with a `TypeError` and send nothing.

A timeout does not cancel the request. The agent may still act on it later, for example when a `set()` that was queued while disconnected is sent after the gateway reconnects.

```js
import { Gateway, ParameterUnavailableError } from 'fjage';

const phy = gw.agent('phy');
try {
    console.log(await phy.get('MTU'));
} catch (err) {
    if (err instanceof ParameterUnavailableError) console.log('phy has no MTU');
    else throw err;
}
```

`get()` and `set()` also accept an array of parameter names. Parameters that are not available are then `undefined` in the result, and the call rejects only if none of them are available.

Since pending calls reject when the gateway closes, handle the rejection even if you do not need the result of a call. In Node.js, an unhandled rejection ends the process.

### Custom message classes

Define a normal `Message` subclass, then register it under its fully qualified class name, such as `org.example.TemperatureNtf`. Registration sets the outgoing JSON `clazz`, gives the class a `REQUEST` performative by default if its name ends in `Req`, and lets the gateway create the same class when matching JSON arrives. Incoming messages are matched on the fully qualified name, falling back to the unqualified name only when the incoming `clazz` is itself unqualified. A message whose class is not registered is inflated as a `Message` that retains its original `clazz`.

```js
import { Gateway, Message } from 'fjage';

class TemperatureNtf extends Message {
    temperature = null;
}

Gateway.registerMessage('org.example.TemperatureNtf', TemperatureNtf);

const ntf = new TemperatureNtf();
ntf.temperature = 24.5;
```

An unregistered subclass goes on the wire using its JavaScript class name and all of its public fields:

```js
class TxFrameReq extends Message {}          // not registered
new TxFrameReq().toJSON().clazz              // 'TxFrameReq'
```

Register message classes used to communicate with another gateway or a fjåge agent. Registration supplies a stable, fully qualified protocol name; an unregistered class name may change when an application bundle is minified.

The `Message` constructor accepts an optional message to reply to and an optional performative. Set custom fields after construction or initialize them in the custom class constructor.

```js
import { Gateway, Message, Performative } from 'fjage';

class QueryRsp extends Message {
    response = null;
}

Gateway.registerMessage('org.example.QueryRsp', QueryRsp);

const rsp = new QueryRsp(queryReq, Performative.INFORM);
rsp.response = "42";
gw.send(rsp);
```

Once registered, a class can also be used as a filter when receiving messages:

```js
const rsp = await gw.receive(QueryRsp, 1000);
```

`MessageClass` is deprecated. Use `Gateway.registerMessage()` when adding custom message classes.
