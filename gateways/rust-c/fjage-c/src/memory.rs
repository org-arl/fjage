//! Everything handed to C is recorded here with what it is, so that the one
//! function `fjage_free()` can release it the right way, and can tell a
//! pointer it does not own.

use crate::aid::CAgentID;
use crate::gateway::CGateway;
use crate::guarded;
use std::collections::BTreeMap;
use std::ffi::{c_char, c_void};
use std::sync::Mutex;

unsafe extern "C" {
    fn malloc(size: usize) -> *mut c_void;
    fn free(ptr: *mut c_void);
}

fn c_array<T: Copy>(items: &[T]) -> *mut T {
    let bytes = std::mem::size_of_val(items);
    let ptr = unsafe { malloc(bytes.max(1)) } as *mut T;
    if !ptr.is_null() {
        unsafe { std::ptr::copy_nonoverlapping(items.as_ptr(), ptr, items.len()) };
    }
    ptr
}

/// Text up to its first zero byte, since C text cannot hold one.
fn c_string(text: &str) -> *mut c_char {
    let bytes = text.as_bytes();
    let end = bytes.iter().position(|&b| b == 0).unwrap_or(bytes.len());
    let ptr = unsafe { malloc(end + 1) } as *mut u8;
    if !ptr.is_null() {
        unsafe {
            std::ptr::copy_nonoverlapping(bytes.as_ptr(), ptr, end);
            *ptr.add(end) = 0;
        }
    }
    ptr as *mut c_char
}

pub(crate) enum Handed {
    /// Text or an array of numbers.
    Block,
    Strings(usize),
    AgentID,
    AgentIDs(usize),
    Gateway,
    Message,
    Map,
    Object(unsafe fn(*mut c_void)),
}

static HANDED: Mutex<BTreeMap<usize, Handed>> = Mutex::new(BTreeMap::new());

fn handed() -> std::sync::MutexGuard<'static, BTreeMap<usize, Handed>> {
    HANDED
        .lock()
        .unwrap_or_else(|poisoned| poisoned.into_inner())
}

pub(crate) fn hand_out<T>(ptr: *mut T, kind: Handed) -> *mut T {
    if !ptr.is_null() {
        handed().insert(ptr as usize, kind);
    }
    ptr
}

unsafe fn drop_boxed<T>(ptr: *mut c_void) {
    drop(unsafe { Box::from_raw(ptr as *mut T) });
}

pub(crate) fn handed_object<T>(object: Box<T>) -> *mut T {
    hand_out(Box::into_raw(object), Handed::Object(drop_boxed::<T>))
}

pub(crate) fn handed_array<T: Copy>(items: &[T]) -> *mut T {
    hand_out(c_array(items), Handed::Block)
}

pub(crate) fn handed_string(text: &str) -> *mut c_char {
    hand_out(c_string(text), Handed::Block)
}

pub(crate) fn handed_strings(items: &[String]) -> *mut *mut c_char {
    let pointers: Vec<*mut c_char> = items.iter().map(|s| c_string(s)).collect();
    hand_out(c_array(&pointers), Handed::Strings(pointers.len()))
}

pub(crate) fn handed_agents(agents: Vec<fjage::AgentID>) -> *mut *mut CAgentID {
    let pointers: Vec<*mut CAgentID> = agents.into_iter().map(CAgentID::boxed).collect();
    hand_out(c_array(&pointers), Handed::AgentIDs(pointers.len()))
}

/// `fjage_free()` of `fjage.h`: releases anything that the library handed out.
///
/// # Safety
///
/// `ptr` must be null, or something the library handed out. Nothing else may
/// use it afterwards.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_free(ptr: *mut c_void) {
    guarded!((), {
        if ptr.is_null() {
            return;
        }
        let kind = handed().remove(&(ptr as usize));
        match kind {
            Some(Handed::Block) => unsafe { free(ptr) },
            Some(Handed::Strings(count)) => unsafe {
                let strings = ptr as *mut *mut c_char;
                for i in 0..count {
                    free(*strings.add(i) as *mut c_void);
                }
                free(ptr);
            },
            Some(Handed::AgentID) => drop(unsafe { Box::from_raw(ptr as *mut CAgentID) }),
            Some(Handed::AgentIDs(count)) => unsafe {
                let agents = ptr as *mut *mut CAgentID;
                for i in 0..count {
                    drop(Box::from_raw(*agents.add(i)));
                }
                free(ptr);
            },
            Some(Handed::Gateway) => drop(unsafe { Box::from_raw(ptr as *mut CGateway) }),
            Some(Handed::Message) => unsafe { crate::message::release(ptr) },
            Some(Handed::Map) => unsafe { crate::message::release_map(ptr) },
            Some(Handed::Object(release)) => unsafe { release(ptr) },
            None => log::warn!(
                "fjage_free() was given something that the library did not hand out or has already released"
            ),
        }
    })
}
