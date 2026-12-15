//! C ABI. See include/rusty_office.h for ownership and thread requirements.
use crate::{
    Error, Result, Session,
    protocol::{active, file_command},
};
use std::panic::{AssertUnwindSafe, catch_unwind};

pub struct Handle {
    session: Option<Session>,
    response: Vec<u8>,
}
impl Handle {
    fn call(&mut self, operation: u32, data: &[u8]) -> Result<Vec<u8>> {
        match operation {
            1 => {
                self.session = Some(Session::from_bytes(data)?);
                Ok(Vec::new())
            }
            2 => active(&mut self.session)?.request(data),
            3 => active(&mut self.session)?.export(serde_json::from_slice(data)?),
            4 => Ok(serde_json::to_vec(&file_command(
                &mut self.session,
                serde_json::from_slice(data)?,
            )?)?),
            _ => Err(crate::invalid("unknown operation")),
        }
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn ro_create_v1() -> *mut Handle {
    Box::into_raw(Box::new(Handle {
        session: None,
        response: Vec::new(),
    }))
}

/// # Safety
/// `ptr` must be a live, exclusively borrowed handle. The length bytes of
/// `data` must be readable for this call and disjoint from the handle.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ro_call_v1(
    ptr: *mut Handle,
    operation: u32,
    data: *const u8,
    len: usize,
) -> i32 {
    if ptr.is_null() || data.is_null() || len > isize::MAX as usize {
        return -1;
    }
    // SAFETY: required by the ABI contract above.
    let (handle, data) = unsafe { (&mut *ptr, std::slice::from_raw_parts(data, len)) };
    match catch_unwind(AssertUnwindSafe(|| handle.call(operation, data))) {
        Ok(Ok(bytes)) => {
            handle.response = bytes;
            0
        }
        Ok(Err(err)) => {
            handle.response = err.to_string().into_bytes();
            if matches!(err, Error::Conflict) { 2 } else { 1 }
        }
        Err(_) => {
            handle.response = b"document engine panicked".to_vec();
            3
        }
    }
}

/// # Safety
/// A live handle and a writable length pointer are required. The returned
/// bytes are owned by the handle until the next call or destruction.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ro_output_v1(ptr: *const Handle, len: *mut usize) -> *const u8 {
    if ptr.is_null() || len.is_null() {
        return std::ptr::null();
    }
    // SAFETY: required by the ABI contract above.
    unsafe {
        let output = &(*ptr).response;
        *len = output.len();
        output.as_ptr()
    }
}

/// # Safety
/// Pass null or the pointer returned by ro_create_v1 exactly once.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ro_destroy_v1(ptr: *mut Handle) {
    if !ptr.is_null() {
        // SAFETY: ownership of the original allocation returns to Rust here.
        drop(unsafe { Box::from_raw(ptr) });
    }
}
