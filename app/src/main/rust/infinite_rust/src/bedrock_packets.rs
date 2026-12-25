use std::collections::HashSet;

use crate::{slice_from_raw, vec_into_raw_parts, write_error, IrBytes, IrError, ParseError};

const MAX_REGISTRY_BYTES: usize = 64 * 1024 * 1024;
const MAX_REGISTRY_ITEMS: u32 = 65_536;
const MAX_NAME_BYTES: usize = 256;
const MAX_COMPOUND_NODES: usize = 262_144;
const MAX_STRING_BYTES: usize = 16 * 1024 * 1024;
const MAX_NBT_DEPTH: usize = 64;

const MAP_DECORATION: u32 = 0x04;
const MAP_CREATION: u32 = 0x08;
const MAP_TEXTURE: u32 = 0x02;
const MAP_SUPPORTED_FLAGS: u32 = 0x0f;
const MAX_MAP_BODY: usize = 512 * 1024;
const MAX_MAP_ENTRIES: u32 = 1024;
const MAX_MAP_TEXT: u32 = 4096;
const MAP_SIDE: u64 = 128;
const WORLD_LIMIT: i64 = 30_000_000;
const BASE_RADIUS: i32 = 64;
const MAX_SCALE: i32 = 4;
const OBJECTIVE_KINDS: [i32; 10] = [14, 15, 17, 18, 19, 20, 21, 22, 23, 24];

#[repr(C)]
pub struct IrItemRegistryEntry {
    pub numeric_id: i16,
    pub identifier: IrBytes,
}

#[repr(C)]
pub struct IrItemRegistry {
    pub entries_ptr: *mut IrItemRegistryEntry,
    pub entries_len: usize,
    pub entries_cap: usize,
}

#[repr(C)]
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub struct IrMapObjective {
    pub x: i32,
    pub z: i32,
    pub dimension: i32,
    pub radius: i32,
    pub kind: i32,
}

#[repr(C)]
pub struct IrMapUpdate {
    pub has_update: bool,
    pub id: i64,
    pub objectives_ptr: *mut IrMapObjective,
    pub objectives_len: usize,
    pub objectives_cap: usize,
}

struct Wire<'a> {
    bytes: &'a [u8],
    code: &'static str,
    msg: &'static str,
}

impl<'a> Wire<'a> {
    fn new(bytes: &'a [u8], code: &'static str, msg: &'static str) -> Self {
        Self { bytes, code, msg }
    }

    fn err(&self) -> ParseError {
        ParseError::new(self.code, self.msg)
    }

    fn is_empty(&self) -> bool {
        self.bytes.is_empty()
    }

    fn take(&mut self, count: usize) -> Result<&'a [u8], ParseError> {
        let Some((head, tail)) = self.bytes.split_at_checked(count) else {
            return Err(self.err());
        };
        self.bytes = tail;
        Ok(head)
    }

    fn byte(&mut self) -> Result<u8, ParseError> {
        Ok(self.take(1)?[0])
    }

    fn le_u16(&mut self) -> Result<u16, ParseError> {
        let b = self.take(2)?;
        Ok(u16::from_le_bytes([b[0], b[1]]))
    }

    fn le_u32(&mut self) -> Result<u32, ParseError> {
        let b = self.take(4)?;
        Ok(u32::from_le_bytes([b[0], b[1], b[2], b[3]]))
    }

    fn varint(&mut self, width: u32) -> Result<u64, ParseError> {
        let mut value = 0u64;
        let mut shift = 0u32;
        while shift < width {
            let group = self.byte()?;
            let part = (group & 0x7f) as u64;
            if width - shift < 7 && part >= (1u64 << (width - shift)) {
                return Err(self.err());
            }
            value |= part << shift;
            if (group & 0x80) == 0 {
                return Ok(value);
            }
            shift += 7;
        }
        Err(self.err())
    }

    fn var_u32(&mut self) -> Result<u32, ParseError> {
        Ok(self.varint(32)? as u32)
    }

    fn zigzag32(&mut self) -> Result<i32, ParseError> {
        let v = self.var_u32()?;
        let mag = (v >> 1) as i32;
        Ok(if (v & 1) != 0 { -1 - mag } else { mag })
    }

    fn zigzag64(&mut self) -> Result<i64, ParseError> {
        let v = self.varint(64)?;
        let mag = (v >> 1) as i64;
        Ok(if (v & 1) != 0 { -1 - mag } else { mag })
    }

    fn text(&mut self, limit: usize) -> Result<&'a [u8], ParseError> {
        let len = self.var_u32()? as usize;
        if len > limit {
            return Err(self.err());
        }
        self.take(len)
    }
}

