# Gateway language mappings

This file is guidance for implementing [Gateways.md](Gateways.md) in each language, mainly the timeout and error handling contract. It is not part of the specification. A gateway may differ from it, for example in function names, and the gateway's own documentation is authoritative. It is a holding place: each section will move to that gateway's own documentation once the gateway implements the contract.

## Java

- Error types are unchecked subclasses of the existing `FjageException`.
- Invalid arguments throw `IllegalArgumentException`.
- Conforming requires changes to `AgentID.request()`/`get()`/`set()` and the `SlaveContainer` directory queries. Agents use these too, so the change needs a fjåge major release.

## Python

- `null` is `None`.
- `FjageTimeoutError` also subclasses the built-in `TimeoutError`. `GatewayClosedError`, `ConnectionFailedError` and `ConnectionLostError` also subclass the built-in `ConnectionError`. `ParameterUnavailableError`, `ProtocolError` and `AuthFailureError` subclass only `FjageError`.
- Invalid arguments raise `ValueError`, as the `Gateway` constructor already does.
- The `Gateway` constructor raises `ConnectionFailedError` if the first connection attempt fails.
- `send()` returns `False` when the gateway is closed, instead of raising `ConnectionError`. While connecting or reconnecting it queues messages.
- `AgentID` gains explicit `get()` and `set()` methods that implement the contract. `__getattr__` and `__setattr__` call them but keep their current behavior of returning `None` on timeout or error.
- Attribute names starting with `_` raise `AttributeError` without sending a request. This covers dunder methods and IPython/Jupyter display hooks such as `_repr_html_`, so that `hasattr()` and `getattr()` with a default keep working.

## JavaScript

- `receive()` and `request()` resolve to `null` on timeout, not `undefined`.
- Error types are subclasses of `Error` with `name` set to the error type.
- Invalid arguments throw `TypeError`.
- `Gateway` exposes a `ready` promise for the first connection.
- On the `AgentID` proxy, symbol keys and `then` read as `undefined` without sending a request, so that awaiting an AgentID resolves to the AgentID.

## Julia

- `null` is `nothing`.
- Error types are exception types with the same names.
- Invalid arguments throw `ArgumentError`.
- Function names are lowercase, without camel case: `agentforservice()`, `canlocateagent()`.
- `set()` is `set!()`, following the Julia convention for functions that change their argument.
- `index` and `timeout` in `get()` and `set!()` are keyword arguments.
- Indexed property access is written `aid[index].param`.
- No property names are reserved. Only the fields of `AgentID` (`name`, `istopic`, `owner`) are read without sending a request.
- The `Gateway` constructor throws `ConnectionFailedError` if the first connection attempt fails.

## C

- Functions return their result directly and take an `int* err` as their last argument for the error. A caller that does not need the error passes `NULL`.
- The error is `FJAGE_OK` (`0`) on success, or one of the negative codes `FJAGE_ERR_TIMEOUT`, `FJAGE_ERR_CLOSED`, `FJAGE_ERR_CONNECTION_FAILED`, `FJAGE_ERR_CONNECTION_LOST`, `FJAGE_ERR_PARAM_UNAVAILABLE`, `FJAGE_ERR_PROTOCOL`, `FJAGE_ERR_AUTH_FAILURE` or `FJAGE_ERR_INVALID_ARGUMENT`.
- Where another language returns `null`, the C function returns `NULL` and sets the error to `FJAGE_OK`. For example, `fjage_msg_t fjage_request(fjage_gw_t gw, const fjage_msg_t request, long timeout, int* err)` returns `NULL` with `FJAGE_OK` on timeout.
- The typed parameter getters (`fjage_param_get_int()` and others) replace their `defval` argument with a pointer for the result, and return `true` when they write a value to it. They return `false` with `FJAGE_ERR_PARAM_UNAVAILABLE` if the parameter is unavailable, and `false` with `FJAGE_OK` if its value is `null`. The result is left unchanged whenever they return `false`.
- `fjage_param_get_string()` returns the value as a string that the library allocates and the caller frees with `free()`, in the same way as `fjage_request()` returns a message. It returns `NULL` with `FJAGE_OK` if the value is `null`, and `NULL` with the error otherwise.
- The parameter getters do not accept a `NULL` parameter name, and report `FJAGE_ERR_INVALID_ARGUMENT`. To get all parameters, send a `ParameterReq`.
- The typed parameter setters (`fjage_param_set_int()` and others) return `true` if the agent's response contains the parameter, and `false` with the error otherwise. They take a pointer, before `err`, through which they give the value the agent reports. A caller that does not need the value passes `NULL`.
- `fjage_agents_for_service()` returns an array of agents that the library allocates, and gives the number of agents through a pointer. The caller frees each agent with `fjage_aid_destroy()` and the array with `free()`. If no agent provides the service, it returns `NULL` with `FJAGE_OK` and the number is 0. On failure it returns `NULL` with the error.
- `send()`, `subscribe()` and `unsubscribe()` return a `bool` and take no error argument.
- `fjage_close()` closes the gateway and wakes pending calls with `FJAGE_ERR_CLOSED`, but does not release it. A new `fjage_free()` releases the gateway and must be called only after no other thread is using it.
- The open functions return `NULL` and set the error to `FJAGE_ERR_CONNECTION_FAILED` if the first connection attempt fails.
