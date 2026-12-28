//! Messages as C structs.
//!
//! A message type is described by a table that the user's own compiler
//! builds: the class name, and the name, type and position of each field.
//! This module reads and writes struct memory through that table, so the
//! layout of a message struct never becomes part of the library's interface.
//! Only the part common to all messages has a fixed layout.

use crate::aid::CAgentID;
use crate::gateway::{CGateway, agent, argument, finish, gateway, invalid, timeout};
use crate::{guarded, text};
use fjage::{AgentID, FjageError, FromValue, GenericMessage, Message, Performative, Value};
use std::alloc::Layout;
use std::any::Any;
use std::collections::HashMap;
use std::ffi::{CStr, CString, c_char, c_int, c_void};
use std::sync::Mutex;

const TYPE_VERSION: u32 = 1;
const ANY_CLASS: &CStr = c"org.arl.fjage.Message";
const BLOCK_ALIGN: usize = 16;

const INT32: u32 = 0;
const INT64: u32 = 1;
const FLOAT: u32 = 2;
const DOUBLE: u32 = 3;
const BOOL: u32 = 4;
const STRING: u32 = 5;
const BYTE_ARRAY: u32 = 6;
const INT_ARRAY: u32 = 7;
const LONG_ARRAY: u32 = 8;
const FLOAT_ARRAY: u32 = 9;
const DOUBLE_ARRAY: u32 = 10;
const STRING_LIST: u32 = 11;

/// Mirrors `fjage_Field` in the header.
#[repr(C)]
pub struct CField {
    name: *const c_char,
    kind: u32,
    offset: usize,
    length_offset: usize,
}

/// Mirrors `fjage_MessageType` in the header.
#[repr(C)]
pub struct CType {
    version: u32,
    clazz: *const c_char,
    parent: Option<extern "C" fn() -> *const CType>,
    perf: u32,
    size: usize,
    fields: *const CField,
    field_count: usize,
    defaults: *const c_void,
}

/// Mirrors `fjage_MessageHeader` in the header.
#[repr(C)]
pub struct CHeader {
    type_: *const CType,
    owner: *mut c_void,
    id: [c_char; 40],
}

/// Mirrors `fjage_MessageCommon` in the header: the start of every message struct.
#[repr(C)]
pub struct CCommon {
    hdr: CHeader,
    message_id: *const c_char,
    perf: u32,
    recipient: *const CAgentID,
    sender: *const CAgentID,
    in_reply_to: *const c_char,
    sent_at: i64,
}

struct StaticType(CType);

// holds only pointers to constant data
unsafe impl Sync for StaticType {}

static MESSAGE_TYPE: StaticType = StaticType(CType {
    version: TYPE_VERSION,
    clazz: ANY_CLASS.as_ptr(),
    parent: None,
    perf: 0,
    size: size_of::<CCommon>(),
    fields: std::ptr::null(),
    field_count: 0,
    defaults: std::ptr::null(),
});

type Cached = (Box<dyn Any>, *const c_void, usize);

/// What the library holds for a message struct that it allocated.
struct Owned {
    generic: GenericMessage,
    class_name: CString,
    block: *mut u8,
    layout: Layout,
    // text, arrays and agent IDs that the struct's fields point to
    keep: Vec<Box<dyn Any>>,
    // results of getters by name, so that a pointer stays valid across calls
    cache: HashMap<(String, u32), Cached>,
    views: Vec<*mut Owned>,
    is_view: bool,
}

impl Drop for Owned {
    fn drop(&mut self) {
        for &view in &self.views {
            drop(unsafe { Box::from_raw(view) });
        }
        unsafe { std::alloc::dealloc(self.block, self.layout) };
    }
}

fn perf_from_c(perf: u32) -> Option<Performative> {
    Some(match perf {
        1 => Performative::Request,
        2 => Performative::Agree,
        3 => Performative::Refuse,
        4 => Performative::Failure,
        5 => Performative::Inform,
        6 => Performative::Confirm,
        7 => Performative::Disconfirm,
        8 => Performative::QueryIf,
        9 => Performative::NotUnderstood,
        10 => Performative::Cfp,
        11 => Performative::Propose,
        12 => Performative::Cancel,
        _ => return None,
    })
}