fn canonical_identifier(name: &[u8], max_bytes: usize) -> bool {
    if name.is_empty() || name.len() > max_bytes {
        return false;
    }
    let Some(sep) = name.iter().position(|&b| b == b':') else {
        return false;
    };
    if sep == 0 || sep + 1 == name.len() {
        return false;
    }
    for (idx, &ch) in name.iter().enumerate() {
        if matches!(ch, b'a'..=b'z' | b'0'..=b'9' | b'_' | b'-' | b'.') {
            continue;
        }
        if idx == sep && ch == b':' {
            continue;
        }
        if idx > sep && ch == b'/' {
            continue;
        }
        return false;
    }
    true
}

fn skip_varint_nbt(wire: &mut Wire<'_>, tag_type: u8, depth: usize, nodes: &mut usize) -> Result<(), ParseError> {
    *nodes = nodes.checked_add(1).ok_or_else(|| wire.err())?;
    if *nodes > MAX_COMPOUND_NODES || depth > MAX_NBT_DEPTH {
        return Err(wire.err());
    }
    match tag_type {
        1 => { wire.take(1)?; Ok(()) }
        2 => { wire.take(2)?; Ok(()) }
        3 => { wire.var_u32()?; Ok(()) }
        4 => { wire.varint(64)?; Ok(()) }
        5 => { wire.take(4)?; Ok(()) }
        6 => { wire.take(8)?; Ok(()) }
        7 => {
            let len = wire.zigzag32()?;
            if len < 0 {
                return Err(wire.err());
            }
            wire.take(len as usize)?;
            Ok(())
        }
        8 => { wire.text(MAX_STRING_BYTES)?; Ok(()) }
        9 | 11 | 12 => {
            let elem = match tag_type {
                9 => wire.byte()?,
                12 => 4,
                _ => 3,
            };
            let len = wire.zigzag32()?;
            if elem > 12 || len < 0 || (len as usize) > MAX_COMPOUND_NODES - *nodes {
                return Err(wire.err());
            }
            for _ in 0..len {
                skip_varint_nbt(wire, elem, depth + 1, nodes)?;
            }
            Ok(())
        }
        10 => {
            loop {
                let child = wire.byte()?;
                if child == 0 {
                    return Ok(());
                }
                wire.text(MAX_STRING_BYTES)?;
                skip_varint_nbt(wire, child, depth + 1, nodes)?;
            }
        }
        _ => Err(wire.err()),
    }
}

pub(crate) fn parse_item_registry(body: &[u8]) -> Result<Vec<(i16, Vec<u8>)>, ParseError> {
    let mut wire = Wire::new(body, "inventory_wire", "原生物品序列化格式已变化");
    if body.len() > MAX_REGISTRY_BYTES {
        return Err(wire.err());
    }
    let count = wire.var_u32()?;
    if count > MAX_REGISTRY_ITEMS {
        return Err(wire.err());
    }
    let mut seen_ids = HashSet::with_capacity(count as usize);
    let mut entries = Vec::with_capacity(count as usize);
    for _ in 0..count {
        let id = wire.text(MAX_NAME_BYTES)?;
        let number = wire.le_u16()? as i16;
        let components = wire.byte()?;
        let version = wire.zigzag32()?;
        if components > 1 || !(0..=2).contains(&version) || wire.byte()? != 10 {
            return Err(wire.err());
        }
        wire.text(MAX_STRING_BYTES)?;
        let mut nodes = 0usize;
        skip_varint_nbt(&mut wire, 10, 0, &mut nodes)?;
        if !canonical_identifier(id, MAX_NAME_BYTES) {
            continue;
        }
        if !seen_ids.insert(number) {
            return Err(wire.err());
        }
        entries.push((number, id.to_vec()));
    }
    if !wire.is_empty() {
        return Err(wire.err());
    }
    Ok(entries)
}

