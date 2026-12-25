use std::collections::HashSet;

use crate::big_endian_nbt::{Field, NbtInput, Tag};
use crate::{drop_raw_vec, slice_from_raw, vec_into_raw_parts, write_error, IrBytes, IrError, ParseError};

pub(crate) const CODE: &str = "schematic_file";
pub(crate) const DIMS: [&[u8]; 3] = [b"Width", b"Height", b"Length"];
pub(crate) const WE_OFFSET: [&[u8]; 3] = [b"WEOffsetX", b"WEOffsetY", b"WEOffsetZ"];
pub(crate) const STORAGE_KEYS: [&[u8]; 10] = [
    b"Version", b"DataVersion", b"Offset", b"PaletteMax", b"Palette",
    b"Blocks", b"Data", b"AddBlocks", b"BlockData", b"Materials",
];
pub(crate) const MAX_PALETTE: usize = 1 << 16;
pub(crate) const LEGACY_MAX_ID: u16 = 0x0fff;

#[repr(C)]
#[derive(Clone, Copy)]
pub struct IrLegacyVoxel {
    pub id: u16,
    pub data: u8,
}

#[repr(C)]
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum IrSchematicLayout {
    McEdit = 0,
    SpongeV2 = 1,
    SpongeV3 = 2,
    SpongeV3Envelope = 3,
    SpongeIndexed = 4,
}

#[repr(C)]
pub struct IrSchematicDoc {
    pub dimensions: [i32; 3],
    pub offset: [i32; 3],
    pub layout: IrSchematicLayout,
    pub materials: IrBytes,
    pub legacy_ptr: *mut IrLegacyVoxel,
    pub legacy_len: usize,
    pub legacy_cap: usize,
    pub has_data_version: bool,
    pub data_version: i32,
    pub has_layout_version: bool,
    pub layout_version: i32,
    pub palette_ptr: *mut IrBytes,
    pub palette_len: usize,
    pub palette_cap: usize,
    pub voxels_ptr: *mut u16,
    pub voxels_len: usize,
    pub voxels_cap: usize,
    pub block_tags_ptr: *mut IrBytes,
    pub block_tags_len: usize,
    pub block_tags_cap: usize,
    pub indexed_block_data: IrBytes,
    pub has_indexed_sponge_offset: bool,
    pub indexed_sponge_offset: [i32; 3],
    pub has_indexed_materials: bool,
    pub indexed_materials: IrBytes,
    pub has_we_offset: [bool; 3],
    pub we_offset: [i32; 3],
    pub extra_tags_ptr: *mut IrBytes,
    pub extra_tags_len: usize,
    pub extra_tags_cap: usize,
    pub envelope_tags_ptr: *mut IrBytes,
    pub envelope_tags_len: usize,
    pub envelope_tags_cap: usize,
}

pub(crate) fn err(msg: &'static str) -> ParseError {
    ParseError::new(CODE, msg)
}

pub(crate) fn volume(dims: [i32; 3], offset: [i32; 3], max_voxels: usize) -> Result<usize, ParseError> {
    let limit = max_voxels.min(i32::MAX as usize);
    let mut count = 1usize;
    for axis in 0..3 {
        let extent = dims[axis];
        if extent <= 0
            || (extent as usize) > limit / count
            || (offset[axis] as i64) + (extent as i64) - 1 > i32::MAX as i64
        {
            return Err(err("Invalid or oversized schematic dimensions"));
        }
        count *= extent as usize;
    }
    Ok(count)
}

pub(crate) fn nibble_shift(index: usize, schematica: bool) -> u32 {
    if (index % 2 != 0) != schematica { 4 } else { 0 }
}

fn read_palette(input: &mut NbtInput<'_>, tag: Tag) -> Result<Vec<Vec<u8>>, ParseError> {
    if tag != Tag::Compound {
        return Err(err("Schematic palette must be a compound"));
    }
    let mut states: Vec<Vec<u8>> = Vec::new();
    let mut names: HashSet<&[u8]> = HashSet::new();
    loop {
        let child = Tag::from_u8(input.octet()?, CODE)?;
        if child == Tag::End {
            break;
        }
        let state = input.string_bytes()?;
        let id = input.number(child)?;
        if state.is_empty() || state.contains(&0) || !names.insert(state) || id < 0 || (id as usize) >= MAX_PALETTE {
            return Err(err("Invalid schematic palette entry"));
        }
        let idx = id as usize;
        if states.len() <= idx {
            states.resize_with(idx + 1, Vec::new);
        }
        if !states[idx].is_empty() {
            return Err(err("Duplicate schematic palette ID"));
        }
        states[idx] = state.to_vec();
    }
    if states.is_empty() {
        return Err(err("Schematic palette is empty"));
    }
    Ok(states)
}