fn perf_to_c(perf: Option<Performative>) -> u32 {
    (1..=12).find(|&n| perf_from_c(n) == perf).unwrap_or(0)
}

#[unsafe(no_mangle)]
pub extern "C" fn fjage_Performative_name(perf: u32) -> *const c_char {
    const NAMES: [&CStr; 13] = [
        c"NONE",
        c"REQUEST",
        c"AGREE",
        c"REFUSE",
        c"FAILURE",
        c"INFORM",
        c"CONFIRM",
        c"DISCONFIRM",
        c"QUERY_IF",
        c"NOT_UNDERSTOOD",
        c"CFP",
        c"PROPOSE",
        c"CANCEL",
    ];
    NAMES.get(perf as usize).unwrap_or(&NAMES[0]).as_ptr()
}

unsafe fn checked_type<'a>(ty: *const CType) -> Option<&'a CType> {
    let ty = unsafe { ty.as_ref() }?;
    if ty.version != TYPE_VERSION || ty.size < size_of::<CCommon>() || ty.clazz.is_null() {
        log::error!("message type was built with a header this library does not support");
        return None;
    }
    Some(ty)
}

unsafe fn fields<'a>(ty: &CType) -> &'a [CField] {
    if ty.fields.is_null() {
        &[]
    } else {
        unsafe { std::slice::from_raw_parts(ty.fields, ty.field_count) }
    }
}

unsafe fn class_of<'a>(ty: &CType) -> &'a str {
    unsafe { text(ty.clazz) }.unwrap_or("")
}

unsafe fn find_field<'a>(ty: &CType, name: &str) -> Option<&'a CField> {
    unsafe { fields(ty) }
        .iter()
        .find(|f| unsafe { text(f.name) } == Some(name))
}

// ---- registry of child classes ----

static REGISTRY: Mutex<Option<HashMap<String, usize>>> = Mutex::new(None);

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_registerMessage(ty: *const CType) {
    guarded!((), {
        let Some(checked) = (unsafe { checked_type(ty) }) else {
            return;
        };
        let class_name = unsafe { class_of(checked) }.to_string();
        REGISTRY
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .get_or_insert_with(HashMap::new)
            .insert(class_name, ty as usize);
    })
}

/// True if a message of class `class_name` can be given to a caller who asked for `wanted`.
unsafe fn accepts(class_name: &str, wanted: &CType) -> bool {
    let wanted_class = unsafe { class_of(wanted) };
    if wanted_class == ANY_CLASS.to_str().unwrap() || class_name == wanted_class {
        return true;
    }
    let registered = REGISTRY
        .lock()
        .unwrap_or_else(|e| e.into_inner())
        .as_ref()
        .and_then(|r| r.get(class_name).copied());
    let mut current = registered.map(|p| p as *const CType);
    // bounded, in case of a parent chain that loops
    for _ in 0..64 {
        let Some(ty) = current.and_then(|p| unsafe { p.as_ref() }) else {
            return false;
        };
        if unsafe { class_of(ty) } == wanted_class {
            return true;
        }
        current = ty.parent.map(|parent| parent());
    }
    false
}

// ---- reading and writing struct memory ----

unsafe fn read<T: Copy>(block: *const u8, offset: usize) -> T {
    unsafe { std::ptr::read_unaligned(block.add(offset) as *const T) }
}

unsafe fn write<T>(block: *mut u8, offset: usize, value: T) {
    unsafe { std::ptr::write_unaligned(block.add(offset) as *mut T, value) };
}

unsafe fn read_array<T: Copy>(block: *const u8, field: &CField) -> Option<Vec<T>> {
    let ptr: *const T = unsafe { read(block, field.offset) };
    if ptr.is_null() {
        return None;
    }
    let length: usize = unsafe { read(block, field.length_offset) };
    Some(unsafe { std::slice::from_raw_parts(ptr, length) }.to_vec())
}

