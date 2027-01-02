//! Messages as C structs.
//!
//! A message type is described by a table that the user's own compiler
//! builds: the class name, and the name, type and position of each field.
//! This module reads and writes struct memory through that table, so the
//! layout of a message struct never becomes part of the library's interface.
//! Only the part common to all messages has a fixed layout.

use crate::aid::CAgentID;
use crate::gateway::{CGateway, agent, argument, finish, gateway, invalid, timeout};
use crate::memory::{Handed, hand_out};
use crate::{checked_text, guarded, text};
use fjage::{
    AgentID, Complex, FjageError, FromValue, GenericMessage, Message, Parameters, Performative,
    Value,
};
use std::alloc::Layout;
use std::any::Any;
use std::borrow::Cow;
use std::collections::{BTreeMap, HashMap};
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
const MAP: u32 = 12;
const LIST: u32 = 13;
const ENUM: u32 = 14;
const AGENT_ID: u32 = 15;
const MAYBE_BOOL: u32 = 16;
const MAYBE_INT: u32 = 17;
const MAYBE_LONG: u32 = 18;
const INT_LIST: u32 = 19;
const LONG_LIST: u32 = 20;
const FLOAT_LIST: u32 = 21;
const DOUBLE_LIST: u32 = 22;

/// Mirrors `fjage_MaybeBool`, `fjage_MaybeInt` and `fjage_MaybeLong` in the header.
#[repr(C)]
#[derive(Clone, Copy)]
struct Maybe<T> {
    is_set: u8,
    value: T,
}

impl<T: Copy + Default> Maybe<T> {
    fn unset() -> Maybe<T> {
        Maybe {
            is_set: 0,
            value: T::default(),
        }
    }

    fn get(self) -> Option<T> {
        (self.is_set != 0).then_some(self.value)
    }
}

/// Mirrors `fjage_Field` in the header.
#[repr(C)]
pub struct CField {
    name: *const c_char,
    kind: u32,
    offset: usize,
    names: *const *const c_char,
    name_count: usize,
    size: usize,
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
    // the fields by name, made when first asked for; a separate allocation, so
    // that it and this struct can be changed through each other
    fields: *mut CMap,
    views: Vec<*mut Owned>,
    // the name of a field that was given text that is not UTF-8
    invalid: Option<String>,
}

