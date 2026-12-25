use std::ptr;

pub mod atlas_notes;
pub mod atlas_storage;
pub mod bdx;
mod bdx_write;
pub mod bedrock_packets;
mod big_endian_nbt;
pub mod building_rpc;
pub mod cbs_codec;
pub mod execution_store;
pub mod http_wire;
pub mod ibuild;
mod ibuild_write;
pub mod infinity;
pub mod inventory_wire;
pub mod inventory_window;
pub mod litematic;
pub mod midi;
mod midi_timeline;
pub mod pixel_art;
pub mod raw_nbt;
mod raw_nbt_json;
pub mod schematic;
mod schematic_write;
pub mod websocket_frame;
pub mod zip_archive;

#[repr(C)]
pub struct IrError {
    pub code: [u8; 64],
    pub message: [u8; 256],
}

#[repr(C)]
pub struct IrBytes {
    pub ptr: *mut u8,
    pub len: usize,
    pub cap: usize,
}

impl IrBytes {
    pub fn empty() -> Self {
        Self {
            ptr: ptr::null_mut(),
            len: 0,
            cap: 0,
        }
    }

    pub fn from_vec(mut data: Vec<u8>) -> Self {
        let out = Self {
            ptr: data.as_mut_ptr(),
            len: data.len(),
            cap: data.capacity(),
        };
        std::mem::forget(data);
        out
    }

    pub fn from_string(text: String) -> Self {
        Self::from_vec(text.into_bytes())
    }
}

#[derive(Debug)]
pub(crate) struct ParseError {
    pub code: &'static str,
    pub message: String,
}

impl ParseError {
    pub fn new(code: &'static str, message: impl Into<String>) -> Self {
        Self {
            code,
            message: message.into(),
        }
    }
}

pub(crate) fn write_error(dst: *mut IrError, err: &ParseError) {
    if dst.is_null() {
        return;
    }
    let target = unsafe { &mut *dst };
    copy_cstr(&mut target.code, err.code.as_bytes());
    copy_cstr(&mut target.message, err.message.as_bytes());
}

fn copy_cstr(dst: &mut [u8], src: &[u8]) {
    dst.fill(0);
    if dst.is_empty() {
        return;
    }
    let max_copy = dst.len() - 1;
    let mut n = src.len().min(max_copy);
    // Avoid splitting a multi-byte UTF-8 character at the boundary.
    while n > 0 && std::str::from_utf8(&src[..n]).is_err() {
        n -= 1;
    }
    dst[..n].copy_from_slice(&src[..n]);
}

pub(crate) unsafe fn slice_from_raw<'a>(ptr: *const u8, len: usize) -> &'a [u8] {
    if len == 0 {
        &[]
    } else {
        std::slice::from_raw_parts(ptr, len)
    }
}

pub(crate) fn vec_into_raw_parts<T>(mut v: Vec<T>) -> (*mut T, usize, usize) {
    let parts = (v.as_mut_ptr(), v.len(), v.capacity());
    std::mem::forget(v);
    parts
}

pub(crate) unsafe fn drop_raw_vec<T>(ptr: *mut T, len: usize, cap: usize) {
    if !ptr.is_null() && cap > 0 {
        drop(Vec::from_raw_parts(ptr, len, cap));
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_bytes_free(bytes: IrBytes) {
    drop_raw_vec(bytes.ptr, bytes.len, bytes.cap);
}