/// The value of a struct field, or `None` if it is a null pointer.
unsafe fn read_field(block: *const u8, field: &CField) -> Option<Value> {
    unsafe {
        Some(match field.kind {
            INT32 => Value::from(read::<i32>(block, field.offset)),
            INT64 => Value::from(read::<i64>(block, field.offset)),
            FLOAT => Value::from(read::<f32>(block, field.offset)),
            DOUBLE => Value::from(read::<f64>(block, field.offset)),
            BOOL => Value::from(read::<u8>(block, field.offset) != 0),
            STRING => Value::from(text(read::<*const c_char>(block, field.offset))?),
            BYTE_ARRAY => Value::from(read_array::<u8>(block, field)?),
            INT_ARRAY => Value::from(read_array::<i32>(block, field)?),
            LONG_ARRAY => Value::from(read_array::<i64>(block, field)?),
            FLOAT_ARRAY => Value::from(read_array::<f32>(block, field)?),
            DOUBLE_ARRAY => Value::from(read_array::<f64>(block, field)?),
            STRING_LIST => {
                let pointers = read_array::<*const c_char>(block, field)?;
                Value::from(
                    pointers
                        .iter()
                        .map(|&p| text(p).unwrap_or("").to_string())
                        .collect::<Vec<String>>(),
                )
            }
            _ => return None,
        })
    }
}

fn keep_string(keep: &mut Vec<Box<dyn Any>>, value: &str) -> *const c_char {
    let end = value.find('\0').unwrap_or(value.len());
    let text = CString::new(&value[..end]).unwrap_or_default();
    let ptr = text.as_ptr();
    keep.push(Box::new(text));
    ptr
}

fn keep_array<T: 'static>(keep: &mut Vec<Box<dyn Any>>, values: Vec<T>) -> (*const T, usize) {
    let values = values.into_boxed_slice();
    let result = (values.as_ptr(), values.len());
    keep.push(Box::new(values));
    result
}

unsafe fn write_array<T: 'static>(
    block: *mut u8,
    field: &CField,
    keep: &mut Vec<Box<dyn Any>>,
    values: Option<Vec<T>>,
) -> bool {
    let Some(values) = values else { return false };
    let (ptr, length) = keep_array(keep, values);
    unsafe {
        write(block, field.offset, ptr);
        write(block, field.length_offset, length);
    }
    true
}

/// Writes a value into a struct field. Returns false if the value does not fit the field's type.
unsafe fn write_field(
    block: *mut u8,
    field: &CField,
    value: &Value,
    keep: &mut Vec<Box<dyn Any>>,
) -> bool {
    macro_rules! scalar {
        ($t:ty) => {
            match <$t>::from_value(value) {
                Some(v) => {
                    write(block, field.offset, v);
                    true
                }
                None => false,
            }
        };
    }
    unsafe {
        match field.kind {
            INT32 => scalar!(i32),
            INT64 => scalar!(i64),
            FLOAT => scalar!(f32),
            DOUBLE => scalar!(f64),
            BOOL => match bool::from_value(value) {
                Some(v) => {
                    write(block, field.offset, u8::from(v));
                    true
                }
                None => false,
            },
            STRING => match value {
                Value::String(s) => {
                    write(block, field.offset, keep_string(keep, s));
                    true
                }
                _ => false,
            },
            BYTE_ARRAY => write_array(block, field, keep, Vec::<u8>::from_value(value)),
            INT_ARRAY => write_array(block, field, keep, Vec::<i32>::from_value(value)),
            LONG_ARRAY => write_array(block, field, keep, Vec::<i64>::from_value(value)),
            FLOAT_ARRAY => write_array(block, field, keep, Vec::<f32>::from_value(value)),
            DOUBLE_ARRAY => write_array(block, field, keep, Vec::<f64>::from_value(value)),
            STRING_LIST => {
                let pointers = Vec::<String>::from_value(value).map(|items| {
                    items
                        .iter()
                        .map(|s| keep_string(keep, s))
                        .collect::<Vec<_>>()
                });
                write_array(block, field, keep, pointers)
            }
            _ => false,
        }
    }
}

fn keep_agent(keep: &mut Vec<Box<dyn Any>>, agent: &Option<AgentID>) -> *const CAgentID {
    let Some(agent) = agent else {
        return std::ptr::null();
    };
    let boxed = Box::new(CAgentID::new(agent.clone()));
    let ptr = &raw const *boxed;
    keep.push(boxed);
    ptr
}

