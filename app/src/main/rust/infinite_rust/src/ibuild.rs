use crate::{drop_raw_vec, slice_from_raw, vec_into_raw_parts, write_error, IrBytes, IrError, ParseError};

pub(crate) const HEADER_MAGIC: &[u8; 8] = b"ICBUILD\x01";
pub(crate) const TRAILER_MAGIC: &[u8; 8] = b"ICBEND\x01\x00";
pub(crate) const FORMAT_VERSION: u32 = 1;
pub(crate) const HEADER_SIZE: usize = 96;
pub(crate) const TRAILER_SIZE: usize = 24;
const MAX_VOXELS: u64 = 16 * 1024 * 1024;
pub(crate) const MAX_PALETTE: u32 = 65_536;
pub(crate) const MAX_FILE_SIZE: usize = 1024 * 1024 * 1024;
pub(crate) const MAX_DISPLAY: u32 = 4096;
pub(crate) const MAX_IDENTIFIER: u32 = 1024;
pub(crate) const MAX_STATE: u32 = 4 * 1024 * 1024;
pub(crate) const MAX_ENTITY: u32 = 64 * 1024 * 1024;
pub(crate) const MAX_RAW: usize = 512 * 1024 * 1024;
pub(crate) const MAX_COMMAND: u32 = 1024 * 1024;
const MIN_RAW_RECORD: u64 = 12 + 2 + 4 + 12 + 1;
const MIN_COMMAND_RECORD: u64 = 12 + 2 + 2 + 4 + 16;

const CRC32_TABLE: [u32; 256] = {
    let mut table = [0u32; 256];
    let mut i = 0usize;
    while i < 256 {
        let mut crc = i as u32;
        let mut bit = 0;
        while bit < 8 {
            if (crc & 1) != 0 {
                crc = (crc >> 1) ^ 0xedb8_8320;
            } else {
                crc >>= 1;
            }
            bit += 1;
        }
        table[i] = crc;
        i += 1;
    }
    table
};

pub(crate) fn crc32_ieee(data: &[u8]) -> u32 {
    let mut crc = 0xffff_ffffu32;
    for &b in data {
        crc = CRC32_TABLE[((crc ^ b as u32) & 0xff) as usize] ^ (crc >> 8);
    }
    !crc
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct IrSlice {
    pub ptr: *const u8,
    pub len: usize,
}

impl IrSlice {
    pub(crate) unsafe fn as_bytes<'a>(self) -> &'a [u8] {
        slice_from_raw(self.ptr, self.len)
    }
}

#[repr(C)]
pub struct IrIBuildRawBlock {
    pub position: [i32; 3],
    pub aux: u16,
    pub legacy_id: i32,
    pub identifier: IrBytes,
    pub state_json: IrBytes,
    pub entity_json: IrBytes,
}

#[repr(C)]
pub struct IrIBuildCommandBlock {
    pub position: [i32; 3],
    pub mode: u16,
    pub flags: u8,
    pub tick_delay: i32,
    pub command: IrBytes,
    pub last_output: IrBytes,
    pub name: IrBytes,
    pub filtered_name: IrBytes,
}

#[repr(C)]
pub struct IrIBuild {
    pub dimensions: [i32; 3],
    pub source_origin: [i32; 3],
    pub name: IrBytes,
    pub palette_ptr: *mut IrBytes,
    pub palette_len: usize,
    pub palette_cap: usize,
    pub raw_ptr: *mut IrIBuildRawBlock,
    pub raw_len: usize,
    pub raw_cap: usize,
    pub commands_ptr: *mut IrIBuildCommandBlock,
    pub commands_len: usize,
    pub commands_cap: usize,
    pub indices_ptr: *mut u16,
    pub indices_len: usize,
    pub indices_cap: usize,
}

#[repr(C)]
pub struct IrIBuildRawBlockView {
    pub position: [i32; 3],
    pub aux: u16,
    pub legacy_id: i32,
    pub identifier: IrSlice,
    pub state_json: IrSlice,
    pub entity_json: IrSlice,
}

#[repr(C)]
pub struct IrIBuildCommandBlockView {
    pub position: [i32; 3],
    pub mode: u16,
    pub flags: u8,
    pub tick_delay: i32,
    pub command: IrSlice,
    pub last_output: IrSlice,
    pub name: IrSlice,
    pub filtered_name: IrSlice,
}

#[repr(C)]
pub struct IrIBuildView {
    pub dimensions: [i32; 3],
    pub source_origin: [i32; 3],
    pub name: IrSlice,
    pub palette_ptr: *const IrSlice,
    pub palette_len: usize,
    pub raw_ptr: *const IrIBuildRawBlockView,
    pub raw_len: usize,
    pub commands_ptr: *const IrIBuildCommandBlockView,
    pub commands_len: usize,
    pub indices_ptr: *const u16,
    pub indices_len: usize,
}

pub(crate) fn err(msg: &'static str) -> ParseError {
    ParseError::new("ibuild_file", msg)
}

struct Input<'a> {
    rem: &'a [u8],
}