fn read_offset(input: &mut NbtInput<'_>, tag: Tag) -> Result<[i32; 3], ParseError> {
    if tag != Tag::IntArray || input.length()? != 3 {
        return Err(err("Invalid Sponge offset"));
    }
    Ok([input.i32()?, input.i32()?, input.i32()?])
}

#[derive(Default)]
struct RawDoc<'a> {
    dimensions: [i32; 3],
    offset: [i32; 3],
    palette: Vec<Vec<u8>>,
    palette_max: Option<i32>,
    version: Option<i32>,
    data_version: Option<i32>,
    materials: Option<&'a [u8]>,
    blocks: Option<&'a [u8]>,
    data: Option<&'a [u8]>,
    upper_ids: Option<&'a [u8]>,
    block_data: Option<&'a [u8]>,
    sponge_offset: Option<[i32; 3]>,
    we_offsets: [Option<i32>; 3],
    block_tags: Vec<Vec<u8>>,
    extra_tags: Vec<Vec<u8>>,
    envelope_tags: Vec<Vec<u8>>,
    nested_blocks: bool,
    envelope: bool,
    schematica: bool,
}

impl<'a> RawDoc<'a> {
    fn read_tag(&mut self, field: &Field<'a>) -> Result<(), ParseError> {
        let mut input = NbtInput::new(field.payload, CODE);
        for axis in 0..3 {
            if field.name == DIMS[axis] {
                self.dimensions[axis] = input.number(field.tag)?;
                return Ok(());
            }
            if field.name == WE_OFFSET[axis] {
                let v = input.number(field.tag)?;
                self.offset[axis] = v;
                self.we_offsets[axis] = Some(v);
                return Ok(());
            }
        }
        match field.name {
            b"Version" => self.version = Some(input.number(field.tag)?),
            b"DataVersion" => self.data_version = Some(input.number(field.tag)?),
            b"Offset" => self.sponge_offset = Some(read_offset(&mut input, field.tag)?),
            b"PaletteMax" => self.palette_max = Some(input.number(field.tag)?),
            b"Palette" => {
                if !self.palette.is_empty() {
                    return Err(err("Duplicate Sponge palette across layouts"));
                }
                self.palette = read_palette(&mut input, field.tag)?;
            }
            b"Blocks" => {
                if field.tag == Tag::Compound {
                    self.nested_blocks = true;
                    for child in input.fields(1)? {
                        let mut sub = NbtInput::new(child.payload, CODE);
                        if child.name == b"Palette" {
                            if !self.palette.is_empty() {
                                return Err(err("Duplicate Sponge palette across layouts"));
                            }
                            self.palette = read_palette(&mut sub, child.tag)?;
                        } else if child.name == b"Data" {
                            if self.block_data.is_some() {
                                return Err(err("Duplicate Sponge block data across layouts"));
                            }
                            self.block_data = Some(sub.byte_array(child.tag)?);
                        } else {
                            self.block_tags.push(child.encoded.to_vec());
                        }
                    }
                } else {
                    self.blocks = Some(input.byte_array(field.tag)?);
                }
            }
            b"Materials" => self.materials = Some(input.string(field.tag)?),
            b"Data" => self.data = Some(input.byte_array(field.tag)?),
            b"AddBlocks" => self.upper_ids = Some(input.byte_array(field.tag)?),
            b"BlockData" => {
                if self.block_data.is_some() {
                    return Err(err("Duplicate Sponge block data across layouts"));
                }
                self.block_data = Some(input.byte_array(field.tag)?);
            }
            _ => {
                if field.name == b"SchematicaMapping" {
                    self.schematica = true;
                }
                self.extra_tags.push(field.encoded.to_vec());
            }
        }
        Ok(())
    }

    fn is_indexed(&self) -> bool {
        self.blocks.is_some()
            && self.data.is_some()
            && self.block_data.is_none()
            && self.upper_ids.is_none()
            && !self.nested_blocks
            && !self.envelope
            && !self.palette.is_empty()
            && self.palette_max == Some(self.palette.len() as i32)
    }
}

fn read_varint_index(input: &mut NbtInput<'_>) -> Result<u16, ParseError> {
    let mut id = 0u32;
    for shift in (0..32u32).step_by(7) {
        let part = input.octet()?;
        if shift == 28 && (part & 0xf0) != 0 {
            return Err(err("Sponge block palette VarInt exceeds 32 bits"));
        }
        id |= ((part & 0x7f) as u32) << shift;
        if (part & 0x80) != 0 {
            continue;
        }
        if id as usize >= MAX_PALETTE {
            return Err(err("Sponge block palette ID exceeds 16 bits"));
        }
        return Ok(id as u16);
    }
    Err(err("Overlong Sponge block palette ID"))
}