fn map_coordinate(wire: &mut Wire<'_>) -> Result<i32, ParseError> {
    let v = wire.zigzag32()? as i64;
    if !(-WORLD_LIMIT..=WORLD_LIMIT).contains(&v) {
        return Err(wire.err());
    }
    Ok(v as i32)
}

fn map_count(wire: &mut Wire<'_>) -> Result<u32, ParseError> {
    let n = wire.var_u32()?;
    if n > MAX_MAP_ENTRIES {
        return Err(wire.err());
    }
    Ok(n)
}

fn skip_map_texture(wire: &mut Wire<'_>) -> Result<(), ParseError> {
    let width = map_coordinate(wire)? as i64;
    let height = map_coordinate(wire)? as i64;
    let left = map_coordinate(wire)? as i64;
    let top = map_coordinate(wire)? as i64;
    if width < 1 || height < 1 || left < 0 || top < 0 {
        return Err(wire.err());
    }
    let right = (left as u64).checked_add(width as u64).ok_or_else(|| wire.err())?;
    let bottom = (top as u64).checked_add(height as u64).ok_or_else(|| wire.err())?;
    if right > MAP_SIDE || bottom > MAP_SIDE {
        return Err(wire.err());
    }
    if wire.byte()? != 0 {
        return Ok(());
    }
    let encoding = wire.byte()?;
    let pixels = wire.var_u32()? as u64;
    let expected = (width as u64).checked_mul(height as u64).ok_or_else(|| wire.err())?;
    if pixels != expected || !(1..=3).contains(&encoding) {
        return Err(wire.err());
    }
    if encoding == 3 {
        let byte_count = (pixels as usize).checked_mul(4).ok_or_else(|| wire.err())?;
        wire.take(byte_count)?;
        return Ok(());
    }
    let index_bytes = encoding as usize;
    let index_total = (pixels as usize).checked_mul(index_bytes).ok_or_else(|| wire.err())?;
    wire.take(index_total)?;
    let colors = wire.var_u32()? as usize;
    let palette_size = 1usize << (index_bytes * 8);
    if colors > palette_size {
        return Err(wire.err());
    }
    let palette_bytes = colors.checked_mul(4 + index_bytes).ok_or_else(|| wire.err())?;
    wire.take(palette_bytes)?;
    Ok(())
}