impl<'a> Input<'a> {
    fn new(rem: &'a [u8]) -> Self {
        Self { rem }
    }

    fn len(&self) -> usize {
        self.rem.len()
    }

    fn take(&mut self, n: usize) -> Result<&'a [u8], ParseError> {
        let Some((head, tail)) = self.rem.split_at_checked(n) else {
            return Err(err("Truncated ICBUILD field"));
        };
        self.rem = tail;
        Ok(head)
    }

    fn u8(&mut self) -> Result<u8, ParseError> {
        Ok(self.take(1)?[0])
    }

    fn u16(&mut self) -> Result<u16, ParseError> {
        let b = self.take(2)?;
        Ok(u16::from_le_bytes([b[0], b[1]]))
    }

    fn u32(&mut self) -> Result<u32, ParseError> {
        let b = self.take(4)?;
        Ok(u32::from_le_bytes([b[0], b[1], b[2], b[3]]))
    }

    fn i32(&mut self) -> Result<i32, ParseError> {
        Ok(self.u32()? as i32)
    }

    fn u64(&mut self) -> Result<u64, ParseError> {
        let b = self.take(8)?;
        Ok(u64::from_le_bytes([b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7]]))
    }

    fn pos(&mut self) -> Result<[i32; 3], ParseError> {
        Ok([self.i32()?, self.i32()?, self.i32()?])
    }

    fn sig(&mut self, expected: &[u8; 8]) -> Result<(), ParseError> {
        if self.take(8)? != expected {
            return Err(err("Invalid ICBUILD signature"));
        }
        Ok(())
    }

    fn text(&mut self, max: u32, nonempty: bool) -> Result<Vec<u8>, ParseError> {
        let len = self.u32()?;
        if len > max || (nonempty && len == 0) {
            return Err(err("ICBUILD string length is invalid"));
        }
        let bytes = self.take(len as usize)?;
        if bytes.contains(&0) {
            return Err(err("ICBUILD string contains NUL"));
        }
        Ok(bytes.to_vec())
    }
}

pub(crate) fn voxel_count(dims: [i32; 3]) -> Result<u64, ParseError> {
    let mut count = 1u64;
    for d in dims {
        if d <= 0 || (d as u64) > MAX_VOXELS / count {
            return Err(err("ICBUILD dimensions exceed the voxel limit"));
        }
        count *= d as u64;
    }
    Ok(count)
}

fn voxel_index(dims: [i32; 3], pos: [i32; 3]) -> Result<usize, ParseError> {
    for axis in 0..3 {
        if pos[axis] < 0 || pos[axis] >= dims[axis] {
            return Err(err("ICBUILD record position is outside the volume"));
        }
    }
    let width = dims[0] as usize;
    let length = dims[2] as usize;
    let layer = (pos[1] as usize) * length;
    let row = layer + (pos[2] as usize);
    Ok(row * width + (pos[0] as usize))
}

pub(crate) fn mark_unique(bits: &mut [u8], dims: [i32; 3], pos: [i32; 3]) -> Result<(), ParseError> {
    let idx = voxel_index(dims, pos)?;
    let byte = &mut bits[idx >> 3];
    let mask = 1u8 << (idx & 7);
    if (*byte & mask) != 0 {
        return Err(err("ICBUILD contains duplicate record coordinates"));
    }
    *byte |= mask;
    Ok(())
}

struct Header {
    dimensions: [i32; 3],
    source_origin: [i32; 3],
    volume: u64,
    palette_count: u32,
    raw_count: u64,
    command_count: u64,
    name_bytes: u32,
}

