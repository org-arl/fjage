//! The C interface to the fjåge gateway, declared in `include/fjage.h`.
//!
//! Every exported function catches panics, so that none crosses into C.

mod aid;
mod gateway;
pub mod handles;
mod logging;
mod memory;
mod message;

use std::ffi::{CStr, c_char};

/// Runs the body of an exported function, and returns `$default` if it panics.
macro_rules! guarded {
    ($default:expr, $body:block) => {{
        crate::logging::init();
        match std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| $body)) {
            Ok(value) => value,
            Err(_) => {
                log::error!("internal error in the fjage library");
                $default
            }
        }
    }};
}
pub(crate) use guarded;

/// Text from C, or `None` if the pointer is null or the text is not UTF-8.
pub(crate) unsafe fn text<'a>(ptr: *const c_char) -> Option<&'a str> {
    if ptr.is_null() {
        return None;
    }
    unsafe { CStr::from_ptr(ptr) }.to_str().ok()
}

/// Text from C: `Ok(None)` for a null pointer, and `Err` for text that is not UTF-8.
pub(crate) unsafe fn checked_text<'a>(
    ptr: *const c_char,
) -> Result<Option<&'a str>, std::str::Utf8Error> {
    if ptr.is_null() {
        return Ok(None);
    }
    unsafe { CStr::from_ptr(ptr) }.to_str().map(Some)
}