fn pack_bytes_vec(list: Vec<Vec<u8>>) -> (*mut IrBytes, usize, usize) {
    let raw: Vec<IrBytes> = list.into_iter().map(IrBytes::from_vec).collect();
    vec_into_raw_parts(raw)
}

fn parse_schematic(nbt: &[u8], max_voxels: usize, max_nbt_bytes: usize) -> Result<IrSchematicDoc, ParseError> {
    if nbt.len() > max_nbt_bytes {
        return Err(err("Schematic exceeds the byte limit"));
    }
    let mut input = NbtInput::new(nbt, CODE);
    if input.octet()? != Tag::Compound as u8 {
        return Err(err("Expected schematic NBT root compound"));
    }
    input.string_bytes()?;
    let fields = input.fields(0)?;
    if !input.remaining().is_empty() {
        return Err(err("Trailing data after schematic NBT root"));
    }

    let mut doc = RawDoc::default();
    if let Some(env_idx) = fields.iter().position(|f| f.tag == Tag::Compound && f.name == b"Schematic") {
        doc.envelope = true;
        for (i, f) in fields.iter().enumerate() {
            if i != env_idx {
                doc.envelope_tags.push(f.encoded.to_vec());
            }
        }
        let mut wrapped = NbtInput::new(fields[env_idx].payload, CODE);
        for f in wrapped.fields(1)? {
            doc.read_tag(&f)?;
        }
    } else {
        for f in &fields {
            doc.read_tag(f)?;
        }
    }

    if doc.blocks.is_none() {
        doc.offset = doc.sponge_offset.unwrap_or([0; 3]);
    }
    let count = volume(doc.dimensions, doc.offset, max_voxels)?;
    let indexed = doc.is_indexed();

    let (layout, materials, legacy, palette, voxels, block_tags, indexed_data, idx_off, idx_mat, we_off) =
        if doc.blocks.is_some() && !indexed {
            if doc.block_data.is_some() || !doc.palette.is_empty() || doc.palette_max.is_some() || doc.sponge_offset.is_some() {
                return Err(err("Mixed MCEdit and Sponge block storage"));
            }
            let blocks = doc.blocks.unwrap();
            if blocks.len() != count
                || doc.data.is_some_and(|d| d.len() != count)
                || doc.upper_ids.is_some_and(|u| u.len() != count.div_ceil(2))
            {
                return Err(err("MCEdit arrays do not match their dimensions"));
            }
            let mut out = Vec::with_capacity(count);
            for i in 0..count {
                let mut id = blocks[i] as u16;
                let data = doc.data.map_or(0, |d| d[i]);
                if let Some(upper) = doc.upper_ids {
                    let nibble = ((upper[i / 2] >> nibble_shift(i, doc.schematica)) & 0x0f) as u16;
                    id |= nibble << 8;
                }
                out.push(IrLegacyVoxel { id, data });
            }
            let mat = doc.materials.unwrap_or(b"Alpha").to_vec();
            (IrSchematicLayout::McEdit, mat, out, Vec::new(), Vec::new(), Vec::new(), Vec::new(), None, None, [None; 3])
        } else {
            if doc.palette.is_empty()
                || (!indexed
                    && (doc.block_data.is_none()
                        || doc.blocks.is_some()
                        || doc.data.is_some()
                        || doc.upper_ids.is_some()
                        || doc.materials.is_some()))
                || (doc.envelope && (!doc.nested_blocks || doc.version != Some(3) || doc.data_version.is_none()))
            {
                return Err(err("Invalid Sponge block palette layout"));
            }
            if let Some(pm) = doc.palette_max {
                if pm <= 0 || (pm as usize) < doc.palette.len() || (pm as usize) > MAX_PALETTE {
                    return Err(err("Invalid Sponge PaletteMax"));
                }
            }
            let encoded = if indexed { doc.blocks.unwrap() } else { doc.block_data.unwrap() };
            if (indexed && (encoded.len() != count || doc.data.unwrap().len() != count))
                || (!indexed && (encoded.len() < count || (encoded.len() as u64) > (count as u64) * 5))
            {
                return Err(err("Sponge BlockData length does not match dimensions"));
            }
            let mut vox = Vec::with_capacity(count);
            let mut v_in = NbtInput::new(encoded, CODE);
            for _ in 0..count {
                let id = if indexed { v_in.octet()? as u16 } else { read_varint_index(&mut v_in)? };
                if (id as usize) >= doc.palette.len() || doc.palette[id as usize].is_empty() {
                    return Err(err("Sponge block uses a missing palette ID"));
                }
                vox.push(id);
            }
            if !v_in.remaining().is_empty() {
                return Err(err("Trailing Sponge BlockData"));
            }
            let layout = if doc.envelope {
                IrSchematicLayout::SpongeV3Envelope
            } else if doc.nested_blocks {
                IrSchematicLayout::SpongeV3
            } else if indexed {
                IrSchematicLayout::SpongeIndexed
            } else {
                IrSchematicLayout::SpongeV2
            };
            let idx_data = if indexed { doc.data.unwrap().to_vec() } else { Vec::new() };
            let idx_off = if indexed { doc.sponge_offset } else { None };
            let idx_mat = if indexed { doc.materials.map(|m| m.to_vec()) } else { None };
            let we_off = if indexed { [None; 3] } else { doc.we_offsets };
            (layout, Vec::new(), Vec::new(), doc.palette, vox, doc.block_tags, idx_data, idx_off, idx_mat, we_off)
        };

    let (legacy_ptr, legacy_len, legacy_cap) = vec_into_raw_parts(legacy);
    let (palette_ptr, palette_len, palette_cap) = pack_bytes_vec(palette);
    let (voxels_ptr, voxels_len, voxels_cap) = vec_into_raw_parts(voxels);
    let (block_tags_ptr, block_tags_len, block_tags_cap) = pack_bytes_vec(block_tags);
    let (extra_tags_ptr, extra_tags_len, extra_tags_cap) = pack_bytes_vec(doc.extra_tags);
    let (envelope_tags_ptr, envelope_tags_len, envelope_tags_cap) = pack_bytes_vec(doc.envelope_tags);

    Ok(IrSchematicDoc {
        dimensions: doc.dimensions,
        offset: doc.offset,
        layout,
        materials: IrBytes::from_vec(materials),
        legacy_ptr, legacy_len, legacy_cap,
        has_data_version: doc.data_version.is_some(),
        data_version: doc.data_version.unwrap_or(0),
        has_layout_version: doc.version.is_some(),
        layout_version: doc.version.unwrap_or(0),
        palette_ptr, palette_len, palette_cap,
        voxels_ptr, voxels_len, voxels_cap,
        block_tags_ptr, block_tags_len, block_tags_cap,
        indexed_block_data: IrBytes::from_vec(indexed_data),
        has_indexed_sponge_offset: idx_off.is_some(),
        indexed_sponge_offset: idx_off.unwrap_or([0; 3]),
        has_indexed_materials: idx_mat.is_some(),
        indexed_materials: idx_mat.map(IrBytes::from_vec).unwrap_or_else(IrBytes::empty),
        has_we_offset: [we_off[0].is_some(), we_off[1].is_some(), we_off[2].is_some()],
        we_offset: [we_off[0].unwrap_or(0), we_off[1].unwrap_or(0), we_off[2].unwrap_or(0)],
        extra_tags_ptr, extra_tags_len, extra_tags_cap,
        envelope_tags_ptr, envelope_tags_len, envelope_tags_cap,
    })
}