impl Drop for Owned {
    fn drop(&mut self) {
        for &view in &self.views {
            drop(unsafe { Box::from_raw(view) });
        }
        if !self.fields.is_null() {
            drop(unsafe { Box::from_raw(self.fields) });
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

pub(crate) unsafe fn checked_type<'a>(ty: *const CType) -> Option<&'a CType> {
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
pub(crate) unsafe fn accepts(class_name: &str, wanted: &CType) -> bool {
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

const POINTER: usize = size_of::<usize>();

/// The numbers a complex array holds for each of its items.
const PARTS: usize = 2;

unsafe fn is_complex(block: *const u8, field: &CField) -> bool {
    matches!(field.kind, FLOAT_ARRAY | DOUBLE_ARRAY)
        && unsafe { read::<u8>(block, field.offset + 2 * POINTER) } != 0
}

/// The contents of an array field, or `None` if its pointer is null.
unsafe fn read_array<T: Copy>(block: *const u8, field: &CField) -> Option<Vec<T>> {
    let ptr: *const T = unsafe { read(block, field.offset) };
    if ptr.is_null() {
        return None;
    }
    let length: usize = unsafe { read(block, field.offset + POINTER) };
    let count = if unsafe { is_complex(block, field) } {
        length * PARTS
    } else {
        length
    };
    Some(unsafe { std::slice::from_raw_parts(ptr, count) }.to_vec())
}

fn paired<T: Copy>(parts: &[T]) -> Vec<Complex<T>> {
    parts
        .chunks_exact(PARTS)
        .map(|pair| Complex::new(pair[0], pair[1]))
        .collect()
}

fn whole_pairs<T>(key: &str, mut parts: Vec<T>, complex: bool) -> Vec<T> {
    if complex && parts.len() % PARTS != 0 {
        log::warn!("{key} has an odd number of parts, so the last one is dropped");
        parts.pop();
    }
    parts
}

fn interleaved<T: Copy>(values: &[Complex<T>]) -> Vec<T> {
    values.iter().flat_map(|z| [z.re, z.im]).collect()
}

/// The numbers of an array of float or double, with whether they are the parts of complex numbers.
trait Parts: Sized {
    fn parts(value: &Value) -> Option<(Vec<Self>, bool)>;
    fn joined(parts: Vec<Self>, complex: bool) -> Value;
}

impl Parts for f32 {
    fn parts(value: &Value) -> Option<(Vec<f32>, bool)> {
        match value {
            Value::ComplexFloats(v) => Some((interleaved(v), true)),
            Value::ComplexDoubles(v) => {
                Some((interleaved(v).iter().map(|&x| x as f32).collect(), true))
            }
            _ => Some((Vec::<f32>::from_value(value)?, false)),
        }
    }

    fn joined(parts: Vec<f32>, complex: bool) -> Value {
        if complex {
            Value::ComplexFloats(paired(&parts))
        } else {
            Value::Floats(parts)
        }
    }
}

impl Parts for f64 {
    fn parts(value: &Value) -> Option<(Vec<f64>, bool)> {
        match value {
            Value::ComplexDoubles(v) => Some((interleaved(v), true)),
            Value::ComplexFloats(v) => {
                Some((interleaved(v).iter().map(|&x| f64::from(x)).collect(), true))
            }
            _ => Some((Vec::<f64>::from_value(value)?, false)),
        }
    }

    fn joined(parts: Vec<f64>, complex: bool) -> Value {
        if complex {
            Value::ComplexDoubles(paired(&parts))
        } else {
            Value::Doubles(parts)
        }
    }
}

unsafe fn read_parts<T: Parts + Copy>(block: *const u8, field: &CField) -> Option<Value> {
    let parts = unsafe { read_array::<T>(block, field) }?;
    Some(T::joined(parts, unsafe { is_complex(block, field) }))
}

unsafe fn write_parts<T: Parts + 'static>(
    block: *mut u8,
    field: &CField,
    keep: &mut Vec<Box<dyn Any>>,
    value: &Value,
) -> bool {
    let Some((parts, complex)) = T::parts(value) else {
        return false;
    };
    let (ptr, count) = keep_array(keep, parts);
    unsafe {
        write(block, field.offset, ptr);
        write(
            block,
            field.offset + POINTER,
            if complex { count / PARTS } else { count },
        );
        write(block, field.offset + 2 * POINTER, u8::from(complex));
    }
    true
}

unsafe fn enum_names<'a>(field: &CField) -> &'a [*const c_char] {
    if field.names.is_null() {
        &[]
    } else {
        unsafe { std::slice::from_raw_parts(field.names, field.name_count) }
    }
}

unsafe fn read_enum(block: *const u8, field: &CField) -> Option<Value> {
    let number = unsafe {
        match field.size {
            1 => u64::from(read::<u8>(block, field.offset)),
            2 => u64::from(read::<u16>(block, field.offset)),
            4 => u64::from(read::<u32>(block, field.offset)),
            8 => read::<u64>(block, field.offset),
            _ => return None,
        }
    };
    let known = usize::try_from(number)
        .ok()
        .and_then(|index| unsafe { enum_names(field) }.get(index));
    match known {
        Some(&name) => unsafe { text(name) }.map(Value::from),
        None => {
            log::warn!("enum value {number} has no name");
            None
        }
    }
}

unsafe fn write_enum_index(block: *mut u8, field: &CField, index: usize) -> bool {
    unsafe {
        match field.size {
            1 => write(block, field.offset, index as u8),
            2 => write(block, field.offset, index as u16),
            4 => write(block, field.offset, index as u32),
            8 => write(block, field.offset, index as u64),
            _ => return false,
        }
    }
    true
}

unsafe fn write_enum(block: *mut u8, field: &CField, name: &str) -> bool {
    let index = unsafe { enum_names(field) }
        .iter()
        .position(|&known| unsafe { text(known) } == Some(name));
    match index {
        Some(index) => unsafe { write_enum_index(block, field, index) },
        None => false,
    }
}

/// Puts a field in the state that means it has no value. A field whose type has no such state is left alone.
unsafe fn clear_field(block: *mut u8, field: &CField) {
    unsafe {
        match field.kind {
            FLOAT => write(block, field.offset, f32::NAN),
            DOUBLE => write(block, field.offset, f64::NAN),
            STRING | AGENT_ID => write(block, field.offset, std::ptr::null::<c_void>()),
            BYTE_ARRAY | INT_ARRAY | LONG_ARRAY | STRING_LIST | INT_LIST | LONG_LIST => {
                write(block, field.offset, std::ptr::null::<c_void>());
                write(block, field.offset + POINTER, 0usize);
            }
            FLOAT_ARRAY | DOUBLE_ARRAY | FLOAT_LIST | DOUBLE_LIST => {
                write(block, field.offset, std::ptr::null::<c_void>());
                write(block, field.offset + POINTER, 0usize);
                write(block, field.offset + 2 * POINTER, 0u8);
            }
            ENUM => {
                let unnamed = enum_names(field).iter().position(|name| name.is_null());
                if let Some(index) = unnamed {
                    write_enum_index(block, field, index);
                }
            }
            MAYBE_BOOL => write(block, field.offset, Maybe::<u8>::unset()),
            MAYBE_INT => write(block, field.offset, Maybe::<i32>::unset()),
            MAYBE_LONG => write(block, field.offset, Maybe::<i64>::unset()),
            _ => {}
        }
    }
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
            ENUM => read_enum(block, field)?,
            AGENT_ID => Value::from(&read::<*const CAgentID>(block, field.offset).as_ref()?.aid),
            MAYBE_BOOL => Value::from(read::<Maybe<u8>>(block, field.offset).get()? != 0),
            MAYBE_INT => Value::from(read::<Maybe<i32>>(block, field.offset).get()?),
            MAYBE_LONG => Value::from(read::<Maybe<i64>>(block, field.offset).get()?),
            BYTE_ARRAY => Value::from(read_array::<u8>(block, field)?),
            INT_ARRAY => Value::from(read_array::<i32>(block, field)?),
            LONG_ARRAY => Value::from(read_array::<i64>(block, field)?),
            FLOAT_ARRAY => read_parts::<f32>(block, field)?,
            DOUBLE_ARRAY => read_parts::<f64>(block, field)?,
            INT_LIST => plain_list(read_array::<i32>(block, field)?),
            LONG_LIST => plain_list(read_array::<i64>(block, field)?),
            FLOAT_LIST => plain_list(read_array::<f32>(block, field)?),
            DOUBLE_LIST => plain_list(read_array::<f64>(block, field)?),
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

/// A list of numbers, which is sent as a plain JSON array and never packed.
fn plain_list<T: Into<Value>>(values: Vec<T>) -> Value {
    Value::List(values.into_iter().map(Into::into).collect())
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
        write(block, field.offset + POINTER, length);
    }
    true
}

/// Writes a value into a struct field. Returns false if the value does not fit the field's type.
unsafe fn write_field(
    block: *mut u8,
    field: &CField,
    value: &Value,
    from: &GenericMessage,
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
    macro_rules! maybe {
        ($t:ty, $stored:ty) => {
            match <$t>::from_value(value) {
                Some(v) => {
                    let value = <$stored>::from(v);
                    write(block, field.offset, Maybe { is_set: 1, value });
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
            STRING => match String::from_value(value) {
                Some(s) => {
                    write(block, field.offset, keep_string(keep, &s));
                    true
                }
                None => false,
            },
            MAYBE_BOOL => maybe!(bool, u8),
            MAYBE_INT => maybe!(i32, i32),
            MAYBE_LONG => maybe!(i64, i64),
            ENUM => match String::from_value(value) {
                Some(name) => write_enum(block, field, &name),
                None => false,
            },
            AGENT_ID => {
                let agent = fjage::__private::agent_in(from, value);
                if agent.is_some() {
                    write(block, field.offset, keep_agent(keep, &agent));
                }
                agent.is_some()
            }
            BYTE_ARRAY => write_array(block, field, keep, Vec::<u8>::from_value(value)),
            INT_ARRAY => write_array(block, field, keep, Vec::<i32>::from_value(value)),
            LONG_ARRAY => write_array(block, field, keep, Vec::<i64>::from_value(value)),
            FLOAT_ARRAY => write_parts::<f32>(block, field, keep, value),
            DOUBLE_ARRAY => write_parts::<f64>(block, field, keep, value),
            INT_LIST => write_array(block, field, keep, Vec::<i32>::from_value(value)),
            LONG_LIST => write_array(block, field, keep, Vec::<i64>::from_value(value)),
            FLOAT_LIST => write_array(block, field, keep, Vec::<f32>::from_value(value)),
            DOUBLE_LIST => write_array(block, field, keep, Vec::<f64>::from_value(value)),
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

/// Builds a struct of the given type from a message. The struct is released with `release()`.
unsafe fn to_struct(generic: GenericMessage, ty: &CType) -> *mut CCommon {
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
            unsafe { clear_field(block, field) };
            continue;
        };
        if !unsafe { write_field(block, field, value, &generic, &mut keep) } {
            log::warn!(
                "field {name} of {} has an unexpected value, which is ignored",
                generic.class_name()
            );
            unsafe { clear_field(block, field) };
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
        fields: std::ptr::null_mut(),
        views: Vec::new(),
        invalid: None,
    });
    unsafe { (*common).hdr.owner = Box::into_raw(owned) as *mut c_void };
    common
}

unsafe fn owner<'a>(hdr: *const CHeader) -> Option<&'a mut Owned> {
    unsafe { ((*hdr).owner as *mut Owned).as_mut() }
}

/// The name of a part of a message struct that holds text that is not UTF-8.
unsafe fn text_not_utf8(hdr: *const CHeader, ty: &CType) -> Option<String> {
    let common = hdr as *const CCommon;
    let block = hdr as *const u8;
    unsafe {
        if checked_text((*common).message_id).is_err() {
            return Some("the message ID".into());
        }
        if checked_text((*common).in_reply_to).is_err() {
            return Some("inReplyTo".into());
        }
        for field in fields(ty) {
            let valid = match field.kind {
                STRING => checked_text(read::<*const c_char>(block, field.offset)).is_ok(),
                STRING_LIST => read_array::<*const c_char>(block, field)
                    .unwrap_or_default()
                    .iter()
                    .all(|&item| checked_text(item).is_ok()),
                _ => true,
            };
            if !valid {
                return Some(format!("field {}", text(field.name).unwrap_or("?")));
            }
        }
        owner(hdr).and_then(|owned| owned.invalid.as_ref().map(|name| format!("field {name}")))
    }
}

/// Reads a message struct. Gives the message an ID if it has none.
pub(crate) unsafe fn from_struct(hdr: *mut CHeader) -> Option<GenericMessage> {
    if hdr.is_null() {
        log::error!("message is NULL");
        return None;
    }
    let ty = unsafe { checked_type((*hdr).type_) }?;
    if let Some(what) = unsafe { text_not_utf8(hdr, ty) } {
        log::error!("{what} of the message is not UTF-8, so the message is not used");
        return None;
    }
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
        Some(generic) => unsafe { handed_struct(generic, ty) },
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
    Ok(unsafe { handed_struct(reply, ty) })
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
        let found = fjage::__private::receive_matching(&g.gw, filter, timeout)?;
        Ok(deliver(found, ty))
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
                let candidate = unsafe { to_struct(m.clone(), checked) };
                let wanted = filter(candidate as *const CHeader, context);
                unsafe { release(candidate as *mut c_void) };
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
        let Ok(class_name) = (unsafe { checked_text(class_name) }) else {
            log::error!("the class name of the message is not UTF-8");
            return std::ptr::null_mut();
        };
        let class_name = class_name.unwrap_or(ANY_CLASS.to_str().unwrap());
        let mut generic = GenericMessage::new(class_name, Performative::Inform);
        generic.perf = perf_from_c(perf);
        unsafe { handed_struct(generic, &MESSAGE_TYPE.0) }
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
                if owner(holder).is_some_and(|owned| owned.invalid.is_some()) {
                    return Err(invalid("the value to set is text that is not UTF-8"));
                }
                let value =
                    message_value(holder, "value").ok_or_else(|| invalid("no value to set"))?;
                aid.aid.set_indexed(param, index, value.into_owned())?
            };
            let mut generic = GenericMessage::default();
            match value {
                Value::Null => generic.set("null", true),
                value => generic.set("value", value),
            }
            Ok(handed_struct(generic, &MESSAGE_TYPE.0))
        })();
        unsafe { finish(err, "parameter access", std::ptr::null_mut(), reported) }
    })
}

/// A copy of a message, with its own class and all of its fields, that the
/// caller releases.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Message_copy_(msg: *const CHeader) -> *mut c_void {
    guarded!(std::ptr::null_mut(), {
        match unsafe { from_struct(msg as *mut CHeader) } {
            Some(generic) => unsafe { handed_struct(generic, &MESSAGE_TYPE.0) },
            None => std::ptr::null_mut(),
        }
    })
}

/// Releases a message struct made by `to_struct()`.
pub(crate) unsafe fn release(msg: *mut c_void) {
    if let Some(owned) = unsafe { owner(msg as *mut CHeader) } {
        drop(unsafe { Box::from_raw(owned as *mut Owned) });
    }
}

pub(crate) unsafe fn handed_struct(generic: GenericMessage, ty: &CType) -> *mut c_void {
    hand_out(
        unsafe { to_struct(generic, ty) } as *mut c_void,
        Handed::Message,
    )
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
        let Some(current) = (unsafe { from_struct(msg as *mut CHeader) }) else {
            return std::ptr::null_mut();
        };
        let view = unsafe { to_struct(current, ty) };
        owned.views.push(unsafe { (*view).hdr.owner } as *mut Owned);
        view as *mut c_void
    })
}