/// Builds a struct of the given type from a message. The struct is released with `fjage_Message_free()`.
unsafe fn to_struct(generic: GenericMessage, ty: &CType, is_view: bool) -> *mut CCommon {
    let layout = Layout::from_size_align(ty.size, BLOCK_ALIGN).unwrap();
    let block = unsafe { std::alloc::alloc_zeroed(layout) };
    if block.is_null() {
        std::alloc::handle_alloc_error(layout);
    }
    if !ty.defaults.is_null() {
        unsafe { std::ptr::copy_nonoverlapping(ty.defaults as *const u8, block, ty.size) };
    }
    let mut keep: Vec<Box<dyn Any>> = Vec::new();
    for field in unsafe { fields(ty) } {
        let Some(name) = (unsafe { text(field.name) }) else {
            continue;
        };
        let Some(value) = generic.get(name) else {
            continue;
        };
        if !unsafe { write_field(block, field, value, &mut keep) } {
            log::warn!(
                "field {name} of {} has an unexpected type, keeping its default",
                generic.class_name()
            );
        }
    }
    let common = block as *mut CCommon;
    unsafe {
        (*common).hdr.type_ = ty;
        (*common).hdr.id = [0; 40];
        (*common).message_id = keep_string(&mut keep, &generic.message_id);
        (*common).perf = perf_to_c(generic.perf);
        (*common).recipient = keep_agent(&mut keep, &generic.recipient);
        (*common).sender = keep_agent(&mut keep, &generic.sender);
        (*common).in_reply_to = generic
            .in_reply_to
            .as_deref()
            .map_or(std::ptr::null(), |s| keep_string(&mut keep, s));
        (*common).sent_at = generic.sent_at.unwrap_or(0);
    }
    let class_name = CString::new(generic.class_name()).unwrap_or_default();
    let owned = Box::new(Owned {
        generic,
        class_name,
        block,
        layout,
        keep,
        cache: HashMap::new(),
        views: Vec::new(),
        is_view,
    });
    unsafe { (*common).hdr.owner = Box::into_raw(owned) as *mut c_void };
    common
}

unsafe fn owner<'a>(hdr: *const CHeader) -> Option<&'a mut Owned> {
    unsafe { ((*hdr).owner as *mut Owned).as_mut() }
}

/// Reads a message struct. Gives the message an ID if it has none.
unsafe fn from_struct(hdr: *mut CHeader) -> Option<GenericMessage> {
    if hdr.is_null() {
        log::error!("message is NULL");
        return None;
    }
    let ty = unsafe { checked_type((*hdr).type_) }?;
    let common = hdr as *mut CCommon;
    let block = hdr as *const u8;
    let mut generic = match unsafe { owner(hdr) } {
        Some(owned) => owned.generic.clone(),
        None => GenericMessage::new(unsafe { class_of(ty) }, Performative::Inform),
    };
    unsafe {
        match text((*common).message_id).filter(|id| !id.is_empty()) {
            Some(id) => generic.message_id = id.to_string(),
            None => {
                generic.message_id = fjage::new_message_id();
                let id = &mut (*hdr).id;
                for (slot, byte) in id
                    .iter_mut()
                    .zip(generic.message_id.bytes().chain(std::iter::repeat(0)))
                {
                    *slot = byte as c_char;
                }
                id[39] = 0;
                (*common).message_id = id.as_ptr();
            }
        }
        generic.perf = perf_from_c((*common).perf);
        generic.recipient = (*common).recipient.as_ref().map(|a| a.aid.clone());
        generic.in_reply_to = text((*common).in_reply_to).map(str::to_string);
    }
    for field in unsafe { fields(ty) } {
        let Some(name) = (unsafe { text(field.name) }) else {
            continue;
        };
        match unsafe { read_field(block, field) } {
            Some(value) => generic.set(name, value),
            None => {
                generic.remove(name);
            }
        }
    }
    Some(generic)
}

unsafe fn deliver(generic: Option<GenericMessage>, ty: &CType) -> *mut c_void {
    match generic {
        Some(generic) => unsafe { to_struct(generic, ty, false) as *mut c_void },
        None => std::ptr::null_mut(),
    }
}

