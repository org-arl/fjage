//! Tests of `fjage_c::handles`, written as a library that builds on `fjage-c` would use it.

use fjage::{AgentID, FjageError, GenericMessage, Message, Options, Performative};
use fjage_c::handles::{self, CAgentID, COptions, CType, fjage_free};
use std::ffi::{CStr, c_char, c_void};
use std::mem::{MaybeUninit, offset_of};
use std::sync::Arc;
use std::sync::atomic::{AtomicUsize, Ordering};

#[allow(improper_ctypes)]
unsafe extern "C" {
    fn fjage_AgentID_getName(aid: *const CAgentID) -> *const c_char;
    fn fjage_AgentID_isTopic(aid: *const CAgentID) -> bool;
    fn fjage_Options_init_(options: *mut COptions, size: usize);
}

/// Mirrors `fjage_Field` in the header.
#[repr(C)]
struct Field {
    name: *const c_char,
    kind: u32,
    offset: usize,
    names: *const *const c_char,
    name_count: usize,
    size: usize,
}

/// Mirrors `fjage_MessageType` in the header.
#[repr(C)]
struct Type {
    version: u32,
    clazz: *const c_char,
    parent: Option<extern "C" fn() -> *const CType>,
    perf: u32,
    size: usize,
    fields: *const Field,
    field_count: usize,
    defaults: *const c_void,
}

/// Mirrors `fjage_MessageCommon` in the header.
#[repr(C)]
struct Common {
    type_: *const CType,
    owner: *mut c_void,
    id: [c_char; 40],
    message_id: *const c_char,
    perf: u32,
    recipient: *const CAgentID,
    sender: *const CAgentID,
    in_reply_to: *const c_char,
    sent_at: i64,
}

#[repr(C)]
struct CountNtf {
    common: Common,
    count: i32,
}

const FJAGE_TYPE_VERSION: u32 = 1;
const FJAGE_INT32: u32 = 0;
const FJAGE_ERR_TIMEOUT: i32 = -1;
const FJAGE_ERR_CLOSED: i32 = -2;

/// The type of `CountNtf`, as the macros of `fjage.h` would define it.
fn count_ntf_type() -> *const CType {
    let field = Box::leak(Box::new(Field {
        name: c"count".as_ptr(),
        kind: FJAGE_INT32,
        offset: offset_of!(CountNtf, count),
        names: std::ptr::null(),
        name_count: 0,
        size: 0,
    }));
    let kind = Box::leak(Box::new(Type {
        version: FJAGE_TYPE_VERSION,
        clazz: c"org.example.CountNtf".as_ptr(),
        parent: None,
        perf: 0,
        size: size_of::<CountNtf>(),
        fields: field,
        field_count: 1,
        defaults: std::ptr::null(),
    }));
    kind as *const Type as *const CType
}

#[test]
fn agent_ids_convert_both_ways() {
    let handle = handles::agent_id_to_c(AgentID::new_topic("news"));
    assert_eq!(
        unsafe { CStr::from_ptr(fjage_AgentID_getName(handle)) },
        c"news"
    );
    assert!(unsafe { fjage_AgentID_isTopic(handle) });

    let back = unsafe { handles::agent_id_from_c(handle) }.unwrap();
    assert_eq!(back, &AgentID::new_topic("news"));
    assert!(unsafe { handles::agent_id_from_c(std::ptr::null()) }.is_none());

    unsafe { fjage_free(handle as *mut c_void) };
}

#[test]
fn a_message_becomes_a_typed_struct() {
    let kind = count_ntf_type();
    let mut msg = GenericMessage::new("org.example.CountNtf", Performative::Inform);
    msg.set("count", 7);

    let ntf = unsafe { handles::message_to_c(msg, kind) } as *mut CountNtf;
    assert!(!ntf.is_null());
    assert_eq!(unsafe { (*ntf).count }, 7);
    unsafe { fjage_free(ntf as *mut c_void) };

    let other = GenericMessage::new("org.example.OtherNtf", Performative::Inform);
    assert!(unsafe { handles::message_to_c(other, kind) }.is_null());
}

