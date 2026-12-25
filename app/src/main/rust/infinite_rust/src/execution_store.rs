use crate::ibuild::IrSlice;
use crate::{drop_raw_vec, slice_from_raw, vec_into_raw_parts, write_error, IrBytes, IrError, ParseError};
use std::ptr;

const CHECKPOINT_MAGIC: &[u8; 8] = b"ITBLDCP1";
const UNDO_MAGIC: &[u8; 8] = b"ITBUNDO1";
const MAX_COMMAND_COUNT: u64 = 33_554_432;
const MAX_COMMAND_BYTES: u32 = 4 * 1024 * 1024;
const MAX_BLOCKS_PER_SECOND: u32 = 200_000;
const MAX_WORLD_ID_BYTES: usize = 1024;
const ERROR_CODE: &str = "building_checkpoint_invalid";

fn invalid(msg: &str) -> ParseError {
    ParseError::new(ERROR_CODE, msg)
}

#[repr(C)]
pub struct IrExecCheckpoint {
    pub blocks_per_second: u32,
    pub confirmed: u64,
    pub commands_ptr: *mut IrBytes,
    pub commands_len: usize,
    pub commands_cap: usize,
}

#[repr(C)]
pub struct IrExecUndo {
    pub world_id: IrBytes,
    pub commands_ptr: *mut IrBytes,
    pub commands_len: usize,
    pub commands_cap: usize,
}

struct Cursor<'a> {
    data: &'a [u8],
    pos: usize,
}

impl<'a> Cursor<'a> {
    fn remaining(&self) -> usize {
        self.data.len() - self.pos
    }

    fn take(&mut self, n: usize) -> Result<&'a [u8], ParseError> {
        let end = self
            .pos
            .checked_add(n)
            .ok_or_else(|| invalid("建筑施工断点长度无效"))?;
        if end > self.data.len() {
            return Err(invalid("建筑施工断点长度无效"));
        }
        let s = &self.data[self.pos..end];
        self.pos = end;
        Ok(s)
    }

    fn u32(&mut self) -> Result<u32, ParseError> {
        let b = self.take(4)?;
        Ok(u32::from_le_bytes([b[0], b[1], b[2], b[3]]))
    }

    fn u64(&mut self) -> Result<u64, ParseError> {
        let b = self.take(8)?;
        Ok(u64::from_le_bytes([
            b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7],
        ]))
    }
}

fn read_commands(cur: &mut Cursor<'_>, count: u64) -> Result<Vec<Vec<u8>>, ParseError> {
    if count == 0 || count > MAX_COMMAND_COUNT || count > (cur.remaining() / 5) as u64 {
        return Err(invalid("建筑施工断点命令数量无效"));
    }
    let mut commands = Vec::with_capacity(count as usize);
    for _ in 0..count {
        let len = cur.u32()?;
        if len == 0 || len > MAX_COMMAND_BYTES {
            return Err(invalid("建筑施工命令长度无效"));
        }
        let bytes = cur.take(len as usize)?;
        if bytes.contains(&0) {
            return Err(invalid("建筑施工命令包含空字节"));
        }
        commands.push(bytes.to_vec());
    }
    if cur.remaining() != 0 {
        return Err(invalid("建筑施工断点包含多余数据"));
    }
    Ok(commands)
}

fn into_ir_bytes(commands: Vec<Vec<u8>>) -> (*mut IrBytes, usize, usize) {
    let raw: Vec<IrBytes> = commands.into_iter().map(IrBytes::from_vec).collect();
    vec_into_raw_parts(raw)
}

fn parse_checkpoint(payload: &[u8]) -> Result<IrExecCheckpoint, ParseError> {
    let mut cur = Cursor { data: payload, pos: 0 };
    if cur.take(8)? != CHECKPOINT_MAGIC {
        return Err(invalid("建筑施工断点版本无效"));
    }
    let rate = cur.u32()?;
    let confirmed = cur.u64()?;
    let count = cur.u64()?;
    if rate == 0 || rate > MAX_BLOCKS_PER_SECOND {
        return Err(invalid("建筑施工断点速度无效"));
    }
    if count == 0 || count > MAX_COMMAND_COUNT || confirmed >= count {
        return Err(invalid("建筑施工断点游标无效"));
    }
    if confirmed > usize::MAX as u64 {
        return Err(invalid("建筑施工断点游标超出平台范围"));
    }
    let commands = read_commands(&mut cur, count)?;
    let (commands_ptr, commands_len, commands_cap) = into_ir_bytes(commands);
    Ok(IrExecCheckpoint {
        blocks_per_second: rate,
        confirmed,
        commands_ptr,
        commands_len,
        commands_cap,
    })
}

fn write_checkpoint(
    rate: u32,
    confirmed: u64,
    commands: &[IrSlice],
) -> Result<Vec<u8>, ParseError> {
    if rate == 0 || rate > MAX_BLOCKS_PER_SECOND {
        return Err(invalid("建筑施工断点速度无效"));
    }
    if commands.is_empty()
        || (commands.len() as u64) > MAX_COMMAND_COUNT
        || confirmed >= commands.len() as u64
    {
        return Err(invalid("建筑施工断点游标无效"));
    }
    let mut out = Vec::with_capacity(28 + commands.len() * 24);
    out.extend_from_slice(CHECKPOINT_MAGIC);
    out.extend_from_slice(&rate.to_le_bytes());
    out.extend_from_slice(&confirmed.to_le_bytes());
    out.extend_from_slice(&(commands.len() as u64).to_le_bytes());
    for cmd in commands {
        let bytes = unsafe { cmd.as_bytes() };
        if bytes.is_empty() || bytes.len() > MAX_COMMAND_BYTES as usize || bytes.contains(&0) {
            return Err(invalid("不能保存无效建筑命令"));
        }
        out.extend_from_slice(&(bytes.len() as u32).to_le_bytes());
        out.extend_from_slice(bytes);
    }
    Ok(out)
}