// ---- sending and receiving ----

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Gateway_send_(gw: *mut CGateway, msg: *mut CHeader) -> bool {
    guarded!(false, {
        match (unsafe { gw.as_ref() }, unsafe { from_struct(msg) }) {
            (Some(g), Some(generic)) => g.gw.send(&generic),
            _ => false,
        }
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_AgentID_send_(aid: *const CAgentID, msg: *mut CHeader) -> bool {
    guarded!(false, {
        match (unsafe { aid.as_ref() }, unsafe { from_struct(msg) }) {
            (Some(aid), Some(generic)) => aid.aid.send(&generic),
            _ => false,
        }
    })
}

unsafe fn wanted_type<'a>(ty: *const CType) -> fjage::Result<&'a CType> {
    unsafe { checked_type(ty) }
        .ok_or_else(|| invalid("message type is NULL or from another version of the header"))
}

unsafe fn outgoing(msg: *mut CHeader) -> fjage::Result<GenericMessage> {
    unsafe { from_struct(msg) }.ok_or_else(|| invalid("message is NULL or not a message"))
}

unsafe fn reply(reply: Option<GenericMessage>, ty: &CType) -> fjage::Result<*mut c_void> {
    let Some(reply) = reply else {
        return Ok(std::ptr::null_mut());
    };
    if !unsafe { accepts(reply.class_name(), ty) } {
        let perf = reply.perf.map_or("no performative", |p| p.name());
        return Err(FjageError::Protocol(format!(
            "reply is a {} ({perf}) where {} was asked for",
            reply.class_name(),
            unsafe { class_of(ty) }
        )));
    }
    Ok(unsafe { to_struct(reply, ty, false) as *mut c_void })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Gateway_request_(
    gw: *mut CGateway,
    ty: *const CType,
    msg: *mut CHeader,
    ms: i32,
    err: *mut c_int,
) -> *mut c_void {
    guarded!(std::ptr::null_mut(), {
        let rsp = (|| unsafe {
            let (g, ty, timeout, generic) =
                (gateway(gw)?, wanted_type(ty)?, timeout(ms)?, outgoing(msg)?);
            reply(g.gw.request::<GenericMessage>(&generic, timeout)?, ty)
        })();
        unsafe { finish(err, "request", std::ptr::null_mut(), rsp) }
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_AgentID_request_(
    aid: *const CAgentID,
    ty: *const CType,
    msg: *mut CHeader,
    ms: i32,
    err: *mut c_int,
) -> *mut c_void {
    guarded!(std::ptr::null_mut(), {
        let rsp = (|| unsafe {
            let (aid, ty, timeout, generic) =
                (agent(aid)?, wanted_type(ty)?, timeout(ms)?, outgoing(msg)?);
            reply(aid.aid.request::<GenericMessage>(&generic, timeout)?, ty)
        })();
        unsafe { finish(err, "request", std::ptr::null_mut(), rsp) }
    })
}

unsafe fn receive(
    gw: *mut CGateway,
    ty: *const CType,
    ms: i32,
    err: *mut c_int,
    matches: fjage::Result<impl Fn(&GenericMessage) -> bool>,
) -> *mut c_void {
    let msg = (|| unsafe {
        let (g, ty, timeout, matches) = (gateway(gw)?, wanted_type(ty)?, timeout(ms)?, matches?);
        let filter = |m: &GenericMessage| accepts(m.class_name(), ty) && matches(m);
        Ok(deliver(g.gw.receive_if(filter, timeout)?, ty))
    })();
    unsafe { finish(err, "receive", std::ptr::null_mut(), msg) }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Gateway_receive_(
    gw: *mut CGateway,
    ty: *const CType,
    ms: i32,
    err: *mut c_int,
) -> *mut c_void {
    guarded!(std::ptr::null_mut(), {
        unsafe { receive(gw, ty, ms, err, Ok(|_: &GenericMessage| true)) }
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Gateway_receiveReply_(
    gw: *mut CGateway,
    ty: *const CType,
    message_id: *const c_char,
    ms: i32,
    err: *mut c_int,
) -> *mut c_void {
    guarded!(std::ptr::null_mut(), {
        let matches = unsafe { argument(message_id, "message ID") }
            .map(|id| move |m: &GenericMessage| m.in_reply_to.as_deref() == Some(id));
        unsafe { receive(gw, ty, ms, err, matches) }
    })
}

type Filter = extern "C" fn(*const CHeader, *mut c_void) -> bool;

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Gateway_receiveIf_(
    gw: *mut CGateway,
    ty: *const CType,
    filter: Option<Filter>,
    context: *mut c_void,
    ms: i32,
    err: *mut c_int,
) -> *mut c_void {
    guarded!(std::ptr::null_mut(), {
        // the filter sees each candidate as a struct of the type asked for
        let matches = match (filter, unsafe { checked_type(ty) }) {
            (Some(filter), Some(checked)) => Ok(move |m: &GenericMessage| {
                let candidate = unsafe { to_struct(m.clone(), checked, false) };
                let wanted = filter(candidate as *const CHeader, context);
                unsafe { fjage_Message_free(candidate as *mut c_void) };
                wanted
            }),
            _ => Err(invalid("filter or message type is NULL")),
        };
        unsafe { receive(gw, ty, ms, err, matches) }
    })
}

// ---- messages ----

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_new_Message_(class_name: *const c_char, perf: u32) -> *mut c_void {
    guarded!(std::ptr::null_mut(), {
        let class_name = unsafe { text(class_name) }.unwrap_or(ANY_CLASS.to_str().unwrap());
        let mut generic = GenericMessage::new(class_name, Performative::Inform);
        generic.perf = perf_from_c(perf);
        unsafe { to_struct(generic, &MESSAGE_TYPE.0, false) as *mut c_void }
    })
}

/// Reads or changes a parameter for callers that hold values in messages, as
/// the C++ interface does. The value to set is the field `value` of `holder`,
/// or `holder` is NULL to read. The result is a message whose field `value`
/// is the value the agent reports, or whose field `null` is set if it reports none.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_AgentID_parameter_(
    aid: *const CAgentID,
    param: *const c_char,
    index: i32,
    holder: *const CHeader,
    err: *mut c_int,
) -> *mut c_void {
    guarded!(std::ptr::null_mut(), {
        let reported = (|| unsafe {
            let (aid, param) = (agent(aid)?, argument(param, "parameter name")?);
            let value = if holder.is_null() {
                aid.aid.get_indexed::<Value>(param, index)?
            } else {
                let value = field_value(holder, c"value".as_ptr())
                    .ok_or_else(|| invalid("no value to set"))?;
                aid.aid.set_indexed(param, index, value)?
            };
            let mut generic = GenericMessage::default();
            match value {
                Value::Null => generic.set("null", true),
                value => generic.set("value", value),
            }
            Ok(to_struct(generic, &MESSAGE_TYPE.0, false) as *mut c_void)
        })();
        unsafe { finish(err, "parameter access", std::ptr::null_mut(), reported) }
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Message_free(msg: *mut c_void) {
    guarded!((), {
        let hdr = msg as *mut CHeader;
        if hdr.is_null() {
            return;
        }
        let Some(owned) = (unsafe { owner(hdr) }) else {
            return;
        };
        if owned.is_view {
            log::warn!(
                "a message from fjage_Message_as() is released with the message it came from"
            );
            return;
        }
        drop(unsafe { Box::from_raw(owned as *mut Owned) });
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Message_as_(msg: *const CHeader, ty: *const CType) -> *mut c_void {
    guarded!(std::ptr::null_mut(), {
        if msg.is_null() {
            return std::ptr::null_mut();
        }
        let (Some(ty), Some(owned)) = (unsafe { checked_type(ty) }, unsafe { owner(msg) }) else {
            return std::ptr::null_mut();
        };
        if !unsafe { accepts(owned.generic.class_name(), ty) } {
            return std::ptr::null_mut();
        }
        let view = unsafe { to_struct(owned.generic.clone(), ty, true) };
        owned.views.push(unsafe { (*view).hdr.owner } as *mut Owned);
        view as *mut c_void
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Message_getClassName_(msg: *const CHeader) -> *const c_char {
    guarded!(std::ptr::null(), {
        if msg.is_null() {
            return std::ptr::null();
        }
        match unsafe { owner(msg) } {
            Some(owned) => owned.class_name.as_ptr(),
            None => unsafe { (*msg).type_.as_ref() }.map_or(std::ptr::null(), |ty| ty.clazz),
        }
    })
}

/// The value of a field by name: from the struct if its type lists the field, or else from the message as it arrived.
unsafe fn field_value(msg: *const CHeader, name: *const c_char) -> Option<Value> {
    if msg.is_null() {
        return None;
    }
    let name = unsafe { text(name) }?;
    let ty = unsafe { checked_type((*msg).type_) }?;
    match unsafe { find_field(ty, name) } {
        Some(field) => unsafe { read_field(msg as *const u8, field) },
        None => unsafe { owner(msg) }?.generic.get(name).cloned(),
    }
}

unsafe fn set_field(msg: *mut CHeader, name: *const c_char, value: Option<Value>) {
    if msg.is_null() {
        return;
    }
    let Some(name) = (unsafe { text(name) }) else {
        return;
    };
    let Some(ty) = (unsafe { checked_type((*msg).type_) }) else {
        return;
    };
    let Some(owned) = (unsafe { owner(msg) }) else {
        log::warn!(
            "field {name} was not set: fields are set by name only on a message from the library"
        );
        return;
    };
    owned.cache.retain(|(cached, _), _| cached != name);
    match (unsafe { find_field(ty, name) }, value) {
        (Some(field), Some(value)) => {
            if !unsafe { write_field(msg as *mut u8, field, &value, &mut owned.keep) } {
                log::warn!("field {name} was not set: the value is of another type");
            }
        }
        (Some(_), None) => log::warn!("field {name} was not set: the value is NULL"),
        (None, Some(value)) => owned.generic.set(name, value),
        (None, None) => {
            owned.generic.remove(name);
        }
    }
}

macro_rules! scalar_field {
    ($get:ident, $set:ident, $t:ty) => {
        #[unsafe(no_mangle)]
        pub unsafe extern "C" fn $get(
            msg: *const CHeader,
            name: *const c_char,
            value: *mut $t,
        ) -> bool {
            guarded!(false, {
                match unsafe { field_value(msg, name) }
                    .as_ref()
                    .and_then(<$t>::from_value)
                {
                    Some(v) => {
                        if !value.is_null() {
                            unsafe { *value = v };
                        }
                        true
                    }
                    None => false,
                }
            })
        }

        #[unsafe(no_mangle)]
        pub unsafe extern "C" fn $set(msg: *mut CHeader, name: *const c_char, value: $t) {
            guarded!((), {
                unsafe { set_field(msg, name, Some(Value::from(value))) }
            })
        }
    };
}

scalar_field!(fjage_Message_getBool_, fjage_Message_setBool_, bool);
scalar_field!(fjage_Message_getInt_, fjage_Message_setInt_, i32);
scalar_field!(fjage_Message_getLong_, fjage_Message_setLong_, i64);
scalar_field!(fjage_Message_getDouble_, fjage_Message_setDouble_, f64);

/// The field as a pointer into the struct itself, when the struct holds it in exactly the form asked for.
unsafe fn direct<T>(
    msg: *const CHeader,
    name: *const c_char,
    kind: u32,
) -> Option<(*const T, usize)> {
    let ty = unsafe { checked_type((*msg).type_) }?;
    let field = unsafe { find_field(ty, text(name)?) }.filter(|f| f.kind == kind)?;
    let ptr: *const T = unsafe { read(msg as *const u8, field.offset) };
    let length = if kind == STRING {
        0
    } else {
        unsafe { read(msg as *const u8, field.length_offset) }
    };
    Some((ptr, length))
}

/// Keeps a converted value with the message, so that the pointer handed to C stays valid.
unsafe fn cached<T: 'static>(
    msg: *const CHeader,
    name: *const c_char,
    kind: u32,
    make: impl FnOnce(&Value, &mut Vec<Box<dyn Any>>) -> Option<(*const T, usize)>,
) -> Option<(*const T, usize)> {
    let key = (unsafe { text(name) }?.to_string(), kind);
    let owned = unsafe { owner(msg) }?;
    if let Some((_, ptr, length)) = owned.cache.get(&key) {
        return Some((*ptr as *const T, *length));
    }
    let value = unsafe { field_value(msg, name) }?;
    let mut keep = Vec::new();
    let (ptr, length) = make(&value, &mut keep)?;
    owned
        .cache
        .insert(key, (Box::new(keep), ptr as *const c_void, length));
    Some((ptr, length))
}

unsafe fn give<T>(found: Option<(*const T, usize)>, count: *mut usize) -> *const T {
    let (ptr, length) = found.unwrap_or((std::ptr::null(), 0));
    if !count.is_null() {
        unsafe { *count = length };
    }
    ptr
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Message_getString_(
    msg: *const CHeader,
    name: *const c_char,
) -> *const c_char {
    guarded!(std::ptr::null(), {
        if msg.is_null() {
            return std::ptr::null();
        }
        let found = unsafe { direct::<c_char>(msg, name, STRING) }.or_else(|| unsafe {
            cached(msg, name, STRING, |value, keep| match value {
                Value::String(s) => Some((keep_string(keep, s), 0)),
                _ => None,
            })
        });
        unsafe { give(found, std::ptr::null_mut()) }
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Message_setString_(
    msg: *mut CHeader,
    name: *const c_char,
    value: *const c_char,
) {
    guarded!((), {
        unsafe { set_field(msg, name, text(value).map(Value::from)) }
    })
}

macro_rules! array_field {
    ($get:ident, $set:ident, $t:ty, $kind:expr) => {
        #[unsafe(no_mangle)]
        pub unsafe extern "C" fn $get(
            msg: *const CHeader,
            name: *const c_char,
            count: *mut usize,
        ) -> *const $t {
            guarded!(std::ptr::null(), {
                if msg.is_null() {
                    return unsafe { give(None, count) };
                }
                let found = unsafe { direct::<$t>(msg, name, $kind) }.or_else(|| unsafe {
                    cached(msg, name, $kind, |value, keep| {
                        Vec::<$t>::from_value(value).map(|v| keep_array(keep, v))
                    })
                });
                unsafe { give(found, count) }
            })
        }

        #[unsafe(no_mangle)]
        pub unsafe extern "C" fn $set(
            msg: *mut CHeader,
            name: *const c_char,
            values: *const $t,
            count: usize,
        ) {
            guarded!((), {
                let value = if values.is_null() {
                    None
                } else {
                    Some(Value::from(
                        unsafe { std::slice::from_raw_parts(values, count) }.to_vec(),
                    ))
                };
                unsafe { set_field(msg, name, value) }
            })
        }
    };
}

array_field!(
    fjage_Message_getBytes_,
    fjage_Message_setBytes_,
    u8,
    BYTE_ARRAY
);
array_field!(
    fjage_Message_getInts_,
    fjage_Message_setInts_,
    i32,
    INT_ARRAY
);
array_field!(
    fjage_Message_getLongs_,
    fjage_Message_setLongs_,
    i64,
    LONG_ARRAY
);
array_field!(
    fjage_Message_getFloats_,
    fjage_Message_setFloats_,
    f32,
    FLOAT_ARRAY
);
array_field!(
    fjage_Message_getDoubles_,
    fjage_Message_setDoubles_,
    f64,
    DOUBLE_ARRAY
);

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Message_getStrings_(
    msg: *const CHeader,
    name: *const c_char,
    count: *mut usize,
) -> *const *const c_char {
    guarded!(std::ptr::null(), {
        if msg.is_null() {
            return unsafe { give(None, count) };
        }
        let found = unsafe { direct::<*const c_char>(msg, name, STRING_LIST) }.or_else(|| unsafe {
            cached(msg, name, STRING_LIST, |value, keep| {
                let pointers: Vec<*const c_char> = Vec::<String>::from_value(value)?
                    .iter()
                    .map(|s| keep_string(keep, s))
                    .collect();
                Some(keep_array(keep, pointers))
            })
        });
        unsafe { give(found, count) }
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Message_setStrings_(
    msg: *mut CHeader,
    name: *const c_char,
    values: *const *const c_char,
    count: usize,
) {
    guarded!((), {
        let value = if values.is_null() {
            None
        } else {
            let pointers = unsafe { std::slice::from_raw_parts(values, count) };
            Some(Value::from(
                pointers
                    .iter()
                    .map(|&p| unsafe { text(p) }.unwrap_or("").to_string())
                    .collect::<Vec<String>>(),
            ))
        };
        unsafe { set_field(msg, name, value) }
    })
}