#[test]
fn a_struct_becomes_a_message() {
    let mut ntf = MaybeUninit::<CountNtf>::zeroed();
    let ntf = unsafe {
        (*ntf.as_mut_ptr()).common.type_ = count_ntf_type();
        (*ntf.as_mut_ptr()).count = 9;
        ntf.assume_init_mut()
    };

    let msg = unsafe { handles::message_from_c(ntf as *mut CountNtf as *mut c_void) }.unwrap();
    assert_eq!(msg.class_name(), "org.example.CountNtf");
    assert_eq!(msg.get_as::<i32>("count"), Some(9));
    assert!(!msg.message_id.is_empty());
    assert_eq!(
        unsafe { CStr::from_ptr(ntf.common.message_id) }.to_str(),
        Ok(msg.message_id.as_str())
    );

    let again = unsafe { handles::message_from_c(ntf as *mut CountNtf as *mut c_void) }.unwrap();
    assert_eq!(again.message_id, msg.message_id);

    assert!(unsafe { handles::message_from_c(std::ptr::null_mut()) }.is_none());
}

#[test]
fn options_are_read_from_c() {
    let defaults = Options::default();
    let read = unsafe { handles::options_from_c(std::ptr::null()) }.unwrap();
    assert_eq!(read.queue_size, defaults.queue_size);

    let mut options = MaybeUninit::<COptions>::zeroed();
    unsafe { fjage_Options_init_(options.as_mut_ptr(), size_of::<COptions>()) };
    let read = unsafe { handles::options_from_c(options.as_ptr()) }.unwrap();
    assert_eq!(read.queue_size, defaults.queue_size);
    assert_eq!(read.timeout, defaults.timeout);
    assert_eq!(read.reconnect, defaults.reconnect);
    assert_eq!(read.credentials, None);
}

#[test]
fn errors_have_the_codes_of_the_header() {
    assert_eq!(handles::error_code(&FjageError::Timeout), FJAGE_ERR_TIMEOUT);
    assert_eq!(
        handles::error_code(&FjageError::GatewayClosed),
        FJAGE_ERR_CLOSED
    );
}

#[test]
fn text_is_copied_for_c() {
    let text = handles::text_to_c("hello");
    assert_eq!(unsafe { CStr::from_ptr(text) }, c"hello");
    unsafe { fjage_free(text as *mut c_void) };
}

struct Counted(Arc<AtomicUsize>);

impl Drop for Counted {
    fn drop(&mut self) {
        self.0.fetch_add(1, Ordering::SeqCst);
    }
}

struct Outer {
    inner: *mut Counted,
    _own: Counted,
}

unsafe impl Send for Outer {}

impl Drop for Outer {
    fn drop(&mut self) {
        unsafe { fjage_free(self.inner as *mut c_void) };
    }
}

#[test]
fn an_object_is_dropped_by_fjage_free() {
    let drops = Arc::new(AtomicUsize::new(0));
    let object = handles::hand_out(Box::new(Counted(drops.clone())));
    assert_eq!(drops.load(Ordering::SeqCst), 0);

    unsafe { fjage_free(object as *mut c_void) };
    assert_eq!(drops.load(Ordering::SeqCst), 1);
}

#[test]
fn a_drop_may_call_fjage_free() {
    let drops = Arc::new(AtomicUsize::new(0));
    let inner = handles::hand_out(Box::new(Counted(drops.clone())));
    let outer = handles::hand_out(Box::new(Outer {
        inner,
        _own: Counted(drops.clone()),
    }));

    unsafe { fjage_free(outer as *mut c_void) };
    assert_eq!(drops.load(Ordering::SeqCst), 2);
}