pub(crate) fn parse_map_packet(body: &[u8]) -> Result<Option<(i64, Vec<IrMapObjective>)>, ParseError> {
    let mut wire = Wire::new(body, "atlas_map_invalid", "探索地图数据格式错误");
    if body.len() > MAX_MAP_BODY {
        return Err(wire.err());
    }
    let id = wire.zigzag64()?;
    let flags = wire.var_u32()?;
    if (flags & !MAP_SUPPORTED_FLAGS) != 0 {
        return Err(wire.err());
    }
    if (flags & MAP_DECORATION) == 0 {
        return Ok(None);
    }
    let dimension = wire.byte()? as i32;
    let locked = wire.byte()?;
    let x = map_coordinate(&mut wire)?;
    let _y = map_coordinate(&mut wire)?;
    let z = map_coordinate(&mut wire)?;
    if dimension > 2 || locked > 1 || id == -1 {
        return Err(wire.err());
    }
    if (flags & MAP_CREATION) != 0 {
        let included = map_count(&mut wire)?;
        for _ in 0..included {
            wire.varint(64)?;
        }
    }
    let scale = wire.byte()? as i32;
    if scale > MAX_SCALE {
        return Err(wire.err());
    }
    let tracked = map_count(&mut wire)?;
    for _ in 0..tracked {
        match wire.le_u32()? {
            0 => { wire.varint(64)?; }
            1 => {
                wire.var_u32()?;
                wire.var_u32()?;
                wire.var_u32()?;
            }
            2 => {}
            _ => return Err(wire.err()),
        }
    }
    let entries = map_count(&mut wire)?;
    let mut kinds_mask = 0u32;
    for _ in 0..entries {
        let kind = wire.byte()? as i32;
        wire.take(3)?;
        let text_len = wire.var_u32()?;
        if text_len > MAX_MAP_TEXT {
            return Err(wire.err());
        }
        wire.take(text_len as usize)?;
        wire.var_u32()?;
        if OBJECTIVE_KINDS.contains(&kind) {
            kinds_mask |= 1u32 << (kind as u32);
        }
    }
    if (flags & MAP_TEXTURE) != 0 {
        skip_map_texture(&mut wire)?;
    }
    if !wire.is_empty() {
        return Err(wire.err());
    }
    let radius = BASE_RADIUS << scale;
    let mut objectives = Vec::new();
    for &kind in &OBJECTIVE_KINDS {
        if (kinds_mask & (1u32 << (kind as u32))) != 0 {
            objectives.push(IrMapObjective { x, z, dimension, radius, kind });
        }
    }
    Ok(Some((id, objectives)))
}

#[no_mangle]
pub unsafe extern "C" fn ir_bedrock_parse_item_registry(
    body: *const u8,
    body_len: usize,
    out: *mut IrItemRegistry,
    err: *mut IrError,
) -> bool {
    match parse_item_registry(slice_from_raw(body, body_len)) {
        Ok(items) => {
            let raw: Vec<IrItemRegistryEntry> = items
                .into_iter()
                .map(|(numeric_id, id)| IrItemRegistryEntry {
                    numeric_id,
                    identifier: IrBytes::from_vec(id),
                })
                .collect();
            let (entries_ptr, entries_len, entries_cap) = vec_into_raw_parts(raw);
            *out = IrItemRegistry { entries_ptr, entries_len, entries_cap };
            true
        }
        Err(f) => {
            write_error(err, &f);
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_bedrock_item_registry_free(reg: *mut IrItemRegistry) {
    if reg.is_null() {
        return;
    }
    let r = &mut *reg;
    if !r.entries_ptr.is_null() && r.entries_cap > 0 {
        for item in Vec::from_raw_parts(r.entries_ptr, r.entries_len, r.entries_cap) {
            crate::ir_bytes_free(item.identifier);
        }
        r.entries_ptr = std::ptr::null_mut();
        r.entries_len = 0;
        r.entries_cap = 0;
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_bedrock_parse_map_packet(
    body: *const u8,
    body_len: usize,
    out: *mut IrMapUpdate,
    err: *mut IrError,
) -> bool {
    match parse_map_packet(slice_from_raw(body, body_len)) {
        Ok(Some((id, objs))) => {
            let (objectives_ptr, objectives_len, objectives_cap) = vec_into_raw_parts(objs);
            *out = IrMapUpdate {
                has_update: true,
                id,
                objectives_ptr,
                objectives_len,
                objectives_cap,
            };
            true
        }
        Ok(None) => {
            *out = IrMapUpdate {
                has_update: false,
                id: 0,
                objectives_ptr: std::ptr::null_mut(),
                objectives_len: 0,
                objectives_cap: 0,
            };
            true
        }
        Err(f) => {
            write_error(err, &f);
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_bedrock_map_update_free(update: *mut IrMapUpdate) {
    if update.is_null() {
        return;
    }
    let u = &mut *update;
    crate::drop_raw_vec(u.objectives_ptr, u.objectives_len, u.objectives_cap);
    u.objectives_ptr = std::ptr::null_mut();
    u.objectives_len = 0;
    u.objectives_cap = 0;
}
