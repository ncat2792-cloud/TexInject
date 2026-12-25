use std::collections::HashSet;

use crate::big_endian_nbt::{NbtInput, NbtOutput, Tag};
use crate::ibuild::IrSlice;
use crate::schematic::{
    err, nibble_shift, volume, IrLegacyVoxel, IrSchematicLayout, CODE, DIMS, LEGACY_MAX_ID,
    MAX_PALETTE, STORAGE_KEYS, WE_OFFSET,
};
use crate::{write_error, IrBytes, IrError, ParseError};

#[repr(C)]
pub struct IrSchematicDocView {
    pub dimensions: [i32; 3],
    pub offset: [i32; 3],
    pub layout: IrSchematicLayout,
    pub materials: IrSlice,
    pub legacy_ptr: *const IrLegacyVoxel,
    pub legacy_len: usize,
    pub has_data_version: bool,
    pub data_version: i32,
    pub has_layout_version: bool,
    pub layout_version: i32,
    pub palette_ptr: *const IrSlice,
    pub palette_len: usize,
    pub voxels_ptr: *const u16,
    pub voxels_len: usize,
    pub block_tags_ptr: *const IrSlice,
    pub block_tags_len: usize,
    pub indexed_block_data: IrSlice,
    pub has_indexed_sponge_offset: bool,
    pub indexed_sponge_offset: [i32; 3],
    pub has_indexed_materials: bool,
    pub indexed_materials: IrSlice,
    pub has_we_offset: [bool; 3],
    pub we_offset: [i32; 3],
    pub extra_tags_ptr: *const IrSlice,
    pub extra_tags_len: usize,
    pub envelope_tags_ptr: *const IrSlice,
    pub envelope_tags_len: usize,
}

#[derive(Clone, Copy)]
enum Scope {
    Schematic,
    Blocks,
    Envelope,
}

fn is_reserved(name: &[u8], tag: Tag, scope: Scope) -> bool {
    match scope {
        Scope::Schematic => {
            DIMS.contains(&name)
                || STORAGE_KEYS.contains(&name)
                || WE_OFFSET.contains(&name)
                || (name == b"Schematic" && tag == Tag::Compound)
        }
        Scope::Blocks => name == b"Palette" || name == b"Data",
        Scope::Envelope => name == b"Schematic",
    }
}

unsafe fn write_extras(output: &mut NbtOutput, ptr: *const IrSlice, len: usize, scope: Scope) -> Result<bool, ParseError> {
    let slices = if len == 0 { &[] } else { std::slice::from_raw_parts(ptr, len) };
    let mut names = HashSet::with_capacity(slices.len());
    let mut schematica = false;
    for s in slices {
        let bytes = s.as_bytes();
        let mut input = NbtInput::new(bytes, CODE);
        let tag = Tag::from_u8(input.octet()?, CODE)?;
        let name = input.string_bytes()?;
        if is_reserved(name, tag, scope) || !names.insert(name) {
            return Err(err("Schematic extra tag conflicts with a named field"));
        }
        input.skip(tag, 0)?;
        if !input.remaining().is_empty() {
            return Err(err("Trailing bytes in schematic extra tag"));
        }
        if name == b"SchematicaMapping" {
            schematica = true;
        }
        output.raw(bytes)?;
    }
    Ok(schematica)
}

fn write_offset(output: &mut NbtOutput, off: [i32; 3]) -> Result<(), ParseError> {
    output.named(Tag::IntArray, b"Offset")?;
    output.i32(3)?;
    for c in off {
        output.i32(c)?;
    }
    Ok(())
}

fn write_varints(output: &mut NbtOutput, voxels: &[u16], field: &[u8]) -> Result<(), ParseError> {
    let mut size = 0usize;
    for &id in voxels {
        let len = 1 + (id > 0x7f) as usize + (id > 0x3fff) as usize;
        if len > (i32::MAX as usize) - size {
            return Err(err("Sponge BlockData exceeds the NBT byte-array limit"));
        }
        size += len;
    }
    output.byte_array_header(field, size)?;
    for &id in voxels {
        let mut v = id;
        while v > 0x7f {
            output.octet(((v & 0x7f) as u8) | 0x80)?;
            v >>= 7;
        }
        output.octet(v as u8)?;
    }
    Ok(())
}

