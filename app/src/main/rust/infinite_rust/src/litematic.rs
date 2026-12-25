use std::collections::HashSet;

use crate::big_endian_nbt::{Field, NbtInput, NbtOutput, Tag};
use crate::ibuild::IrSlice;
use crate::{drop_raw_vec, slice_from_raw, vec_into_raw_parts, write_error, IrBytes, IrError, ParseError};

const CODE: &str = "litematic_file";
const AXES: [&[u8]; 3] = [b"x", b"y", b"z"];
const ROOT_FIELDS: [&[u8]; 1] = [b"Regions"];
const REGION_FIELDS: [&[u8]; 4] = [b"Position", b"Size", b"BlockStatePalette", b"BlockStates"];
const MAX_REGIONS: usize = 4096;
const MAX_PALETTE: usize = 1 << 16;
const WORD_BITS: u32 = 64;

#[repr(C)]
pub struct IrLitematicProp {
    pub key: IrBytes,
    pub value: IrBytes,
}

#[repr(C)]
pub struct IrLitematicState {
    pub name: IrBytes,
    pub props_ptr: *mut IrLitematicProp,
    pub props_len: usize,
    pub props_cap: usize,
}

#[repr(C)]
pub struct IrLitematicRegion {
    pub name: IrBytes,
    pub position: [i32; 3],
    pub signed_size: [i32; 3],
    pub palette_ptr: *mut IrLitematicState,
    pub palette_len: usize,
    pub palette_cap: usize,
    pub voxels_ptr: *mut u16,
    pub voxels_len: usize,
    pub voxels_cap: usize,
    pub tags_ptr: *mut IrBytes,
    pub tags_len: usize,
    pub tags_cap: usize,
}

#[repr(C)]
pub struct IrLitematicDoc {
    pub root_name: IrBytes,
    pub tags_ptr: *mut IrBytes,
    pub tags_len: usize,
    pub tags_cap: usize,
    pub regions_ptr: *mut IrLitematicRegion,
    pub regions_len: usize,
    pub regions_cap: usize,
}

#[repr(C)]
pub struct IrLitematicPropView {
    pub key: IrSlice,
    pub value: IrSlice,
}

#[repr(C)]
pub struct IrLitematicStateView {
    pub name: IrSlice,
    pub props_ptr: *const IrLitematicPropView,
    pub props_len: usize,
}

#[repr(C)]
pub struct IrLitematicRegionView {
    pub name: IrSlice,
    pub position: [i32; 3],
    pub signed_size: [i32; 3],
    pub palette_ptr: *const IrLitematicStateView,
    pub palette_len: usize,
    pub voxels_ptr: *const u16,
    pub voxels_len: usize,
    pub tags_ptr: *const IrSlice,
    pub tags_len: usize,
}

#[repr(C)]
pub struct IrLitematicDocView {
    pub root_name: IrSlice,
    pub tags_ptr: *const IrSlice,
    pub tags_len: usize,
    pub regions_ptr: *const IrLitematicRegionView,
    pub regions_len: usize,
}

fn err(msg: &'static str) -> ParseError {
    ParseError::new(CODE, msg)
}

fn required<'a>(fields: &'a [Field<'a>], name: &[u8], tag: Tag) -> Result<&'a Field<'a>, ParseError> {
    fields
        .iter()
        .find(|f| f.name == name && f.tag == tag)
        .ok_or_else(|| err("Missing or invalid Litematic tag"))
}

