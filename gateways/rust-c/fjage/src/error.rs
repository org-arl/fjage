use std::fmt;

/// The reason a gateway call failed.
#[derive(Debug)]
pub enum FjageError {
    /// A parameter or directory call got no answer in time.
    Timeout,
    /// The agent's answer does not contain the parameter.
    ParameterUnavailable(String),
    /// The gateway is closed, or was closed while the call was waiting.
    GatewayClosed,
    /// The first connection to the master container could not be made.
    ConnectionFailed(std::io::Error),
    /// The connection was lost while the call was waiting.
    ConnectionLost,
    /// An answer arrived, but not of the type expected.
    Protocol(String),
    /// The master container denied the call, or refused the gateway's credentials.
    AuthFailure(String),
    /// The call was given something it cannot use, such as a message with no recipient.
    InvalidArgument(String),
}

pub type Result<T> = std::result::Result<T, FjageError>;

impl fmt::Display for FjageError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            FjageError::Timeout => write!(f, "no answer in time"),
            FjageError::ParameterUnavailable(what) => write!(f, "{what} is not available"),
            FjageError::GatewayClosed => write!(f, "gateway is closed"),
            FjageError::ConnectionFailed(e) => write!(f, "could not connect: {e}"),
            FjageError::ConnectionLost => write!(f, "connection lost"),
            FjageError::Protocol(what) => write!(f, "unexpected answer: {what}"),
            FjageError::AuthFailure(what) => write!(f, "not authorized: {what}"),
            FjageError::InvalidArgument(what) => write!(f, "invalid argument: {what}"),
        }
    }
}

impl std::error::Error for FjageError {
    fn source(&self) -> Option<&(dyn std::error::Error + 'static)> {
        match self {
            FjageError::ConnectionFailed(e) => Some(e),
            _ => None,
        }
    }
}