/// Whether a message from the library is of the class of `ty`, or of a child of it.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Message_isA_(msg: *const CHeader, ty: *const CType) -> bool {
    guarded!(false, {
        if msg.is_null() {
            return false;
        }
        match (unsafe { checked_type(ty) }, unsafe { owner(msg) }) {
            (Some(ty), Some(owned)) => unsafe { accepts(owned.generic.class_name(), ty) },
            _ => false,
        }
    })
}

/// Writes a new message ID, 36 characters and a zero byte, into `id`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_newMessageID_(id: *mut c_char) {
    guarded!((), {
        if id.is_null() {
            return;
        }
        let text = fjage::new_message_id();
        let bytes = &text.as_bytes()[..text.len().min(36)];
        unsafe {
            std::ptr::copy_nonoverlapping(bytes.as_ptr(), id as *mut u8, bytes.len());
            *id.add(bytes.len()) = 0;
        }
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
unsafe fn message_value<'a>(msg: *const CHeader, name: &str) -> Option<Cow<'a, Value>> {
    if msg.is_null() {
        return None;
    }
    let ty = unsafe { checked_type((*msg).type_) }?;
    match unsafe { find_field(ty, name) } {
        Some(field) => unsafe { read_field(msg as *const u8, field) }.map(Cow::Owned),
        None => {
            let owned: &'a Owned = unsafe { owner(msg) }?;
            owned.generic.get(name).map(Cow::Borrowed)
        }
    }
}

unsafe fn set_message_value(msg: *mut CHeader, name: &str, value: Option<Value>) {
    let Some(ty) = (unsafe { checked_type((*msg).type_) }) else {
        return;
    };
    let Some(owned) = (unsafe { owner(msg) }) else {
        return;
    };
    match (unsafe { find_field(ty, name) }, value) {
        (Some(field), Some(value)) => {
            if !unsafe {
                write_field(
                    msg as *mut u8,
                    field,
                    &value,
                    &owned.generic,
                    &mut owned.keep,
                )
            } {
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

unsafe fn message_values(msg: *const CHeader) -> BTreeMap<String, Value> {
    let mut values = BTreeMap::new();
    if let Some(owned) = unsafe { owner(msg) } {
        for (name, value) in owned.generic.fields() {
            values.insert(name.to_string(), value.clone());
        }
    }
    if let Some(ty) = unsafe { checked_type((*msg).type_) } {
        for field in unsafe { fields(ty) } {
            let Some(name) = (unsafe { text(field.name) }) else {
                continue;
            };
            match unsafe { read_field(msg as *const u8, field) } {
                Some(value) => values.insert(name.to_string(), value),
                None => values.remove(name),
            };
        }
    }
    values
}

// ---- maps ----

enum Source {
    Values(BTreeMap<String, Value>),
    /// The parameters of an agent, which are also found by their short names.
    Parameters(Parameters),
    /// The fields of a message struct that the library allocated.
    Message(*mut CHeader),
}

/// Named values: the fields of a message, the parameters of an agent, or a map held in either.
pub struct CMap {
    source: Source,
    // what getters returned, so that a pointer stays valid until the map changes
    cache: HashMap<(String, u32), Cached>,
    keys: Option<Vec<CString>>,
    maps: HashMap<String, Box<CMap>>,
    // the name of an entry that was given text that is not UTF-8
    invalid: Option<String>,
}

impl CMap {
    fn new(source: Source) -> CMap {
        CMap {
            source,
            cache: HashMap::new(),
            keys: None,
            maps: HashMap::new(),
            invalid: None,
        }
    }

    /// Notes that an entry was given text that is not UTF-8, so that a message made with it is not sent.
    unsafe fn refuse(&mut self, name: &str) {
        log::error!("the text given for {name} is not UTF-8");
        match self.source {
            Source::Message(msg) => {
                if let Some(owned) = unsafe { owner(msg) } {
                    owned.invalid = Some(name.to_string());
                }
            }
            _ => self.invalid = Some(name.to_string()),
        }
    }

    unsafe fn refused(&self) -> Option<&String> {
        match self.source {
            Source::Message(msg) => unsafe { owner(msg) }.and_then(|owned| owned.invalid.as_ref()),
            _ => self.invalid.as_ref(),
        }
    }

    fn handed(source: Source) -> *mut CMap {
        hand_out(Box::into_raw(Box::new(CMap::new(source))), Handed::Map)
    }

    unsafe fn value(&self, name: &str) -> Option<Cow<'_, Value>> {
        let value = match &self.source {
            Source::Values(values) => values.get(name).map(Cow::Borrowed),
            Source::Parameters(parameters) => parameters.get(name).map(Cow::Borrowed),
            Source::Message(msg) => unsafe { message_value(*msg, name) },
        };
        value.filter(|v| !matches!(**v, Value::Null))
    }

    unsafe fn values(&self) -> BTreeMap<String, Value> {
        let mut values = match &self.source {
            Source::Values(values) => values.clone(),
            Source::Parameters(parameters) => (**parameters).clone(),
            Source::Message(msg) => unsafe { message_values(*msg) },
        };
        values.retain(|_, v| !matches!(v, Value::Null));
        values
    }

    unsafe fn set(&mut self, name: &str, value: Option<Value>) {
        // `name` may point into the keys or the cache, which are dropped below
        let name = &name.to_string();
        if matches!(self.source, Source::Parameters(_)) {
            self.cache.clear();
            self.maps.clear();
        } else {
            self.cache.retain(|(cached, _), _| cached != name);
            self.maps.remove(name);
        }
        self.keys = None;
        let values = match &mut self.source {
            Source::Values(values) => values,
            Source::Parameters(parameters) => &mut **parameters,
            Source::Message(msg) => return unsafe { set_message_value(*msg, name, value) },
        };
        match value {
            Some(value) => {
                values.insert(name.to_string(), value);
            }
            None => {
                values.remove(name);
            }
        }
    }

    unsafe fn copy(&self) -> Source {
        match &self.source {
            Source::Parameters(parameters) => Source::Parameters(parameters.clone()),
            _ => Source::Values(unsafe { self.values() }),
        }
    }

    unsafe fn keys(&mut self) -> &[CString] {
        if self.keys.is_none() {
            let keys = unsafe { self.values() }
                .into_keys()
                .filter_map(|key| CString::new(key).ok())
                .collect();
            self.keys = Some(keys);
        }
        self.keys.as_deref().unwrap_or(&[])
    }

    /// The field as a pointer into the message struct itself, when the struct holds it in exactly the form asked for.
    unsafe fn direct<T>(&self, name: &str, kind: u32) -> Option<(*const T, usize)> {
        let Source::Message(msg) = self.source else {
            return None;
        };
        let ty = unsafe { checked_type((*msg).type_) }?;
        let field = unsafe { find_field(ty, name) }.filter(|f| f.kind == kind)?;
        let ptr: *const T = unsafe { read(msg as *const u8, field.offset) };
        if kind == STRING {
            return Some((ptr, 0));
        }
        let length: usize = unsafe { read(msg as *const u8, field.offset + POINTER) };
        let complex = unsafe { is_complex(msg as *const u8, field) };
        Some((ptr, if complex { length * PARTS } else { length }))
    }

    /// Keeps a converted value with the map, so that the pointer handed to C stays valid.
    unsafe fn cached<T: 'static>(
        &mut self,
        name: &str,
        kind: u32,
        make: impl FnOnce(&Value, &mut Vec<Box<dyn Any>>) -> Option<(*const T, usize)>,
    ) -> Option<(*const T, usize)> {
        let key = (name.to_string(), kind);
        if let Some((_, ptr, length)) = self.cache.get(&key) {
            return Some((*ptr as *const T, *length));
        }
        let value = unsafe { self.value(name) }?;
        let mut keep = Vec::new();
        let (ptr, length) = make(&value, &mut keep)?;
        self.cache
            .insert(key, (Box::new(keep), ptr as *const c_void, length));
        Some((ptr, length))
    }
}

unsafe fn map_and_key<'a>(map: *const CMap, key: *const c_char) -> Option<(&'a mut CMap, &'a str)> {
    Some((unsafe { (map as *mut CMap).as_mut() }?, unsafe {
        text(key)
    }?))
}

/// The fields of a message by name. Borrowed; NULL for a message that the library did not make.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Message_fields_(msg: *const CHeader) -> *mut CMap {
    guarded!(std::ptr::null_mut(), {
        if msg.is_null() {
            return std::ptr::null_mut();
        }
        let Some(owned) = (unsafe { owner(msg) }) else {
            log::warn!("fields are reached by name only on a message from the library");
            return std::ptr::null_mut();
        };
        if owned.fields.is_null() {
            owned.fields = Box::into_raw(Box::new(CMap::new(Source::Message(msg as *mut CHeader))));
        }
        owned.fields
    })
}

#[unsafe(no_mangle)]
pub extern "C" fn fjage_new_Map() -> *mut CMap {
    guarded!(std::ptr::null_mut(), {
        CMap::handed(Source::Values(BTreeMap::new()))
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Map_copy(map: *const CMap) -> *mut CMap {
    guarded!(std::ptr::null_mut(), {
        match unsafe { map.as_ref() } {
            Some(map) => {
                let copy = CMap::handed(unsafe { map.copy() });
                unsafe { (*copy).invalid = map.refused().cloned() };
                copy
            }
            None => std::ptr::null_mut(),
        }
    })
}

pub(crate) unsafe fn release_map(map: *mut c_void) {
    drop(unsafe { Box::from_raw(map as *mut CMap) });
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_AgentID_getAllIndexed(
    aid: *const CAgentID,
    index: i32,
    err: *mut c_int,
) -> *mut CMap {
    guarded!(std::ptr::null_mut(), {
        let all = (|| unsafe {
            Ok(CMap::handed(Source::Parameters(
                agent(aid)?.aid.get_all_indexed(index)?,
            )))
        })();
        unsafe { finish(err, "reading all parameters", std::ptr::null_mut(), all) }
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Map_size(map: *const CMap) -> usize {
    guarded!(0, {
        match unsafe { (map as *mut CMap).as_mut() } {
            Some(map) => unsafe { map.keys() }.len(),
            None => 0,
        }
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Map_key(map: *const CMap, index: usize) -> *const c_char {
    guarded!(std::ptr::null(), {
        unsafe { (map as *mut CMap).as_mut() }
            .and_then(|map| unsafe { map.keys() }.get(index))
            .map_or(std::ptr::null(), |key| key.as_ptr())
    })
}

fn kind_of(value: &Value) -> u32 {
    match value {
        Value::Bool(_) => BOOL,
        Value::Int(i) if i32::try_from(*i).is_ok() => INT32,
        Value::Int(_) => INT64,
        Value::Float(_) => DOUBLE,
        Value::String(_) => STRING,
        Value::Bytes(_) => BYTE_ARRAY,
        Value::Shorts(_) | Value::Ints(_) => INT_ARRAY,
        Value::Longs(_) => LONG_ARRAY,
        Value::Floats(_) | Value::ComplexFloats(_) => FLOAT_ARRAY,
        Value::Doubles(_) | Value::ComplexDoubles(_) => DOUBLE_ARRAY,
        Value::List(items) if items.iter().all(|v| matches!(v, Value::String(_))) => STRING_LIST,
        Value::Map(_) => MAP,
        Value::List(_) | Value::Null => LIST,
    }
}

/// Stores the type of a value. Returns false if the map has no value of that name.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Map_getType(
    map: *const CMap,
    key: *const c_char,
    kind: *mut u32,
) -> bool {
    guarded!(false, {
        let Some(value) =
            (unsafe { map_and_key(map, key) }).and_then(|(map, key)| unsafe { map.value(key) })
        else {
            return false;
        };
        if !kind.is_null() {
            unsafe { *kind = kind_of(&value) };
        }
        true
    })
}

macro_rules! scalar_value {
    ($get:ident, $set:ident, $t:ty) => {
        #[unsafe(no_mangle)]
        pub unsafe extern "C" fn $get(
            map: *const CMap,
            key: *const c_char,
            value: *mut $t,
        ) -> bool {
            guarded!(false, {
                let found = unsafe { map_and_key(map, key) }
                    .and_then(|(map, key)| unsafe { map.value(key) })
                    .and_then(|value| <$t>::from_value(&value));
                match found {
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
        pub unsafe extern "C" fn $set(map: *mut CMap, key: *const c_char, value: $t) {
            guarded!((), {
                if let Some((map, key)) = unsafe { map_and_key(map, key) } {
                    unsafe { map.set(key, Some(Value::from(value))) }
                }
            })
        }
    };
}

scalar_value!(fjage_Map_getBool, fjage_Map_setBool, bool);
scalar_value!(fjage_Map_getInt, fjage_Map_setInt, i32);
scalar_value!(fjage_Map_getLong, fjage_Map_setLong, i64);
scalar_value!(fjage_Map_getDouble, fjage_Map_setDouble, f64);

unsafe fn give<T>(found: Option<(*const T, usize)>, count: *mut usize) -> *const T {
    let (ptr, length) = found.unwrap_or((std::ptr::null(), 0));
    if !count.is_null() {
        unsafe { *count = length };
    }
    ptr
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Map_getString(
    map: *const CMap,
    key: *const c_char,
) -> *const c_char {
    guarded!(std::ptr::null(), {
        let found = unsafe { map_and_key(map, key) }.and_then(|(map, key)| unsafe {
            map.direct::<c_char>(key, STRING).or_else(|| {
                map.cached(key, STRING, |value, keep| {
                    String::from_value(value).map(|s| (keep_string(keep, &s), 0))
                })
            })
        });
        unsafe { give(found, std::ptr::null_mut()) }
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Map_setString(
    map: *mut CMap,
    key: *const c_char,
    value: *const c_char,
) {
    guarded!((), {
        if let Some((map, key)) = unsafe { map_and_key(map, key) } {
            match unsafe { checked_text(value) } {
                Ok(value) => unsafe { map.set(key, value.map(Value::from)) },
                Err(_) => unsafe { map.refuse(key) },
            }
        }
    })
}

macro_rules! array_value {
    ($get:ident, $set:ident, $t:ty, $kind:expr) => {
        #[unsafe(no_mangle)]
        pub unsafe extern "C" fn $get(
            map: *const CMap,
            key: *const c_char,
            count: *mut usize,
        ) -> *const $t {
            guarded!(std::ptr::null(), {
                let found = unsafe { map_and_key(map, key) }.and_then(|(map, key)| unsafe {
                    map.direct::<$t>(key, $kind).or_else(|| {
                        map.cached(key, $kind, |value, keep| {
                            Vec::<$t>::from_value(value).map(|v| keep_array(keep, v))
                        })
                    })
                });
                unsafe { give(found, count) }
            })
        }

        #[unsafe(no_mangle)]
        pub unsafe extern "C" fn $set(
            map: *mut CMap,
            key: *const c_char,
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
                if let Some((map, key)) = unsafe { map_and_key(map, key) } {
                    unsafe { map.set(key, value) }
                }
            })
        }
    };
}

array_value!(fjage_Map_getBytes, fjage_Map_setBytes, u8, BYTE_ARRAY);
array_value!(fjage_Map_getInts, fjage_Map_setInts, i32, INT_ARRAY);
array_value!(fjage_Map_getLongs, fjage_Map_setLongs, i64, LONG_ARRAY);
macro_rules! parts_value {
    ($get:ident, $set:ident, $t:ty, $kind:expr) => {
        #[unsafe(no_mangle)]
        pub unsafe extern "C" fn $get(
            map: *const CMap,
            key: *const c_char,
            count: *mut usize,
        ) -> *const $t {
            guarded!(std::ptr::null(), {
                let found = unsafe { map_and_key(map, key) }.and_then(|(map, key)| unsafe {
                    map.direct::<$t>(key, $kind).or_else(|| {
                        map.cached(key, $kind, |value, keep| {
                            <$t>::parts(value).map(|(v, _)| keep_array(keep, v))
                        })
                    })
                });
                unsafe { give(found, count) }
            })
        }

        #[unsafe(no_mangle)]
        pub unsafe extern "C" fn $set(
            map: *mut CMap,
            key: *const c_char,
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
                if let Some((map, key)) = unsafe { map_and_key(map, key) } {
                    unsafe { map.set(key, value) }
                }
            })
        }
    };
}

parts_value!(fjage_Map_getFloats, fjage_Map_setFloats, f32, FLOAT_ARRAY);
parts_value!(
    fjage_Map_getDoubles,
    fjage_Map_setDoubles,
    f64,
    DOUBLE_ARRAY
);

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Map_isComplex(map: *const CMap, key: *const c_char) -> bool {
    guarded!(false, {
        unsafe { map_and_key(map, key) }
            .and_then(|(map, key)| unsafe { map.value(key) })
            .is_some_and(|value| {
                matches!(*value, Value::ComplexFloats(_) | Value::ComplexDoubles(_))
            })
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Map_setComplex(map: *mut CMap, key: *const c_char, complex: bool) {
    guarded!((), {
        let Some((map, key)) = (unsafe { map_and_key(map, key) }) else {
            return;
        };
        let changed = match unsafe { map.value(key) }.as_deref() {
            Some(value @ (Value::Floats(_) | Value::ComplexFloats(_))) => f32::parts(value)
                .map(|(parts, _)| f32::joined(whole_pairs(key, parts, complex), complex)),
            Some(value @ (Value::Doubles(_) | Value::ComplexDoubles(_))) => f64::parts(value)
                .map(|(parts, _)| f64::joined(whole_pairs(key, parts, complex), complex)),
            _ => None,
        };
        match changed {
            Some(value) => unsafe { map.set(key, Some(value)) },
            None => log::warn!("{key} is not an array of float or double, so it cannot be complex"),
        }
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Map_getStrings(
    map: *const CMap,
    key: *const c_char,
    count: *mut usize,
) -> *const *const c_char {
    guarded!(std::ptr::null(), {
        let found = unsafe { map_and_key(map, key) }.and_then(|(map, key)| unsafe {
            map.direct::<*const c_char>(key, STRING_LIST).or_else(|| {
                map.cached(key, STRING_LIST, |value, keep| {
                    let pointers: Vec<*const c_char> = Vec::<String>::from_value(value)?
                        .iter()
                        .map(|s| keep_string(keep, s))
                        .collect();
                    Some(keep_array(keep, pointers))
                })
            })
        });
        unsafe { give(found, count) }
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Map_setStrings(
    map: *mut CMap,
    key: *const c_char,
    values: *const *const c_char,
    count: usize,
) {
    guarded!((), {
        let Some((map, key)) = (unsafe { map_and_key(map, key) }) else {
            return;
        };
        if values.is_null() {
            return unsafe { map.set(key, None) };
        }
        let items: Result<Vec<String>, _> = unsafe { std::slice::from_raw_parts(values, count) }
            .iter()
            .map(|&p| unsafe { checked_text(p) }.map(|item| item.unwrap_or("").to_string()))
            .collect();
        match items {
            Ok(items) => unsafe { map.set(key, Some(Value::from(items))) },
            Err(_) => unsafe { map.refuse(key) },
        }
    })
}

/// An agent ID held under a name. In the fields of a received message, it is tied to the
/// gateway that the message came through. The caller releases it.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Map_getAgentID(
    map: *const CMap,
    key: *const c_char,
) -> *mut CAgentID {
    guarded!(std::ptr::null_mut(), {
        let found = unsafe { map_and_key(map, key) }.and_then(|(map, key)| {
            let value = unsafe { map.value(key) }?;
            match map.source {
                Source::Message(msg) => {
                    fjage::__private::agent_in(&unsafe { owner(msg) }?.generic, &value)
                }
                _ => AgentID::from_value(&value),
            }
        });
        found.map_or(std::ptr::null_mut(), CAgentID::handed)
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Map_setAgentID(
    map: *mut CMap,
    key: *const c_char,
    value: *const CAgentID,
) {
    guarded!((), {
        if let Some((map, key)) = unsafe { map_and_key(map, key) } {
            unsafe { map.set(key, value.as_ref().map(|agent| Value::from(&agent.aid))) }
        }
    })
}

/// A map held under a name. Borrowed, and a copy: changing it does not change this map.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Map_getMap(map: *const CMap, key: *const c_char) -> *const CMap {
    guarded!(std::ptr::null(), {
        let Some((map, key)) = (unsafe { map_and_key(map, key) }) else {
            return std::ptr::null();
        };
        if !map.maps.contains_key(key) {
            let Some(Value::Map(values)) = (unsafe { map.value(key) }).map(Cow::into_owned) else {
                return std::ptr::null();
            };
            map.maps
                .insert(key.to_string(), Box::new(CMap::new(Source::Values(values))));
        }
        map.maps
            .get(key)
            .map_or(std::ptr::null(), |held| &raw const **held)
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Map_setMap(map: *mut CMap, key: *const c_char, value: *const CMap) {
    guarded!((), {
        let held = unsafe { value.as_ref() };
        let value = held.map(|held| Value::Map(unsafe { held.values() }));
        if let Some((map, key)) = unsafe { map_and_key(map, key) } {
            match held.and_then(|held| unsafe { held.refused() }) {
                Some(_) => unsafe { map.refuse(key) },
                None => unsafe { map.set(key, value) },
            }
        }
    })
}

macro_rules! list_value {
    ($set:ident, $t:ty) => {
        /// Holds numbers as a list, which is sent as a plain JSON array and never packed.
        #[unsafe(no_mangle)]
        pub unsafe extern "C" fn $set(
            map: *mut CMap,
            key: *const c_char,
            values: *const $t,
            count: usize,
        ) {
            guarded!((), {
                let value = if values.is_null() {
                    None
                } else {
                    Some(plain_list(
                        unsafe { std::slice::from_raw_parts(values, count) }.to_vec(),
                    ))
                };
                if let Some((map, key)) = unsafe { map_and_key(map, key) } {
                    unsafe { map.set(key, value) }
                }
            })
        }
    };
}

list_value!(fjage_Map_setIntList_, i32);
list_value!(fjage_Map_setLongList_, i64);
list_value!(fjage_Map_setFloatList_, f32);
list_value!(fjage_Map_setDoubleList_, f64);