unsafe fn write_schematic(
    view: &IrSchematicDocView,
    max_voxels: usize,
    max_nbt_bytes: usize,
) -> Result<Vec<u8>, ParseError> {
    let count = volume(view.dimensions, view.offset, max_voxels)?;
    let mut output = NbtOutput::new(max_nbt_bytes, CODE);
    let envelope = view.layout == IrSchematicLayout::SpongeV3Envelope;
    if envelope {
        output.named(Tag::Compound, b"")?;
        write_extras(&mut output, view.envelope_tags_ptr, view.envelope_tags_len, Scope::Envelope)?;
    } else if view.envelope_tags_len != 0 {
        return Err(err("Schematic outer tags require a Sponge v3 envelope"));
    }
    output.named(Tag::Compound, b"Schematic")?;
    for axis in 0..3 {
        let extent = view.dimensions[axis];
        if extent > i16::MAX as i32 {
            return Err(err("Schematic dimensions exceed the short tag range"));
        }
        output.named(Tag::Short, DIMS[axis])?;
        output.u16(extent as u16)?;
    }
    let schematica = write_extras(&mut output, view.extra_tags_ptr, view.extra_tags_len, Scope::Schematic)?;

    if view.layout == IrSchematicLayout::McEdit {
        for axis in 0..3 {
            output.number(WE_OFFSET[axis], view.offset[axis])?;
        }
        output.named(Tag::String, b"Materials")?;
        output.string(view.materials.as_bytes())?;
        if view.legacy_len != count {
            return Err(err("MCEdit voxel count does not match dimensions"));
        }
        let legacy = std::slice::from_raw_parts(view.legacy_ptr, view.legacy_len);
        let mut has_upper = false;
        output.byte_array_header(b"Blocks", count)?;
        for v in legacy {
            if v.id > LEGACY_MAX_ID {
                return Err(err("MCEdit block ID exceeds 12 bits"));
            }
            if v.id > u8::MAX as u16 {
                has_upper = true;
            }
            output.octet(v.id as u8)?;
        }
        output.byte_array_header(b"Data", count)?;
        for v in legacy {
            output.octet(v.data)?;
        }
        if has_upper {
            output.byte_array_header(b"AddBlocks", count.div_ceil(2))?;
            for idx in (0..count).step_by(2) {
                let even = (legacy[idx].id >> 8) as u8;
                let odd = if idx + 1 < count { (legacy[idx + 1].id >> 8) as u8 } else { 0 };
                let packed = (even << nibble_shift(idx, schematica)) | (odd << nibble_shift(idx + 1, schematica));
                output.octet(packed)?;
            }
        }
    } else {
        if view.voxels_len != count || view.palette_len == 0 || view.palette_len > MAX_PALETTE {
            return Err(err("Invalid Sponge block volume or palette size"));
        }
        let indexed = view.layout == IrSchematicLayout::SpongeIndexed;
        let nested = view.layout == IrSchematicLayout::SpongeV3 || envelope;
        if (!nested && view.block_tags_len != 0)
            || (!indexed
                && (view.indexed_block_data.len != 0
                    || view.has_indexed_sponge_offset
                    || view.has_indexed_materials))
        {
            return Err(err("Blocks contain fields belonging to a different schematic layout"));
        }
        let palette = std::slice::from_raw_parts(view.palette_ptr, view.palette_len);
        let voxels = std::slice::from_raw_parts(view.voxels_ptr, view.voxels_len);
        for &id in voxels {
            if (id as usize) >= palette.len() || palette[id as usize].len == 0 {
                return Err(err("Sponge block uses a missing palette ID"));
            }
        }
        if indexed {
            for axis in 0..3 {
                output.number(WE_OFFSET[axis], view.offset[axis])?;
            }
        } else {
            write_offset(&mut output, view.offset)?;
            for axis in 0..3 {
                if view.has_we_offset[axis] {
                    output.number(WE_OFFSET[axis], view.we_offset[axis])?;
                }
            }
        }
        if envelope && (!view.has_data_version || !view.has_layout_version || view.layout_version != 3) {
            return Err(err("Wrapped Sponge v3 requires Version 3 and DataVersion"));
        }
        if view.has_layout_version {
            output.number(b"Version", view.layout_version)?;
        }
        if view.has_data_version {
            output.number(b"DataVersion", view.data_version)?;
        }
        let write_pal = |out: &mut NbtOutput| -> Result<(), ParseError> {
            out.named(Tag::Compound, b"Palette")?;
            let mut names = HashSet::with_capacity(palette.len());
            for (idx, entry) in palette.iter().enumerate() {
                let s = entry.as_bytes();
                if s.is_empty() {
                    continue;
                }
                if s.contains(&0) || !names.insert(s) {
                    return Err(err("Invalid or repeated Sponge palette state"));
                }
                out.number(s, idx as i32)?;
            }
            if palette.last().unwrap().len == 0 {
                return Err(err("Unused trailing Sponge palette IDs"));
            }
            out.octet(Tag::End as u8)
        };
        if nested {
            output.named(Tag::Compound, b"Blocks")?;
            write_pal(&mut output)?;
            write_extras(&mut output, view.block_tags_ptr, view.block_tags_len, Scope::Blocks)?;
            write_varints(&mut output, voxels, b"Data")?;
            output.octet(Tag::End as u8)?;
        } else {
            write_pal(&mut output)?;
            output.number(b"PaletteMax", palette.len() as i32)?;
            if indexed {
                let idx_data = view.indexed_block_data.as_bytes();
                if idx_data.len() != count {
                    return Err(err("Indexed schematic Data length does not match dimensions"));
                }
                output.byte_array_header(b"Blocks", count)?;
                for &id in voxels {
                    if id > u8::MAX as u16 {
                        return Err(err("Indexed schematic palette ID exceeds 8 bits"));
                    }
                    output.octet(id as u8)?;
                }
                output.byte_array_header(b"Data", count)?;
                output.raw(idx_data)?;
                if view.has_indexed_sponge_offset {
                    write_offset(&mut output, view.indexed_sponge_offset)?;
                }
                if view.has_indexed_materials {
                    output.named(Tag::String, b"Materials")?;
                    output.string(view.indexed_materials.as_bytes())?;
                }
            } else {
                write_varints(&mut output, voxels, b"BlockData")?;
            }
        }
    }
    output.octet(Tag::End as u8)?;
    if envelope {
        output.octet(Tag::End as u8)?;
    }
    Ok(output.bytes)
}

#[no_mangle]
pub unsafe extern "C" fn ir_schematic_write(
    view: *const IrSchematicDocView,
    max_voxels: usize,
    max_nbt_bytes: usize,
    out: *mut IrBytes,
    err_out: *mut IrError,
) -> bool {
    match write_schematic(&*view, max_voxels, max_nbt_bytes) {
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
