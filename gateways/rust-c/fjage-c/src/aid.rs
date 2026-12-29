use crate::gateway::{agent, argument, finish, invalid};
use crate::guarded;
use crate::memory::{Handed, hand_out, handed_array, handed_string, handed_strings};
use fjage::{AgentID, FromValue, Value};
use std::ffi::{CString, c_char, c_int};

pub struct CAgentID {
    pub(crate) aid: AgentID,
    name: CString,
}

impl CAgentID {
    pub(crate) fn new(aid: AgentID) -> CAgentID {
        let name = CString::new(aid.name()).unwrap_or_default();
        CAgentID { aid, name }
    }

    pub(crate) fn boxed(aid: AgentID) -> *mut CAgentID {
        Box::into_raw(Box::new(CAgentID::new(aid)))
    }

    pub(crate) fn handed(aid: AgentID) -> *mut CAgentID {
        hand_out(CAgentID::boxed(aid), Handed::AgentID)
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_AgentID_copy(aid: *const CAgentID) -> *mut CAgentID {
    guarded!(std::ptr::null_mut(), {
        match unsafe { aid.as_ref() } {
            Some(aid) => CAgentID::handed(aid.aid.clone()),
            None => std::ptr::null_mut(),
        }
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_AgentID_getName(aid: *const CAgentID) -> *const c_char {
    guarded!(std::ptr::null(), {
        unsafe { aid.as_ref() }.map_or(std::ptr::null(), |a| a.name.as_ptr())
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_AgentID_isTopic(aid: *const CAgentID) -> bool {
    guarded!(false, {
        unsafe { aid.as_ref() }.is_some_and(|a| a.aid.is_topic())
    })
}

// A parameter with no value gives `None`, which the caller sees as a call
// that returns nothing and reports no error.
unsafe fn get<T: FromValue>(
    aid: *const CAgentID,
    param: *const c_char,
    index: i32,
    err: *mut c_int,
) -> Option<T> {
    let value = (|| unsafe {
        agent(aid)?
            .aid
            .get_indexed::<Option<T>>(argument(param, "parameter name")?, index)
    })();
    unsafe { finish(err, "reading a parameter", None, value) }
}

// `Some` if the agent's answer contains the parameter, holding the value it
// reports, which is `None` if the parameter now has no value.
unsafe fn set<T: FromValue>(
    aid: *const CAgentID,
    param: *const c_char,
    index: i32,
    value: fjage::Result<Value>,
    err: *mut c_int,
) -> Option<Option<T>> {
    let actual = (|| unsafe {
        let actual =
            agent(aid)?
                .aid
                .set_indexed(argument(param, "parameter name")?, index, value?)?;
        let reported = Option::<T>::from_value(&actual)
            .ok_or_else(|| fjage::FjageError::Protocol(format!("the agent reports {actual:?}")))?;
        Ok(Some(reported))
    })();
    unsafe { finish(err, "setting a parameter", None, actual) }
}

macro_rules! scalar_parameter {
    ($get:ident, $set:ident, $t:ty) => {
        #[unsafe(no_mangle)]
        pub unsafe extern "C" fn $get(
            aid: *const CAgentID,
            param: *const c_char,
            index: i32,
            value: *mut $t,
            err: *mut c_int,
        ) -> bool {
            guarded!(false, {
                let Some(v) = (unsafe { get::<$t>(aid, param, index, err) }) else {
                    return false;
                };
                if !value.is_null() {
                    unsafe { *value = v };
                }
                true
            })
        }

        #[unsafe(no_mangle)]
        pub unsafe extern "C" fn $set(
            aid: *const CAgentID,
            param: *const c_char,
            index: i32,
            value: $t,
            actual: *mut $t,
            err: *mut c_int,
        ) -> bool {
            guarded!(false, {
                let Some(reported) =
                    (unsafe { set::<$t>(aid, param, index, Ok(Value::from(value)), err) })
                else {
                    return false;
                };
                if let (Some(v), false) = (reported, actual.is_null()) {
                    unsafe { *actual = v };
                }
                true
            })
        }
    };
}

scalar_parameter!(
    fjage_AgentID_getIndexedBool,
    fjage_AgentID_setIndexedBool,
    bool
);
scalar_parameter!(
    fjage_AgentID_getIndexedInt,
    fjage_AgentID_setIndexedInt,
    i32
);
scalar_parameter!(
    fjage_AgentID_getIndexedLong,
    fjage_AgentID_setIndexedLong,
    i64
);
scalar_parameter!(
    fjage_AgentID_getIndexedDouble,
    fjage_AgentID_setIndexedDouble,
    f64
);

macro_rules! array_parameter {
    ($get:ident, $set:ident, $t:ty) => {
        #[unsafe(no_mangle)]
        pub unsafe extern "C" fn $get(
            aid: *const CAgentID,
            param: *const c_char,
            index: i32,
            count: *mut usize,
            err: *mut c_int,
        ) -> *mut $t {
            guarded!(std::ptr::null_mut(), {
                if !count.is_null() {
                    unsafe { *count = 0 };
                }
                let Some(values) = (unsafe { get::<Vec<$t>>(aid, param, index, err) }) else {
                    return std::ptr::null_mut();
                };
                if !count.is_null() {
                    unsafe { *count = values.len() };
                }
                handed_array(&values)
            })
        }

        #[unsafe(no_mangle)]
        pub unsafe extern "C" fn $set(
            aid: *const CAgentID,
            param: *const c_char,
            index: i32,
            values: *const $t,
            count: usize,
            err: *mut c_int,
        ) -> bool {
            guarded!(false, {
                let value = if values.is_null() {
                    Err(invalid("values is NULL"))
                } else {
                    Ok(Value::from(
                        unsafe { std::slice::from_raw_parts(values, count) }.to_vec(),
                    ))
                };
                unsafe { set::<Value>(aid, param, index, value, err) }.is_some()
            })
        }
    };
}

array_parameter!(
    fjage_AgentID_getIndexedBytes,
    fjage_AgentID_setIndexedBytes,
    u8
);
array_parameter!(
    fjage_AgentID_getIndexedInts,
    fjage_AgentID_setIndexedInts,
    i32
);
array_parameter!(
    fjage_AgentID_getIndexedLongs,
    fjage_AgentID_setIndexedLongs,
    i64
);
array_parameter!(
    fjage_AgentID_getIndexedFloats,
    fjage_AgentID_setIndexedFloats,
    f32
);
array_parameter!(
    fjage_AgentID_getIndexedDoubles,
    fjage_AgentID_setIndexedDoubles,
    f64
);

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_AgentID_getIndexedString(
    aid: *const CAgentID,
    param: *const c_char,
    index: i32,
    err: *mut c_int,
) -> *mut c_char {
    guarded!(std::ptr::null_mut(), {
        match unsafe { get::<String>(aid, param, index, err) } {
            Some(value) => handed_string(&value),
            None => std::ptr::null_mut(),
        }
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_AgentID_setIndexedString(
    aid: *const CAgentID,
    param: *const c_char,
    index: i32,
    value: *const c_char,
    err: *mut c_int,
) -> bool {
    guarded!(false, {
        let value = unsafe { argument(value, "value") }.map(Value::from);
        unsafe { set::<Value>(aid, param, index, value, err) }.is_some()
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_AgentID_getIndexedStrings(
    aid: *const CAgentID,
    param: *const c_char,
    index: i32,
    count: *mut usize,
    err: *mut c_int,
) -> *mut *mut c_char {
    guarded!(std::ptr::null_mut(), {
        if !count.is_null() {
            unsafe { *count = 0 };
        }
        let Some(values) = (unsafe { get::<Vec<String>>(aid, param, index, err) }) else {
            return std::ptr::null_mut();
        };
        if !count.is_null() {
            unsafe { *count = values.len() };
        }
        handed_strings(&values)
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_AgentID_setIndexedStrings(
    aid: *const CAgentID,
    param: *const c_char,
    index: i32,
    values: *const *const c_char,
    count: usize,
    err: *mut c_int,
) -> bool {
    guarded!(false, {
        let value = if values.is_null() {
            Err(invalid("values is NULL"))
        } else {
            let pointers = unsafe { std::slice::from_raw_parts(values, count) };
            pointers
                .iter()
                .map(|&p| unsafe { argument(p, "a value") }.map(str::to_string))
                .collect::<fjage::Result<Vec<String>>>()
                .map(Value::from)
        };
        unsafe { set::<Value>(aid, param, index, value, err) }.is_some()
    })
}
