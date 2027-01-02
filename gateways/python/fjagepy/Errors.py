"""Errors raised by the gateway, as defined by the fjåge gateway specification."""


class FjageError(Exception):
    """Base class of all errors reported by the gateway."""


class FjageTimeoutError(FjageError, TimeoutError):
    """A parameter or directory operation got no response within its timeout."""


class ParameterUnavailableError(FjageError):
    """The agent's response does not contain the requested parameter."""


class GatewayClosedError(FjageError, ConnectionError):
    """The gateway is closed, or was closed while the operation was pending."""


class ConnectionFailedError(FjageError, ConnectionError):
    """The first attempt to connect to the master container failed."""


class ConnectionLostError(FjageError, ConnectionError):
    """An established connection was lost, and the operation cannot complete."""


class ProtocolError(FjageError):
    """A response arrived, but it is not of the expected type."""


class AuthFailureError(FjageError):
    """The master container denied a request, as the connection is not authorized to make it."""
