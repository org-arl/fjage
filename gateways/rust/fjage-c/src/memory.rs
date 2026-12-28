//! Memory handed to C is taken from the C allocator, so that `fjage_free()`
//! can release it without knowing its size.

use std::ffi::{c_char, c_void};

unsafe extern "C" {
    fn malloc(size: usize) -> *mut c_void;
    fn free(ptr: *mut c_void);
}

pub(crate) fn c_array<T: Copy>(items: &[T]) -> *mut T {
    let bytes = std::mem::size_of_val(items);
    let ptr = unsafe { malloc(bytes.max(1)) } as *mut T;
    if !ptr.is_null() {
        unsafe { std::ptr::copy_nonoverlapping(items.as_ptr(), ptr, items.len()) };
    }
    ptr
}

/// Text up to its first zero byte, since C text cannot hold one.
pub(crate) fn c_string(text: &str) -> *mut c_char {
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

pub(crate) fn c_strings(items: &[String]) -> *mut *mut c_char {
    let pointers: Vec<*mut c_char> = items.iter().map(|s| c_string(s)).collect();
    c_array(&pointers)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_free(ptr: *mut c_void) {
    unsafe { free(ptr) };
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_freeStrings(strings: *mut *mut c_char, count: usize) {
    if strings.is_null() {
        return;
    }
    for i in 0..count {
        unsafe { free(*strings.add(i) as *mut c_void) };
    }
    unsafe { free(strings as *mut c_void) };
}