fn read_header(bytes: &[u8]) -> Result<Header, ParseError> {
    let mut input = Input::new(bytes);
    input.sig(HEADER_MAGIC)?;
    if input.u32()? != FORMAT_VERSION {
        return Err(err("Unsupported ICBUILD version"));
    }
    let _flags = input.u32()?;
    let dimensions = input.pos()?;
    let source_origin = input.pos()?;
    let volume = input.u64()?;
    let palette_count = input.u32()?;
    let indices = input.u64()?;
    let raw_count = input.u64()?;
    let command_count = input.u64()?;
    let name_bytes = input.u32()?;
    if input.u32()? != HEADER_SIZE as u32 || input.u32()? != TRAILER_SIZE as u32 {
        return Err(err("Unsupported ICBUILD header or trailer length"));
    }
    let count = voxel_count(dimensions)?;
    if count != volume
        || indices != volume
        || palette_count == 0
        || palette_count > MAX_PALETTE
        || raw_count > volume
        || command_count > volume
        || name_bytes > MAX_DISPLAY
    {
        return Err(err("ICBUILD header has invalid section counts"));
    }
    Ok(Header {
        dimensions,
        source_origin,
        volume,
        palette_count,
        raw_count,
        command_count,
        name_bytes,
    })
}

pub(crate) fn parse_ibuild(source: &[u8]) -> Result<IrIBuild, ParseError> {
    if source.len() < HEADER_SIZE + TRAILER_SIZE || source.len() > MAX_FILE_SIZE {
        return Err(err("ICBUILD file size is outside the supported range"));
    }
    let header = read_header(&source[..HEADER_SIZE])?;
    let payload = &source[HEADER_SIZE..source.len() - TRAILER_SIZE];
    let mut trailer = Input::new(&source[source.len() - TRAILER_SIZE..]);
    trailer.sig(TRAILER_MAGIC)?;
    if trailer.u64()? != payload.len() as u64 {
        return Err(err("ICBUILD payload length does not match the file"));
    }
    if crc32_ieee(payload) != trailer.u32()? {
        return Err(err("ICBUILD checksum mismatch"));
    }
    let required = 4u64
        .checked_add(header.name_bytes as u64)
        .and_then(|v| v.checked_add((header.palette_count as u64).checked_mul(5)?))
        .and_then(|v| v.checked_add(header.raw_count.checked_mul(MIN_RAW_RECORD)?))
        .and_then(|v| v.checked_add(header.command_count.checked_mul(MIN_COMMAND_RECORD)?))
        .and_then(|v| v.checked_add(header.volume.checked_mul(2)?))
        .ok_or_else(|| err("ICBUILD section counts exceed the payload"))?;
    if required > payload.len() as u64 {
        return Err(err("ICBUILD section counts exceed the payload"));
    }

    let mut input = Input::new(payload);
    let name = input.text(header.name_bytes, false)?;
    if name.len() != header.name_bytes as usize {
        return Err(err("ICBUILD name length does not match the header"));
    }
    let mut palette = Vec::with_capacity(header.palette_count as usize);
    for _ in 0..header.palette_count {
        palette.push(input.text(MAX_STATE, true)?);
    }
    if palette[0].as_slice() != b"minecraft:air" {
        return Err(err("ICBUILD palette lacks its air entry"));
    }

    struct RawOwned {
        position: [i32; 3],
        aux: u16,
        legacy_id: i32,
        identifier: Vec<u8>,
        state_json: Vec<u8>,
        entity_json: Vec<u8>,
    }
    struct CmdOwned {
        position: [i32; 3],
        mode: u16,
        flags: u8,
        tick_delay: i32,
        command: Vec<u8>,
        last_output: Vec<u8>,
        name: Vec<u8>,
        filtered_name: Vec<u8>,
    }

    let bitset_len = ((header.volume as usize) + 7) >> 3;
    let mut raw_owned = Vec::with_capacity(header.raw_count as usize);
    if header.raw_count > 0 {
        let mut seen = vec![0u8; bitset_len];
        let mut raw_bytes = 0usize;
        for _ in 0..header.raw_count {
            let position = input.pos()?;
            mark_unique(&mut seen, header.dimensions, position)?;
            let aux = input.u16()?;
            let legacy_id = input.i32()?;
            let identifier = input.text(MAX_IDENTIFIER, true)?;
            let state_json = input.text(MAX_STATE, false)?;
            let entity_json = input.text(MAX_ENTITY, false)?;
            let sz = identifier.len() + state_json.len() + entity_json.len();
            if sz > MAX_RAW - raw_bytes {
                return Err(err("ICBUILD raw block payload exceeds the limit"));
            }
            raw_bytes += sz;
            raw_owned.push(RawOwned {
                position, aux, legacy_id, identifier, state_json, entity_json,
            });
        }
    }

    let mut cmd_owned = Vec::with_capacity(header.command_count as usize);
    if header.command_count > 0 {
        let mut seen = vec![0u8; bitset_len];
        for _ in 0..header.command_count {
            let position = input.pos()?;
            mark_unique(&mut seen, header.dimensions, position)?;
            let mode = input.u16()?;
            let flags = input.u8()?;
            let reserved = input.u8()?;
            let tick_delay = input.i32()?;
            if mode > 2 || tick_delay < 0 || reserved != 0 {
                return Err(err("ICBUILD command block fields are invalid"));
            }
            let command = input.text(MAX_COMMAND, false)?;
            let last_output = input.text(MAX_COMMAND, false)?;
            let cmd_name = input.text(MAX_COMMAND, false)?;
            let filtered_name = input.text(MAX_COMMAND, false)?;
            cmd_owned.push(CmdOwned {
                position, mode, flags, tick_delay, command, last_output, name: cmd_name, filtered_name,
            });
        }
    }

    if input.len() != (header.volume as usize) * 2 {
        return Err(err("ICBUILD index array length does not match the volume"));
    }
    let mut indices = Vec::with_capacity(header.volume as usize);
    for _ in 0..header.volume {
        let id = input.u16()?;
        if (id as u32) >= header.palette_count {
            return Err(err("ICBUILD voxel references an invalid palette index"));
        }
        indices.push(id);
    }

    let palette_raw: Vec<IrBytes> = palette.into_iter().map(IrBytes::from_vec).collect();
    let raw_blocks: Vec<IrIBuildRawBlock> = raw_owned.into_iter().map(|b| IrIBuildRawBlock {
        position: b.position,
        aux: b.aux,
        legacy_id: b.legacy_id,
        identifier: IrBytes::from_vec(b.identifier),
        state_json: IrBytes::from_vec(b.state_json),
        entity_json: IrBytes::from_vec(b.entity_json),
    }).collect();
    let commands: Vec<IrIBuildCommandBlock> = cmd_owned.into_iter().map(|c| IrIBuildCommandBlock {
        position: c.position,
        mode: c.mode,
        flags: c.flags,
        tick_delay: c.tick_delay,
        command: IrBytes::from_vec(c.command),
        last_output: IrBytes::from_vec(c.last_output),
        name: IrBytes::from_vec(c.name),
        filtered_name: IrBytes::from_vec(c.filtered_name),
    }).collect();
    let (palette_ptr, palette_len, palette_cap) = vec_into_raw_parts(palette_raw);
    let (raw_ptr, raw_len, raw_cap) = vec_into_raw_parts(raw_blocks);
    let (commands_ptr, commands_len, commands_cap) = vec_into_raw_parts(commands);
    let (indices_ptr, indices_len, indices_cap) = vec_into_raw_parts(indices);
    Ok(IrIBuild {
        dimensions: header.dimensions,
        source_origin: header.source_origin,
        name: IrBytes::from_vec(name),
        palette_ptr, palette_len, palette_cap,
        raw_ptr, raw_len, raw_cap,
        commands_ptr, commands_len, commands_cap,
        indices_ptr, indices_len, indices_cap,
    })
}

