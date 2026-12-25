use std::collections::{BTreeMap, BTreeSet};

use crate::bdx::{
    err, validate_entity_nbt, IrBdxDoc, END_OPCODE, MAX_BLOCKS, MAX_BYTES, MAX_PALETTE_TEXT,
    MAX_STRINGS, MAX_TEXT,
};
use crate::ibuild::IrSlice;
use crate::{write_error, IrBytes, IrError, ParseError};

#[repr(C)]
pub struct IrBdxCommandView {
    pub mode: u16,
    pub tick_delay: i32,
    pub text: IrSlice,
    pub name: IrSlice,
    pub last_output: IrSlice,
    pub execute_first: bool,
    pub track_output: bool,
    pub conditional: bool,
    pub need_redstone: bool,
}

#[repr(C)]
pub struct IrBdxItemView {
    pub identifier: IrSlice,
    pub count: u8,
    pub slot: u8,
    pub aux: u16,
}

#[repr(C)]
pub struct IrBdxBlockView {
    pub position: [i32; 3],
    pub identifier: IrSlice,
    pub states: IrSlice,
    pub aux: u16,
    pub has_command: bool,
    pub command: IrBdxCommandView,
    pub items_ptr: *const IrBdxItemView,
    pub items_len: usize,
    pub entity_nbt: IrSlice,
}

#[repr(C)]
pub struct IrBdxDocView {
    pub author: IrSlice,
    pub blocks_ptr: *const IrBdxBlockView,
    pub blocks_len: usize,
}

fn write_cstring(out: &mut Vec<u8>, value: &[u8], limit: usize) -> Result<(), ParseError> {
    if value.len() > limit || value.contains(&0) {
        return Err(err("BDX string is invalid"));
    }
    out.extend_from_slice(value);
    out.push(0);
    Ok(())
}

unsafe fn write_bdx_stream(view: &IrBdxDocView) -> Result<Vec<u8>, ParseError> {
    if view.blocks_len == 0 || view.blocks_len > MAX_BLOCKS {
        return Err(err("BDX block count is invalid"));
    }
    let blocks = std::slice::from_raw_parts(view.blocks_ptr, view.blocks_len);
    let mut out = Vec::with_capacity(blocks.len() * 16 + 64);
    out.extend_from_slice(b"BDX\0");
    write_cstring(&mut out, view.author.as_bytes(), MAX_TEXT)?;
    let mut pool_map: BTreeMap<Vec<u8>, u16> = BTreeMap::new();
    let mut intern = |out: &mut Vec<u8>, text: &[u8]| -> Result<u16, ParseError> {
        if let Some(&id) = pool_map.get(text) {
            return Ok(id);
        }
        if pool_map.len() == MAX_STRINGS {
            return Err(err("BDX string pool exceeds its limit"));
        }
        let id = pool_map.len() as u16;
        out.push(1);
        write_cstring(out, text, MAX_PALETTE_TEXT)?;
        pool_map.insert(text.to_vec(), id);
        Ok(id)
    };

    let mut previous = [0i32; 3];
    let mut seen = BTreeSet::new();
    for blk in blocks {
        if !seen.insert(blk.position) {
            return Err(err("BDX writer requires unique block positions"));
        }
        let norm_id = normalize_identifier(blk.identifier.as_bytes())?;
        let name_idx = intern(&mut out, &norm_id)?;
        for axis in 0..3 {
            let delta = (blk.position[axis] as i64) - (previous[axis] as i64);
            if !(i32::MIN as i64..=i32::MAX as i64).contains(&delta) {
                return Err(err("BDX coordinate delta overflows"));
            }
            if delta == 0 {
                continue;
            }
            out.push((21 + axis * 2) as u8);
            out.extend_from_slice(&(delta as i32 as u32).to_be_bytes());
        }
        previous = blk.position;
        let states = blk.states.as_bytes();
        let entity = blk.entity_nbt.as_bytes();
        if (!entity.is_empty() && (blk.items_len > 0 || blk.aux != 0)) || (!states.is_empty() && blk.aux != 0) {
            return Err(err("BDX record combines mutually exclusive state encodings"));
        }
        if !entity.is_empty() {
            validate_entity_nbt(entity)?;
            let st_idx = intern(&mut out, states)?;
            out.push(41);
            out.extend_from_slice(&name_idx.to_be_bytes());
            out.extend_from_slice(&st_idx.to_be_bytes());
            out.extend_from_slice(&st_idx.to_be_bytes());
            out.extend_from_slice(entity);
        } else if blk.items_len > 0 {
            if !states.is_empty() {
                return Err(err("BDX compact containers require legacy aux"));
            }
            if blk.items_len > u8::MAX as usize {
                return Err(err("BDX container exceeds its slot limit"));
            }
            out.push(40);
            out.extend_from_slice(&name_idx.to_be_bytes());
            out.extend_from_slice(&blk.aux.to_be_bytes());
            out.push(blk.items_len as u8);
            let items = std::slice::from_raw_parts(blk.items_ptr, blk.items_len);
            for item in items {
                write_cstring(&mut out, item.identifier.as_bytes(), MAX_PALETTE_TEXT)?;
                out.push(item.count);
                out.extend_from_slice(&item.aux.to_be_bytes());
                out.push(item.slot);
            }
        } else if !states.is_empty() {
            out.push(13);
            out.extend_from_slice(&name_idx.to_be_bytes());
            write_cstring(&mut out, states, MAX_PALETTE_TEXT)?;
        } else {
            out.push(7);
            out.extend_from_slice(&name_idx.to_be_bytes());
            out.extend_from_slice(&blk.aux.to_be_bytes());
        }
        if blk.has_command {
            let c = &blk.command;
            if c.mode > 2 {
                return Err(err("BDX command mode is invalid"));
            }
            out.push(26);
            out.extend_from_slice(&(c.mode as u32).to_be_bytes());
            write_cstring(&mut out, c.text.as_bytes(), MAX_TEXT)?;
            write_cstring(&mut out, c.name.as_bytes(), MAX_TEXT)?;
            write_cstring(&mut out, c.last_output.as_bytes(), MAX_TEXT)?;
            out.extend_from_slice(&(c.tick_delay as u32).to_be_bytes());
            out.push(c.execute_first as u8);
            out.push(c.track_output as u8);
            out.push(c.conditional as u8);
            out.push(c.need_redstone as u8);
        }
        if out.len() > MAX_BYTES {
            return Err(err("BDX stream exceeds its size limit"));
        }
    }
    out.push(END_OPCODE);
    Ok(out)
}

