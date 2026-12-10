# Gateway language mappings

This file records language-specific decisions for implementing the timeout and error handling contract in [Gateways.md](Gateways.md). It is a holding place: each section will move to that gateway's own documentation once the gateway implements the contract.

## Java

- Error types are unchecked subclasses of the existing `FjageException`.
- Invalid arguments throw `IllegalArgumentException`.
- Conforming requires changes to `AgentID.get()`/`set()` and the `SlaveContainer` directory queries. Agents use these too, so the change needs a fjåge major release.

## Python

- `null` is `None`.
- `FjageTimeoutError` also subclasses the built-in `TimeoutError`. `GatewayClosedError`, `ConnectionFailedError` and `ConnectionLostError` also subclass the built-in `ConnectionError`. `ParameterUnavailableError` and `ProtocolError` subclass only `FjageError`.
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

## C

- Functions return an `int` status and deliver results through pointer arguments.
- The status is `FJAGE_OK` (`0`) on success, or one of the negative codes `FJAGE_ERR_TIMEOUT`, `FJAGE_ERR_CLOSED`, `FJAGE_ERR_CONNECTION_FAILED`, `FJAGE_ERR_CONNECTION_LOST`, `FJAGE_ERR_PARAM_UNAVAILABLE`, `FJAGE_ERR_PROTOCOL` or `FJAGE_ERR_INVALID_ARGUMENT`.
- Where another language returns `null` on timeout, the C function returns `FJAGE_OK` and sets the result to `NULL`. For example, `int fjage_request(fjage_gw_t gw, const fjage_msg_t request, long timeout, fjage_msg_t* response)`.
- The typed parameter getters (`fjage_param_get_int()` and others) replace their `defval` argument with a pointer for the result. They return `FJAGE_ERR_PARAM_UNAVAILABLE` if the parameter is unavailable, and leave the result unchanged. A scalar result cannot be `NULL`, so how they report a parameter whose value is `null` is not yet decided.
- `fjage_close()` closes the gateway and wakes pending calls with `FJAGE_ERR_CLOSED`, but does not release it. A new `fjage_free()` releases the gateway and must be called only after no other thread is using it.
- The open functions return `NULL` if the first connection attempt fails.