fn parse_undo(payload: &[u8]) -> Result<IrExecUndo, ParseError> {
    let mut cur = Cursor { data: payload, pos: 0 };
    if cur.take(8)? != UNDO_MAGIC {
        return Err(invalid("建筑施工撤销版本无效"));
    }
    let world_len = cur.u32()? as usize;
    if world_len == 0 || world_len > MAX_WORLD_ID_BYTES {
        return Err(invalid("施工撤销世界标识无效"));
    }
    let world_bytes = cur.take(world_len)?;
    let count = cur.u64()?;
    let commands = read_commands(&mut cur, count)?;
    let (commands_ptr, commands_len, commands_cap) = into_ir_bytes(commands);
    Ok(IrExecUndo {
        world_id: IrBytes::from_vec(world_bytes.to_vec()),
        commands_ptr,
        commands_len,
        commands_cap,
    })
}

fn write_undo(world_id: &[u8], commands: &[IrSlice]) -> Result<Vec<u8>, ParseError> {
    if world_id.is_empty() || world_id.len() > MAX_WORLD_ID_BYTES {
        return Err(invalid("施工撤销世界标识无效"));
    }
    if commands.is_empty() || (commands.len() as u64) > MAX_COMMAND_COUNT {
        return Err(invalid("施工撤销命令数量无效"));
    }
    let mut out = Vec::with_capacity(20 + world_id.len() + commands.len() * 24);
    out.extend_from_slice(UNDO_MAGIC);
    out.extend_from_slice(&(world_id.len() as u32).to_le_bytes());
    out.extend_from_slice(world_id);
    out.extend_from_slice(&(commands.len() as u64).to_le_bytes());
    for cmd in commands {
        let bytes = unsafe { cmd.as_bytes() };
        if bytes.is_empty() || bytes.len() > MAX_COMMAND_BYTES as usize || bytes.contains(&0) {
            return Err(invalid("不能保存无效施工撤销命令"));
        }
        out.extend_from_slice(&(bytes.len() as u32).to_le_bytes());
        out.extend_from_slice(bytes);
    }
    Ok(out)
}

unsafe fn free_bytes_array(ptr_val: *mut IrBytes, len: usize, cap: usize) {
    if !ptr_val.is_null() {
        for item in std::slice::from_raw_parts_mut(ptr_val, len) {
            drop_raw_vec(item.ptr, item.len, item.cap);
        }
    }
    drop_raw_vec(ptr_val, len, cap);
}

#[no_mangle]
pub unsafe extern "C" fn ir_exec_parse_checkpoint(
    payload: *const u8,
    payload_len: usize,
    out: *mut IrExecCheckpoint,
    err_out: *mut IrError,
) -> bool {
    match parse_checkpoint(slice_from_raw(payload, payload_len)) {
        Ok(v) => {
            *out = v;
            true
        }
        Err(f) => {
            write_error(err_out, &f);
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_exec_checkpoint_free(checkpoint: *mut IrExecCheckpoint) {
    if checkpoint.is_null() {
        return;
    }
    let c = &mut *checkpoint;
    free_bytes_array(c.commands_ptr, c.commands_len, c.commands_cap);
    c.commands_ptr = ptr::null_mut();
    c.commands_len = 0;
    c.commands_cap = 0;
}

#[no_mangle]
pub unsafe extern "C" fn ir_exec_write_checkpoint(
    blocks_per_second: u32,
    confirmed: u64,
    commands_ptr: *const IrSlice,
    commands_len: usize,
    out: *mut IrBytes,
    err_out: *mut IrError,
) -> bool {
    let slice = if commands_len == 0 {
        &[]
    } else {
        std::slice::from_raw_parts(commands_ptr, commands_len)
    };
    match write_checkpoint(blocks_per_second, confirmed, slice) {
        Ok(b) => {
            *out = IrBytes::from_vec(b);
            true
        }
        Err(f) => {
            write_error(err_out, &f);
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_exec_parse_undo(
    payload: *const u8,
    payload_len: usize,
    out: *mut IrExecUndo,
    err_out: *mut IrError,
) -> bool {
    match parse_undo(slice_from_raw(payload, payload_len)) {
        Ok(v) => {
            *out = v;
            true
        }
        Err(f) => {
            write_error(err_out, &f);
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_exec_undo_free(undo: *mut IrExecUndo) {
    if undo.is_null() {
        return;
    }
    let u = &mut *undo;
    drop_raw_vec(u.world_id.ptr, u.world_id.len, u.world_id.cap);
    free_bytes_array(u.commands_ptr, u.commands_len, u.commands_cap);
    u.world_id = IrBytes::empty();
    u.commands_ptr = ptr::null_mut();
    u.commands_len = 0;
    u.commands_cap = 0;
}

#[no_mangle]
pub unsafe extern "C" fn ir_exec_write_undo(
    world_id: IrSlice,
    commands_ptr: *const IrSlice,
    commands_len: usize,
    out: *mut IrBytes,
    err_out: *mut IrError,
) -> bool {
    let slice = if commands_len == 0 {
        &[]
    } else {
        std::slice::from_raw_parts(commands_ptr, commands_len)
    };
    match write_undo(world_id.as_bytes(), slice) {
        Ok(b) => {
            *out = IrBytes::from_vec(b);
            true
        }
        Err(f) => {
            write_error(err_out, &f);
            false
        }
    }
}
