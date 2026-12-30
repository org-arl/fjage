//! Gateway to connect to fjåge agent containers.
//!
//! A [`Gateway`] connects to a fjåge master container over TCP. Through it a
//! program finds agents, sends them messages, waits for replies, subscribes
//! to topics, and reads or changes agent parameters.
//!
//! ```no_run
//! use fjage::messages::{GetFileReq, GetFileRsp};
//! use fjage::{Gateway, Timeout};
//!
//! fn main() -> fjage::Result<()> {
//!     let gw = Gateway::new("localhost", 1100)?;
//!     let shell = gw.agent_for_service(fjage::services::SHELL)?.expect("no shell agent");
//!     let req = GetFileReq { filename: Some("log.txt".into()), ..Default::default() };
//!     if let Some(rsp) = shell.request::<GetFileRsp>(&req, Timeout::Default)? {
//!         println!("{} bytes", rsp.contents.map_or(0, |c| c.len()));
//!     }
//!     Ok(())
//! }
//! ```

// lets the code that `#[fjage::message]` generates name this crate from inside it
extern crate self as fjage;

mod aid;
mod base64;
mod error;
mod gateway;
mod message;
pub mod messages;
mod parameters;
mod util;
mod value;

pub use aid::AgentID;
pub use error::{FjageError, Result};
pub use fjage_derive::{enumeration, message};
pub use gateway::{Gateway, Options, Timeout};
pub use message::{GenericMessage, Message, Performative};
pub use parameters::Parameters;
pub use util::new_message_id;
pub use value::{Complex, DoubleArray, FloatArray, FromValue, Value};

/// Names of the services that fjåge agents provide.
pub mod services {
    pub const SHELL: &str = "org.arl.fjage.shell.Services.SHELL";
}

#[doc(hidden)]
pub mod __private {
    pub use crate::aid::agent_in;
    pub use crate::gateway::{receive_matching, shared as shared_gateway};
    pub use crate::message::{Origin, field_mismatch, is_class_or_child, register_class};
    pub use crate::value::ListField;
}
