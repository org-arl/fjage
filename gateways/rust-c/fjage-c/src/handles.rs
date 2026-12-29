//! For libraries that build on this one and export C functions of their own.
//!
//! These functions convert between the Rust values of the `fjage` crate and
//! the handles of `fjage.h`, so that such a library can hand its C callers
//! the same handles, error codes and memory rule as this one does.
//!
//! Each function starts the library's logging, as every function of `fjage.h` does.

use crate::logging;
use crate::memory;
use crate::message;
use fjage::{AgentID, FjageError, Gateway, GenericMessage, Message, Options};
use std::ffi::{c_char, c_int, c_void};

pub use crate::aid::CAgentID;
pub use crate::gateway::{CGateway, COptions};
pub use crate::memory::fjage_free;
pub use crate::message::CType;

/// A `fjage_Gateway *` for a gateway that is owned elsewhere.
///
/// The handle shares the connection of `gw`. Releasing it with `fjage_free()`
/// does not close the connection, but `fjage_Gateway_close()` on it does.
pub fn borrowed_gateway(gw: &Gateway) -> *mut CGateway {
    logging::init();
    CGateway::handed(fjage::__private::shared_gateway(gw))
}

/// A `fjage_AgentID *`, to be released with `fjage_free()`.
pub fn agent_id_to_c(aid: AgentID) -> *mut CAgentID {
    logging::init();
    CAgentID::handed(aid)
}

/// The agent ID behind a `fjage_AgentID *`, or `None` for a null pointer.
///
/// # Safety
///
/// `handle` must be null or a `fjage_AgentID *` that has not been released,
/// and must stay unreleased for as long as the result is used.
pub unsafe fn agent_id_from_c<'a>(handle: *const CAgentID) -> Option<&'a AgentID> {
    logging::init();
    unsafe { handle.as_ref() }.map(|aid| &aid.aid)
}

/// The struct of the given message type for a message, as
/// `fjage_Gateway_receiveByType()` returns it, to be released with
/// `fjage_free()`. Null if the message is not of that type's class or of a
/// child of it.
///
/// # Safety
///
/// `kind` must point to a message type defined with the macros of `fjage.h`
/// or `fjage.hpp`.
pub unsafe fn message_to_c(msg: GenericMessage, kind: *const CType) -> *mut c_void {
    logging::init();
    let Some(kind) = (unsafe { message::checked_type(kind) }) else {
        return std::ptr::null_mut();
    };
    if !unsafe { message::accepts(msg.class_name(), kind) } {
        log::warn!(
            "a message of class {} is not of the type asked for",
            msg.class_name()
        );
        return std::ptr::null_mut();
    }
    unsafe { message::handed_struct(msg, kind) }
}

/// The message in a message struct, or `None` for a null pointer or for
/// something that is not a message. The struct is read as the send functions
/// of `fjage.h` read it: if it has no message ID, it is given one.
///
/// # Safety
///
/// `msg` must be null or point to a message struct of a type defined with the
/// macros of `fjage.h` or `fjage.hpp`.
pub unsafe fn message_from_c(msg: *mut c_void) -> Option<GenericMessage> {
    logging::init();
    unsafe { message::from_struct(msg as *mut message::CHeader) }
}

/// The options in a `fjage_Options`, or the defaults for a null pointer.
///
/// # Safety
///
/// `options` must be null or point to a `fjage_Options` that was set up with
/// `fjage_Options_init()`.
pub unsafe fn options_from_c(options: *const COptions) -> fjage::Result<Options> {
    logging::init();
    unsafe { crate::gateway::read_options(options) }
}

/// The `FJAGE_ERR_...` code of an error.
pub fn error_code(e: &FjageError) -> c_int {
    crate::gateway::code(e)
}

/// Hands an object to C, to be released with `fjage_free()`, which drops it.
///
/// The object's `Drop` may itself call `fjage_free()`.
pub fn hand_out<T: Send + 'static>(object: Box<T>) -> *mut T {
    const { assert!(size_of::<T>() > 0, "an object handed to C must have a size") };
    logging::init();
    memory::handed_object(object)
}

/// A copy of the text up to its first zero byte, to be released with `fjage_free()`.
pub fn text_to_c(text: &str) -> *mut c_char {
    logging::init();
    memory::handed_string(text)
}
