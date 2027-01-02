/**
* Base class of all the errors reported by the gateway.
*/
export class FjageError extends Error {}

/** A parameter or directory operation got no response within its timeout. */
export class FjageTimeoutError extends FjageError {}

/** The agent's response does not contain the requested parameter. */
export class ParameterUnavailableError extends FjageError {}

/** The gateway is closed, or was closed while the operation was pending. */
export class GatewayClosedError extends FjageError {}

/** The first connection to the master container failed. */
export class ConnectionFailedError extends FjageError {}

/** An established connection was lost, and the operation cannot complete. */
export class ConnectionLostError extends FjageError {}

/** A response arrived, but it is not of the expected type. */
export class ProtocolError extends FjageError {}

/** The master container denied the request, as this connection is not allowed to make it. */
export class AuthFailureError extends FjageError {}

// Set the names explicitly, since class names change when a bundle is minified.
for (const [name, cls] of Object.entries({
  FjageError, FjageTimeoutError, ParameterUnavailableError, GatewayClosedError, ConnectionFailedError, ConnectionLostError, ProtocolError, AuthFailureError
})) Object.defineProperty(cls.prototype, 'name', { value: name, configurable: true, writable: true });