fn collect_extensions(fields: &[Field<'_>], known: &[&[u8]]) -> Vec<Vec<u8>> {
    fields
        .iter()
        .filter(|f| !known.contains(&f.name))
        .map(|f| f.encoded.to_vec())
        .collect()
}

fn write_extensions(output: &mut NbtOutput, tags: &[&[u8]], known: &[&[u8]]) -> Result<(), ParseError> {
    let mut names: HashSet<&[u8]> = known.iter().copied().collect();
    for &record in tags {
        let mut input = NbtInput::new(record, CODE);
        let tag = Tag::from_u8(input.octet()?, CODE)?;
        let name = input.string_bytes()?;
        if !names.insert(name) {
            return Err(err("Duplicate Litematic tag"));
        }
        input.skip(tag, 0)?;
        if !input.remaining().is_empty() {
            return Err(err("Trailing data in Litematic tag"));
        }
        output.raw(record)?;
    }
    Ok(())
}

fn read_vector(field: &Field<'_>) -> Result<[i32; 3], ParseError> {
    let mut input = NbtInput::new(field.payload, CODE);
    let fields = input.fields(2)?;
    if fields.len() != 3 {
        return Err(err("Unexpected Litematic vector field"));
    }
    let mut out = [0i32; 3];
    for axis in 0..3 {
        let mut comp = NbtInput::new(required(&fields, AXES[axis], Tag::Int)?.payload, CODE);
        out[axis] = comp.i32()?;
    }
    Ok(out)
}

fn write_vector(output: &mut NbtOutput, name: &[u8], vec3: [i32; 3]) -> Result<(), ParseError> {
    output.named(Tag::Compound, name)?;
    for axis in 0..3 {
        output.number(AXES[axis], vec3[axis])?;
    }
    output.octet(Tag::End as u8)
}

fn region_volume(position: [i32; 3], signed_size: [i32; 3], remaining: usize) -> Result<usize, ParseError> {
    let mut count = 1usize;
    for axis in 0..3 {
        let size = signed_size[axis] as i64;
        let first = position[axis] as i64;
        let extent = size.abs();
        if extent == 0 || extent > i32::MAX as i64 || (extent as u64) > (remaining / count) as u64 {
            return Err(err("Invalid or oversized Litematic region"));
        }
        let last = first + if size > 0 { size - 1 } else { size + 1 };
        if !(i32::MIN as i64..=i32::MAX as i64).contains(&last) {
            return Err(err("Litematic region coordinates overflow"));
        }
        count *= extent as usize;
    }
    Ok(count)
}

fn valid_token(text: &[u8], limit: usize) -> bool {
    !text.is_empty() && text.len() <= limit && !text.contains(&0)
}

fn validate_state(name: &[u8], props: &[(&[u8], &[u8])]) -> Result<(), ParseError> {
    if !valid_token(name, 128) || props.len() > 128 {
        return Err(err("Invalid Litematic palette state"));
    }
    let mut keys = HashSet::with_capacity(props.len());
    for &(k, v) in props {
        if !valid_token(k, 64) || !valid_token(v, 64) || !keys.insert(k) {
            return Err(err("Invalid Litematic palette property"));
        }
    }
    Ok(())
}

struct OwnedState {
    name: Vec<u8>,
    props: Vec<(Vec<u8>, Vec<u8>)>,
}

struct OwnedRegion {
    name: Vec<u8>,
    position: [i32; 3],
    signed_size: [i32; 3],
    palette: Vec<OwnedState>,
    voxels: Vec<u16>,
    tags: Vec<Vec<u8>>,
}

fn read_state(input: &mut NbtInput<'_>) -> Result<OwnedState, ParseError> {
    let fields = input.fields(3)?;
    let mut name_in = NbtInput::new(required(&fields, b"Name", Tag::String)?.payload, CODE);
    let name = name_in.string_bytes()?;
    let mut props: Vec<(&[u8], &[u8])> = Vec::new();
    if let Some(prop_field) = fields.iter().find(|f| f.name == b"Properties") {
        if prop_field.tag != Tag::Compound {
            return Err(err("Invalid Litematic Properties tag"));
        }
        let mut list = NbtInput::new(prop_field.payload, CODE);
        for p in list.fields(4)? {
            let mut val_in = NbtInput::new(p.payload, CODE);
            let val = val_in.string(p.tag)?;
            props.push((p.name, val));
        }
    }
    validate_state(name, &props)?;
    Ok(OwnedState {
        name: name.to_vec(),
        props: props.into_iter().map(|(k, v)| (k.to_vec(), v.to_vec())).collect(),
    })
}

fn read_palette(field: &Field<'_>) -> Result<Vec<OwnedState>, ParseError> {
    let mut input = NbtInput::new(field.payload, CODE);
    let child = input.octet()?;
    let count = input.length()?;
    if child != Tag::Compound as u8 || count == 0 || count > MAX_PALETTE {
        return Err(err("Invalid Litematic palette"));
    }
    let mut palette = Vec::with_capacity(count);
    for _ in 0..count {
        palette.push(read_state(&mut input)?);
    }
    Ok(palette)
}

fn bits_for(palette_size: usize) -> u32 {
    let width = if palette_size <= 1 {
        0
    } else {
        usize::BITS - (palette_size - 1).leading_zeros()
    };
    width.max(2)
}

fn packed_word_count(count: usize, bits: u32) -> Result<usize, ParseError> {
    let full = (count / WORD_BITS as usize) * (bits as usize);
    let tail_bits = (count % WORD_BITS as usize) * (bits as usize);
    let words = full + (tail_bits + WORD_BITS as usize - 1) / WORD_BITS as usize;
    if words > i32::MAX as usize {
        return Err(err("Litematic BlockStates exceeds the NBT length range"));
    }
    Ok(words)
}

fn read_voxels(field: &Field<'_>, count: usize, palette_size: usize) -> Result<Vec<u16>, ParseError> {
    let bits = bits_for(palette_size);
    let mask = (1u64 << bits) - 1;
    let mut input = NbtInput::new(field.payload, CODE);
    if input.length()? != packed_word_count(count, bits)? {
        return Err(err("Invalid Litematic BlockStates length"));
    }
    let mut voxels = Vec::with_capacity(count);
    let mut free_bits = WORD_BITS;
    let mut word = input.u64()?;
    for _ in 0..count {
        let mut id = word & mask;
        if free_bits < bits {
            let low_bits = free_bits;
            word = input.u64()?;
            id |= (word << low_bits) & mask;
            free_bits += WORD_BITS;
            let consumed = bits - low_bits;
            word >>= consumed;
        } else {
            word >>= bits;
        }
        free_bits -= bits;
        if id >= palette_size as u64 {
            return Err(err("Unknown Litematic palette ID"));
        }
        voxels.push(id as u16);
    }
    if word != 0 || !input.remaining().is_empty() {
        return Err(err("Invalid Litematic BlockStates padding"));
    }
    Ok(voxels)
}

fn parse_litematic(nbt: &[u8], mut max_voxels: usize, max_nbt_bytes: usize) -> Result<IrLitematicDoc, ParseError> {
    if nbt.len() > max_nbt_bytes {
        return Err(err("Litematic exceeds the byte limit"));
    }
    let mut input = NbtInput::new(nbt, CODE);
    if input.octet()? != Tag::Compound as u8 {
        return Err(err("Expected Litematic root compound"));
    }
    let root_name = input.string_bytes()?.to_vec();
    let fields = input.fields(0)?;
    if !input.remaining().is_empty() {
        return Err(err("Trailing data after Litematic root"));
    }
    let root_tags = collect_extensions(&fields, &ROOT_FIELDS);
    let mut regions_in = NbtInput::new(required(&fields, b"Regions", Tag::Compound)?.payload, CODE);
    let entries = regions_in.fields(1)?;
    if entries.is_empty() || entries.len() > MAX_REGIONS {
        return Err(err("Invalid Litematic region count"));
    }
    let mut regions = Vec::with_capacity(entries.len());
    for entry in entries {
        if entry.tag != Tag::Compound || entry.name.is_empty() {
            return Err(err("Invalid Litematic region tag"));
        }
        let mut reg_in = NbtInput::new(entry.payload, CODE);
        let rfields = reg_in.fields(2)?;
        let position = read_vector(required(&rfields, b"Position", Tag::Compound)?)?;
        let signed_size = read_vector(required(&rfields, b"Size", Tag::Compound)?)?;
        let count = region_volume(position, signed_size, max_voxels)?;
        let palette = read_palette(required(&rfields, b"BlockStatePalette", Tag::List)?)?;
        let voxels = read_voxels(required(&rfields, b"BlockStates", Tag::LongArray)?, count, palette.len())?;
        let tags = collect_extensions(&rfields, &REGION_FIELDS);
        max_voxels -= count;
        regions.push(OwnedRegion {
            name: entry.name.to_vec(),
            position,
            signed_size,
            palette,
            voxels,
            tags,
        });
    }

    let raw_tags: Vec<IrBytes> = root_tags.into_iter().map(IrBytes::from_vec).collect();
    let (tags_ptr, tags_len, tags_cap) = vec_into_raw_parts(raw_tags);
    let raw_regions: Vec<IrLitematicRegion> = regions
        .into_iter()
        .map(|r| {
            let pal: Vec<IrLitematicState> = r
                .palette
                .into_iter()
                .map(|s| {
                    let ps: Vec<IrLitematicProp> = s
                        .props
                        .into_iter()
                        .map(|(k, v)| IrLitematicProp {
                            key: IrBytes::from_vec(k),
                            value: IrBytes::from_vec(v),
                        })
                        .collect();
                    let (props_ptr, props_len, props_cap) = vec_into_raw_parts(ps);
                    IrLitematicState {
                        name: IrBytes::from_vec(s.name),
                        props_ptr, props_len, props_cap,
                    }
                })
                .collect();
            let (palette_ptr, palette_len, palette_cap) = vec_into_raw_parts(pal);
            let (voxels_ptr, voxels_len, voxels_cap) = vec_into_raw_parts(r.voxels);
            let rt: Vec<IrBytes> = r.tags.into_iter().map(IrBytes::from_vec).collect();
            let (rtags_ptr, rtags_len, rtags_cap) = vec_into_raw_parts(rt);
            IrLitematicRegion {
                name: IrBytes::from_vec(r.name),
                position: r.position,
                signed_size: r.signed_size,
                palette_ptr, palette_len, palette_cap,
                voxels_ptr, voxels_len, voxels_cap,
                tags_ptr: rtags_ptr, tags_len: rtags_len, tags_cap: rtags_cap,
            }
        })
        .collect();
    let (regions_ptr, regions_len, regions_cap) = vec_into_raw_parts(raw_regions);
    Ok(IrLitematicDoc {
        root_name: IrBytes::from_vec(root_name),
        tags_ptr, tags_len, tags_cap,
        regions_ptr, regions_len, regions_cap,
    })
}

unsafe fn write_litematic(
    view: &IrLitematicDocView,
    mut max_voxels: usize,
    max_nbt_bytes: usize,
) -> Result<Vec<u8>, ParseError> {
    if view.regions_len == 0 || view.regions_len > MAX_REGIONS {
        return Err(err("Invalid Litematic region count"));
    }
    let mut output = NbtOutput::new(max_nbt_bytes, CODE);
    output.named(Tag::Compound, view.root_name.as_bytes())?;
    let root_tag_slices: Vec<&[u8]> = if view.tags_len == 0 {
        Vec::new()
    } else {
        std::slice::from_raw_parts(view.tags_ptr, view.tags_len)
            .iter()
            .map(|s| s.as_bytes())
            .collect()
    };
    write_extensions(&mut output, &root_tag_slices, &ROOT_FIELDS)?;
    output.named(Tag::Compound, b"Regions")?;
    let regions = std::slice::from_raw_parts(view.regions_ptr, view.regions_len);
    let mut names = HashSet::with_capacity(regions.len());
    for reg in regions {
        let rname = reg.name.as_bytes();
        if rname.is_empty() || !names.insert(rname) {
            return Err(err("Invalid Litematic region name"));
        }
        let count = region_volume(reg.position, reg.signed_size, max_voxels)?;
        if reg.voxels_len != count {
            return Err(err("Invalid Litematic region volume"));
        }
        max_voxels -= count;
        output.named(Tag::Compound, rname)?;
        write_vector(&mut output, b"Position", reg.position)?;
        write_vector(&mut output, b"Size", reg.signed_size)?;
        if reg.palette_len == 0 || reg.palette_len > MAX_PALETTE {
            return Err(err("Invalid Litematic palette size"));
        }
        let palette = std::slice::from_raw_parts(reg.palette_ptr, reg.palette_len);
        output.named(Tag::List, b"BlockStatePalette")?;
        output.octet(Tag::Compound as u8)?;
        output.i32(palette.len() as i32)?;
        for st in palette {
            let props_raw = if st.props_len == 0 {
                &[]
            } else {
                std::slice::from_raw_parts(st.props_ptr, st.props_len)
            };
            let props: Vec<(&[u8], &[u8])> = props_raw
                .iter()
                .map(|p| (p.key.as_bytes(), p.value.as_bytes()))
                .collect();
            let sname = st.name.as_bytes();
            validate_state(sname, &props)?;
            output.named(Tag::String, b"Name")?;
            output.string(sname)?;
            if !props.is_empty() {
                output.named(Tag::Compound, b"Properties")?;
                for &(k, v) in &props {
                    output.named(Tag::String, k)?;
                    output.string(v)?;
                }
                output.octet(Tag::End as u8)?;
            }
            output.octet(Tag::End as u8)?;
        }
        let bits = bits_for(palette.len());
        let voxels = std::slice::from_raw_parts(reg.voxels_ptr, reg.voxels_len);
        output.named(Tag::LongArray, b"BlockStates")?;
        output.i32(packed_word_count(voxels.len(), bits)? as i32)?;
        let mut used_bits = 0u32;
        let mut word = 0u64;
        for &id in voxels {
            if (id as usize) >= palette.len() {
                return Err(err("Unknown Litematic palette ID"));
            }
            word |= (id as u64) << used_bits;
            used_bits += bits;
            if used_bits < WORD_BITS {
                continue;
            }
            output.u64(word)?;
            used_bits -= WORD_BITS;
            word = if used_bits == 0 { 0 } else { (id as u64) >> (bits - used_bits) };
        }
        if used_bits != 0 {
            output.u64(word)?;
        }
        let reg_tags: Vec<&[u8]> = if reg.tags_len == 0 {
            Vec::new()
        } else {
            std::slice::from_raw_parts(reg.tags_ptr, reg.tags_len)
                .iter()
                .map(|s| s.as_bytes())
                .collect()
        };
        write_extensions(&mut output, &reg_tags, &REGION_FIELDS)?;
        output.octet(Tag::End as u8)?;
    }
    output.octet(Tag::End as u8)?;
    output.octet(Tag::End as u8)?;
    Ok(output.bytes)
}

#[no_mangle]
pub unsafe extern "C" fn ir_litematic_parse(
    nbt: *const u8,
    len: usize,
    max_voxels: usize,
    max_nbt_bytes: usize,
    out: *mut IrLitematicDoc,
    err_out: *mut IrError,
) -> bool {
    match parse_litematic(slice_from_raw(nbt, len), max_voxels, max_nbt_bytes) {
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
pub unsafe extern "C" fn ir_litematic_free(doc: *mut IrLitematicDoc) {
    if doc.is_null() {
        return;
    }
    let d = &mut *doc;
    crate::ir_bytes_free(std::mem::replace(&mut d.root_name, IrBytes::empty()));
    if !d.tags_ptr.is_null() && d.tags_cap > 0 {
        for t in Vec::from_raw_parts(d.tags_ptr, d.tags_len, d.tags_cap) {
            crate::ir_bytes_free(t);
        }
    }
    if !d.regions_ptr.is_null() && d.regions_cap > 0 {
        for r in Vec::from_raw_parts(d.regions_ptr, d.regions_len, d.regions_cap) {
            crate::ir_bytes_free(r.name);
            if !r.palette_ptr.is_null() && r.palette_cap > 0 {
                for s in Vec::from_raw_parts(r.palette_ptr, r.palette_len, r.palette_cap) {
                    crate::ir_bytes_free(s.name);
                    if !s.props_ptr.is_null() && s.props_cap > 0 {
                        for p in Vec::from_raw_parts(s.props_ptr, s.props_len, s.props_cap) {
                            crate::ir_bytes_free(p.key);
                            crate::ir_bytes_free(p.value);
                        }
                    }
                }
            }
            drop_raw_vec(r.voxels_ptr, r.voxels_len, r.voxels_cap);
            if !r.tags_ptr.is_null() && r.tags_cap > 0 {
                for t in Vec::from_raw_parts(r.tags_ptr, r.tags_len, r.tags_cap) {
                    crate::ir_bytes_free(t);
                }
            }
        }
    }
    *d = std::mem::zeroed();
}

#[no_mangle]
pub unsafe extern "C" fn ir_litematic_write(
    view: *const IrLitematicDocView,
    max_voxels: usize,
    max_nbt_bytes: usize,
    out: *mut IrBytes,
    err_out: *mut IrError,
) -> bool {
    match write_litematic(&*view, max_voxels, max_nbt_bytes) {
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