pub(crate) fn normalize_identifier(source: &[u8]) -> Result<Vec<u8>, ParseError> {
    if source.is_empty() || source.len() > 128 {
        return Err(err("BDX block identifier is invalid"));
    }
    let sep = source.iter().position(|&b| b == b':');
    let mut result = Vec::with_capacity(source.len() + 16);
    if sep.is_none() {
        result.extend_from_slice(b"minecraft:");
    }
    let mut leaf = sep.is_none();
    for (i, &ch) in source.iter().enumerate() {
        if ch == b':' {
            if leaf || i == 0 || i + 1 == source.len() {
                return Err(err("BDX namespace is invalid"));
            }
            leaf = true;
            result.push(b':');
        } else if ch.is_ascii_uppercase() {
            let lower_before = i > 0 && (source[i - 1].is_ascii_lowercase() || source[i - 1].is_ascii_digit());
            let acronym = i > 0
                && source[i - 1].is_ascii_uppercase()
                && i + 1 < source.len()
                && source[i + 1].is_ascii_lowercase();
            if leaf && (lower_before || acronym) {
                result.push(b'_');
            }
            result.push(ch.to_ascii_lowercase());
        } else if ch.is_ascii_lowercase() || ch.is_ascii_digit() || ch == b'_' || ch == b'-' || (!leaf && ch == b'.') {
            result.push(ch);
        } else {
            return Err(err("BDX block identifier is invalid"));
        }
    }
    if result.as_slice() == b"minecraft:glowingobsidian" {
        return Ok(b"minecraft:glowing_obsidian".to_vec());
    }
    if result.as_slice() == b"minecraft:netherreactor" {
        return Ok(b"minecraft:nether_reactor".to_vec());
    }
    Ok(result)
}

#[no_mangle]
pub unsafe extern "C" fn ir_bdx_free(doc: *mut IrBdxDoc) {
    if doc.is_null() {
        return;
    }
    let d = &mut *doc;
    crate::ir_bytes_free(std::mem::replace(&mut d.author, IrBytes::empty()));
    if !d.blocks_ptr.is_null() && d.blocks_cap > 0 {
        for b in Vec::from_raw_parts(d.blocks_ptr, d.blocks_len, d.blocks_cap) {
            crate::ir_bytes_free(b.identifier);
            crate::ir_bytes_free(b.states);
            crate::ir_bytes_free(b.command.text);
            crate::ir_bytes_free(b.command.name);
            crate::ir_bytes_free(b.command.last_output);
            if !b.items_ptr.is_null() && b.items_cap > 0 {
                for item in Vec::from_raw_parts(b.items_ptr, b.items_len, b.items_cap) {
                    crate::ir_bytes_free(item.identifier);
                }
            }
            crate::ir_bytes_free(b.entity_nbt);
        }
    }
    *d = std::mem::zeroed();
}

#[no_mangle]
pub unsafe extern "C" fn ir_bdx_write(
    view: *const IrBdxDocView,
    out: *mut IrBytes,
    err_out: *mut IrError,
) -> bool {
    match write_bdx_stream(&*view) {
        Ok(bytes) => {
            *out = IrBytes::from_vec(bytes);
            true
        }
        Err(f) => {
            write_error(err_out, &f);
            false
        }
    }
}