#[no_mangle]
pub unsafe extern "C" fn ir_ibuild_parse(
    data: *const u8,
    len: usize,
    out: *mut IrIBuild,
    err_out: *mut IrError,
) -> bool {
    match parse_ibuild(slice_from_raw(data, len)) {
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
pub unsafe extern "C" fn ir_ibuild_free(doc: *mut IrIBuild) {
    if doc.is_null() {
        return;
    }
    let d = &mut *doc;
    crate::ir_bytes_free(std::mem::replace(&mut d.name, IrBytes::empty()));
    if !d.palette_ptr.is_null() && d.palette_cap > 0 {
        for item in Vec::from_raw_parts(d.palette_ptr, d.palette_len, d.palette_cap) {
            crate::ir_bytes_free(item);
        }
    }
    if !d.raw_ptr.is_null() && d.raw_cap > 0 {
        for item in Vec::from_raw_parts(d.raw_ptr, d.raw_len, d.raw_cap) {
            crate::ir_bytes_free(item.identifier);
            crate::ir_bytes_free(item.state_json);
            crate::ir_bytes_free(item.entity_json);
        }
    }
    if !d.commands_ptr.is_null() && d.commands_cap > 0 {
        for item in Vec::from_raw_parts(d.commands_ptr, d.commands_len, d.commands_cap) {
            crate::ir_bytes_free(item.command);
            crate::ir_bytes_free(item.last_output);
            crate::ir_bytes_free(item.name);
            crate::ir_bytes_free(item.filtered_name);
        }
    }
    drop_raw_vec(d.indices_ptr, d.indices_len, d.indices_cap);
    *d = std::mem::zeroed();
}