unsafe fn free_bytes_vec(ptr: *mut IrBytes, len: usize, cap: usize) {
    if !ptr.is_null() && cap > 0 {
        for b in Vec::from_raw_parts(ptr, len, cap) {
            crate::ir_bytes_free(b);
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_schematic_parse(
    nbt: *const u8,
    len: usize,
    max_voxels: usize,
    max_nbt_bytes: usize,
    out: *mut IrSchematicDoc,
    err_out: *mut IrError,
) -> bool {
    match parse_schematic(slice_from_raw(nbt, len), max_voxels, max_nbt_bytes) {
        Ok(doc) => {
            *out = doc;
            true
        }
        Err(f) => {
            write_error(err_out, &f);
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_schematic_free(doc: *mut IrSchematicDoc) {
    if doc.is_null() {
        return;
    }
    let d = &mut *doc;
    crate::ir_bytes_free(std::mem::replace(&mut d.materials, IrBytes::empty()));
    drop_raw_vec(d.legacy_ptr, d.legacy_len, d.legacy_cap);
    free_bytes_vec(d.palette_ptr, d.palette_len, d.palette_cap);
    drop_raw_vec(d.voxels_ptr, d.voxels_len, d.voxels_cap);
    free_bytes_vec(d.block_tags_ptr, d.block_tags_len, d.block_tags_cap);
    crate::ir_bytes_free(std::mem::replace(&mut d.indexed_block_data, IrBytes::empty()));
    crate::ir_bytes_free(std::mem::replace(&mut d.indexed_materials, IrBytes::empty()));
    free_bytes_vec(d.extra_tags_ptr, d.extra_tags_len, d.extra_tags_cap);
    free_bytes_vec(d.envelope_tags_ptr, d.envelope_tags_len, d.envelope_tags_cap);
    *d = std::mem::zeroed();
}
