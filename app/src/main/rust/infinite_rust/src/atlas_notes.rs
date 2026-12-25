use crate::ibuild::{crc32_ieee, IrSlice};
use crate::{drop_raw_vec, slice_from_raw, vec_into_raw_parts, write_error, IrBytes, IrError, ParseError};
use std::collections::HashSet;
use std::ptr;

const NOTE_MAGIC: &[u8; 4] = b"MATM";
const ICON_MAGIC: &[u8; 4] = b"MATI";
const CLUE_MAGIC: &[u8; 4] = b"MACL";
const VERSION: u32 = 1;
const REVISION_LIMIT: u64 = (1u64 << 53) - 1;
const UUID_BYTES: usize = 36;
const NAME_LIMIT: usize = 40;
const ICON_BYTES: usize = 24;
const HEADER_BYTES: usize = 20;
const CHECKSUM_BYTES: usize = 4;
const MARKER_LIMIT: usize = 512;
const MARKER_MAX_RECORD: usize = UUID_BYTES + 8 + 16 + 3 + 4 * NAME_LIMIT + ICON_BYTES;
const NOTE_FILE_LIMIT: usize = HEADER_BYTES + MARKER_MAX_RECORD * MARKER_LIMIT + CHECKSUM_BYTES;
const ICON_LIMIT: usize = 128;
const ICON_PIXELS: usize = 16 * 16;
const ICON_FILE_LIMIT: usize = HEADER_BYTES + ICON_LIMIT * ICON_PIXELS * 4 + CHECKSUM_BYTES;
const CLUE_HEADER: usize = 12;
const CLUE_LIMIT: usize = 512;
const CLUE_RECORD_BYTES: usize = 20;
const CLUE_FILE_LIMIT: usize = CLUE_HEADER + CLUE_LIMIT * CLUE_RECORD_BYTES + CHECKSUM_BYTES;
const WORLD_LIMIT: i32 = 30_000_000;
const HEIGHT_LIMIT: i32 = 2048;
const SURFACE: i32 = 10000;
const END_ISLANDS: i32 = 10002;
const NETHER_ROOF: i32 = 10003;
const BAND_HEIGHT: i32 = 16;
const BASE_RADIUS: i32 = 64;
const MAX_RADIUS: i32 = BASE_RADIUS << 4;
const ALPHA_MASK: u32 = 0xff00_0000;

const BUILTIN_ICONS: &[&str] = &[
    "flag", "home", "camp", "mine", "danger", "star", "castle", "watchtower", "windmill",
    "workshop", "warehouse", "town_hall", "farm", "greenhouse", "stable", "livestock_barn",
    "mob_farm", "villager_trading", "bridge", "dock", "lighthouse", "nether_portal", "nether_hub",
    "minecart_station", "spawn", "player_shop", "post_office", "library", "inn", "event_hall",
    "enchanting", "brewing", "arena", "treehouse", "mushroom_house", "underwater_base",
];

const CLUE_KINDS: &[i32] = &[14, 15, 17, 18, 19, 20, 21, 22, 23, 24];

#[repr(C)]
pub struct IrAtlasMarker {
    pub id: IrBytes,
    pub name: IrBytes,
    pub icon: IrBytes,
    pub version: u64,
    pub x: i32,
    pub y: i32,
    pub z: i32,
    pub layer: i32,
}

#[repr(C)]
pub struct IrAtlasNotes {
    pub revision: u64,
    pub markers_ptr: *mut IrAtlasMarker,
    pub markers_len: usize,
    pub markers_cap: usize,
}

#[repr(C)]
pub struct IrAtlasMarkerView {
    pub id: IrSlice,
    pub name: IrSlice,
    pub icon: IrSlice,
    pub version: u64,
    pub x: i32,
    pub y: i32,
    pub z: i32,
    pub layer: i32,
}

#[repr(C)]
pub struct IrAtlasNotesView {
    pub revision: u64,
    pub markers_ptr: *const IrAtlasMarkerView,
    pub markers_len: usize,
}

#[repr(C)]
pub struct IrAtlasIcons {
    pub revision: u64,
    pub pixels_ptr: *mut u32,
    pub image_count: usize,
    pub pixels_cap: usize,
}

#[repr(C)]
#[derive(Clone, Copy, PartialEq, Eq, Hash)]
pub struct IrAtlasClue {
    pub x: i32,
    pub z: i32,
    pub dimension: i32,
    pub radius: i32,
    pub kind: i32,
}

#[repr(C)]
pub struct IrAtlasClues {
    pub clues_ptr: *mut IrAtlasClue,
    pub clues_len: usize,
    pub clues_cap: usize,
}

fn note_err() -> ParseError {
    ParseError::new("atlas_marker_invalid", "探险图志标记格式错误")
}
fn icon_err() -> ParseError {
    ParseError::new("atlas_icon_invalid", "探险图志图徽格式错误")
}
fn clue_err() -> ParseError {
    ParseError::new("atlas_clue_invalid", "探险图志地图线索格式错误")
}

struct Reader<'a> {
    data: &'a [u8],
    pos: usize,
    make_err: fn() -> ParseError,
}

impl<'a> Reader<'a> {
    fn take(&mut self, n: usize) -> Result<&'a [u8], ParseError> {
        let end = self.pos.checked_add(n).ok_or_else(self.make_err)?;
        if end > self.data.len() {
            return Err((self.make_err)());
        }
        let s = &self.data[self.pos..end];
        self.pos = end;
        Ok(s)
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
    fn finished(&self) -> bool {
        self.pos == self.data.len()
    }
}

fn verify_envelope<'a>(
    data: &'a [u8],
    min_header: usize,
    max_file: usize,
    make_err: fn() -> ParseError,
) -> Result<&'a [u8], ParseError> {
    if data.len() < min_header + CHECKSUM_BYTES || data.len() > max_file {
        return Err(make_err());
    }
    let payload = &data[..data.len() - CHECKSUM_BYTES];
    let tail = &data[payload.len()..];
    let expected = u32::from_le_bytes([tail[0], tail[1], tail[2], tail[3]]);
    if crc32_ieee(payload) != expected {
        return Err(make_err());
    }
    Ok(payload)
}

fn valid_uuid_v4(bytes: &[u8]) -> bool {
    if bytes.len() != UUID_BYTES || bytes[14] != b'4' || !matches!(bytes[19], b'8' | b'9' | b'a' | b'b') {
        return false;
    }
    for (i, &b) in bytes.iter().enumerate() {
        if matches!(i, 8 | 13 | 18 | 23) {
            if b != b'-' {
                return false;
            }
        } else if !matches!(b, b'0'..=b'9' | b'a'..=b'f') {
            return false;
        }
    }
    true
}

fn valid_icon(bytes: &[u8]) -> bool {
    let Ok(key) = std::str::from_utf8(bytes) else {
        return false;
    };
    if let Some(rest) = key.strip_prefix("custom-") {
        if rest.is_empty() || rest.starts_with('0') || !rest.bytes().all(|b| b.is_ascii_digit()) {
            return false;
        }
        return matches!(rest.parse::<usize>(), Ok(n) if n > 0 && n <= ICON_LIMIT);
    }
    BUILTIN_ICONS.contains(&key)
}

fn valid_name(bytes: &[u8]) -> bool {
    let Ok(text) = std::str::from_utf8(bytes) else {
        return false;
    };
    let mut count = 0usize;
    let mut ink = false;
    for ch in text.chars() {
        let code = ch as u32;
        if code < 0x20 || (0x7f..=0x9f).contains(&code) || code == 0x2028 || code == 0x2029 {
            return false;
        }
        let space = matches!(code, 0x20 | 0xa0 | 0x1680 | 0x2000..=0x200a | 0x202f | 0x205f | 0x3000);
        if !space {
            ink = true;
        }
        count += 1;
        if count > NAME_LIMIT {
            return false;
        }
    }
    ink
}

fn valid_layer(dimension: i32, layer: i32) -> bool {
    if dimension == 0 {
        return layer == SURFACE;
    }
    if dimension == 2 {
        return layer == END_ISLANDS;
    }
    if dimension == 1 {
        let bands = HEIGHT_LIMIT / BAND_HEIGHT;
        return layer == NETHER_ROOF || (-bands..bands).contains(&layer);
    }
    false
}

fn parse_notes(data: &[u8], dimension: i32) -> Result<IrAtlasNotes, ParseError> {
    let payload = verify_envelope(data, HEADER_BYTES, NOTE_FILE_LIMIT, note_err)?;
    let mut r = Reader { data: payload, pos: 0, make_err: note_err };
    if r.take(4)? != NOTE_MAGIC || r.u32()? != VERSION {
        return Err(note_err());
    }
    let revision = r.u64()?;
    let count = r.u32()? as usize;
    if revision == 0 || revision > REVISION_LIMIT || count > MARKER_LIMIT {
        return Err(note_err());
    }
    let mut ids: HashSet<&[u8]> = HashSet::with_capacity(count);
    let mut parsed = Vec::with_capacity(count);
    for _ in 0..count {
        let id = r.take(UUID_BYTES)?;
        let version = r.u64()?;
        let x = r.i32()?;
        let y = r.i32()?;
        let z = r.i32()?;
        let layer = r.i32()?;
        let name_len = r.u16()? as usize;
        let icon_len = r.u8()? as usize;
        let name = r.take(name_len)?;
        let icon = r.take(icon_len)?;
        if !valid_uuid_v4(id)
            || !valid_name(name)
            || !valid_icon(icon)
            || !(-WORLD_LIMIT..=WORLD_LIMIT).contains(&x)
            || !(-WORLD_LIMIT..=WORLD_LIMIT).contains(&z)
            || !(-HEIGHT_LIMIT..HEIGHT_LIMIT).contains(&y)
            || !valid_layer(dimension, layer)
            || version == 0
            || version > revision
            || !ids.insert(id)
        {
            return Err(note_err());
        }
        parsed.push((id, name, icon, version, x, y, z, layer));
    }
    if !r.finished() {
        return Err(note_err());
    }
    let markers: Vec<IrAtlasMarker> = parsed
        .into_iter()
        .map(|(id, name, icon, version, x, y, z, layer)| IrAtlasMarker {
            id: IrBytes::from_vec(id.to_vec()),
            name: IrBytes::from_vec(name.to_vec()),
            icon: IrBytes::from_vec(icon.to_vec()),
            version,
            x,
            y,
            z,
            layer,
        })
        .collect();
    let (markers_ptr, markers_len, markers_cap) = vec_into_raw_parts(markers);
    Ok(IrAtlasNotes { revision, markers_ptr, markers_len, markers_cap })
}

unsafe fn write_notes(view: &IrAtlasNotesView) -> Result<Vec<u8>, ParseError> {
    let markers = if view.markers_len == 0 {
        &[]
    } else {
        std::slice::from_raw_parts(view.markers_ptr, view.markers_len)
    };
    if markers.len() > MARKER_LIMIT {
        return Err(note_err());
    }
    let mut out = Vec::with_capacity(HEADER_BYTES + markers.len() * 80 + CHECKSUM_BYTES);
    out.extend_from_slice(NOTE_MAGIC);
    out.extend_from_slice(&VERSION.to_le_bytes());
    out.extend_from_slice(&view.revision.to_le_bytes());
    out.extend_from_slice(&(markers.len() as u32).to_le_bytes());
    for m in markers {
        let id = m.id.as_bytes();
        let name = m.name.as_bytes();
        let icon = m.icon.as_bytes();
        if id.len() != UUID_BYTES || name.len() > u16::MAX as usize || icon.len() > u8::MAX as usize {
            return Err(note_err());
        }
        out.extend_from_slice(id);
        out.extend_from_slice(&m.version.to_le_bytes());
        out.extend_from_slice(&m.x.to_le_bytes());
        out.extend_from_slice(&m.y.to_le_bytes());
        out.extend_from_slice(&m.z.to_le_bytes());
        out.extend_from_slice(&m.layer.to_le_bytes());
        out.extend_from_slice(&(name.len() as u16).to_le_bytes());
        out.push(icon.len() as u8);
        out.extend_from_slice(name);
        out.extend_from_slice(icon);
    }
    let crc = crc32_ieee(&out);
    out.extend_from_slice(&crc.to_le_bytes());
    Ok(out)
}

fn parse_icons(data: &[u8]) -> Result<IrAtlasIcons, ParseError> {
    let payload = verify_envelope(data, HEADER_BYTES, ICON_FILE_LIMIT, icon_err)?;
    let mut r = Reader { data: payload, pos: 0, make_err: icon_err };
    if r.take(4)? != ICON_MAGIC || r.u32()? != VERSION {
        return Err(icon_err());
    }
    let revision = r.u64()?;
    let count = r.u32()? as usize;
    if revision == 0 || revision > REVISION_LIMIT || count > ICON_LIMIT {
        return Err(icon_err());
    }
    let expected_len = HEADER_BYTES + count * ICON_PIXELS * 4;
    if payload.len() != expected_len {
        return Err(icon_err());
    }
    let mut pixels = Vec::with_capacity(count * ICON_PIXELS);
    for _ in 0..count {
        let mut any_ink = false;
        for _ in 0..ICON_PIXELS {
            let raw = r.u32()?;
            let normalized = if (raw & ALPHA_MASK) == 0 { 0 } else { raw };
            if normalized != 0 {
                any_ink = true;
            }
            pixels.push(normalized);
        }
        if !any_ink {
            return Err(ParseError::new("blank_icon", "图标不能为空"));
        }
    }
    let (pixels_ptr, _len, pixels_cap) = vec_into_raw_parts(pixels);
    Ok(IrAtlasIcons { revision, pixels_ptr, image_count: count, pixels_cap })
}

fn write_icons(revision: u64, pixels: &[u32], image_count: usize) -> Result<Vec<u8>, ParseError> {
    if image_count > ICON_LIMIT || pixels.len() != image_count * ICON_PIXELS {
        return Err(icon_err());
    }
    let mut out = Vec::with_capacity(HEADER_BYTES + pixels.len() * 4 + CHECKSUM_BYTES);
    out.extend_from_slice(ICON_MAGIC);
    out.extend_from_slice(&VERSION.to_le_bytes());
    out.extend_from_slice(&revision.to_le_bytes());
    out.extend_from_slice(&(image_count as u32).to_le_bytes());
    for &px in pixels {
        out.extend_from_slice(&px.to_le_bytes());
    }
    let crc = crc32_ieee(&out);
    out.extend_from_slice(&crc.to_le_bytes());
    Ok(out)
}

fn parse_clues(data: &[u8]) -> Result<IrAtlasClues, ParseError> {
    let payload = verify_envelope(data, CLUE_HEADER, CLUE_FILE_LIMIT, clue_err)?;
    let mut r = Reader { data: payload, pos: 0, make_err: clue_err };
    if r.take(4)? != CLUE_MAGIC || r.u32()? != VERSION {
        return Err(clue_err());
    }
    let count = r.u32()? as usize;
    if count > CLUE_LIMIT || payload.len() != CLUE_HEADER + count * CLUE_RECORD_BYTES {
        return Err(clue_err());
    }
    let mut seen = HashSet::with_capacity(count);
    let mut clues = Vec::with_capacity(count);
    for _ in 0..count {
        let clue = IrAtlasClue {
            x: r.i32()?,
            z: r.i32()?,
            dimension: r.i32()?,
            radius: r.i32()?,
            kind: r.i32()?,
        };
        if !(-WORLD_LIMIT..=WORLD_LIMIT).contains(&clue.x)
            || !(-WORLD_LIMIT..=WORLD_LIMIT).contains(&clue.z)
            || !(0..=2).contains(&clue.dimension)
            || !CLUE_KINDS.contains(&clue.kind)
            || !(BASE_RADIUS..=MAX_RADIUS).contains(&clue.radius)
            || !(clue.radius as u32).is_power_of_two()
            || !seen.insert(clue)
        {
            return Err(clue_err());
        }
        clues.push(clue);
    }
    let (clues_ptr, clues_len, clues_cap) = vec_into_raw_parts(clues);
    Ok(IrAtlasClues { clues_ptr, clues_len, clues_cap })
}

fn write_clues(clues: &[IrAtlasClue]) -> Result<Vec<u8>, ParseError> {
    if clues.len() > CLUE_LIMIT {
        return Err(clue_err());
    }
    let mut out = Vec::with_capacity(CLUE_HEADER + clues.len() * CLUE_RECORD_BYTES + CHECKSUM_BYTES);
    out.extend_from_slice(CLUE_MAGIC);
    out.extend_from_slice(&VERSION.to_le_bytes());
    out.extend_from_slice(&(clues.len() as u32).to_le_bytes());
    for c in clues {
        out.extend_from_slice(&c.x.to_le_bytes());
        out.extend_from_slice(&c.z.to_le_bytes());
        out.extend_from_slice(&c.dimension.to_le_bytes());
        out.extend_from_slice(&c.radius.to_le_bytes());
        out.extend_from_slice(&c.kind.to_le_bytes());
    }
    let crc = crc32_ieee(&out);
    out.extend_from_slice(&crc.to_le_bytes());
    Ok(out)
}

#[no_mangle]
pub unsafe extern "C" fn ir_atlas_parse_notes(
    data: *const u8, len: usize, dimension: i32, out: *mut IrAtlasNotes, err_out: *mut IrError,
) -> bool {
    match parse_notes(slice_from_raw(data, len), dimension) {
        Ok(v) => { *out = v; true }
        Err(f) => { write_error(err_out, &f); false }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_atlas_notes_free(notes: *mut IrAtlasNotes) {
    if notes.is_null() { return; }
    let n = &mut *notes;
    if !n.markers_ptr.is_null() {
        for m in std::slice::from_raw_parts_mut(n.markers_ptr, n.markers_len) {
            drop_raw_vec(m.id.ptr, m.id.len, m.id.cap);
            drop_raw_vec(m.name.ptr, m.name.len, m.name.cap);
            drop_raw_vec(m.icon.ptr, m.icon.len, m.icon.cap);
        }
    }
    drop_raw_vec(n.markers_ptr, n.markers_len, n.markers_cap);
    n.markers_ptr = ptr::null_mut();
    n.markers_len = 0;
    n.markers_cap = 0;
}

#[no_mangle]
pub unsafe extern "C" fn ir_atlas_write_notes(
    view: *const IrAtlasNotesView, out: *mut IrBytes, err_out: *mut IrError,
) -> bool {
    match write_notes(&*view) {
        Ok(b) => { *out = IrBytes::from_vec(b); true }
        Err(f) => { write_error(err_out, &f); false }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_atlas_parse_icons(
    data: *const u8, len: usize, out: *mut IrAtlasIcons, err_out: *mut IrError,
) -> bool {
    match parse_icons(slice_from_raw(data, len)) {
        Ok(v) => { *out = v; true }
        Err(f) => { write_error(err_out, &f); false }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_atlas_icons_free(icons: *mut IrAtlasIcons) {
    if icons.is_null() { return; }
    let g = &mut *icons;
    drop_raw_vec(g.pixels_ptr, g.image_count * ICON_PIXELS, g.pixels_cap);
    g.pixels_ptr = ptr::null_mut();
    g.image_count = 0;
    g.pixels_cap = 0;
}

#[no_mangle]
pub unsafe extern "C" fn ir_atlas_write_icons(
    revision: u64, pixels_ptr: *const u32, image_count: usize, out: *mut IrBytes, err_out: *mut IrError,
) -> bool {
    let slice = if image_count == 0 { &[] } else { std::slice::from_raw_parts(pixels_ptr, image_count * ICON_PIXELS) };
    match write_icons(revision, slice, image_count) {
        Ok(b) => { *out = IrBytes::from_vec(b); true }
        Err(f) => { write_error(err_out, &f); false }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_atlas_parse_clues(
    data: *const u8, len: usize, out: *mut IrAtlasClues, err_out: *mut IrError,
) -> bool {
    match parse_clues(slice_from_raw(data, len)) {
        Ok(v) => { *out = v; true }
        Err(f) => { write_error(err_out, &f); false }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_atlas_clues_free(clues: *mut IrAtlasClues) {
    if clues.is_null() { return; }
    let c = &mut *clues;
    drop_raw_vec(c.clues_ptr, c.clues_len, c.clues_cap);
    c.clues_ptr = ptr::null_mut();
    c.clues_len = 0;
    c.clues_cap = 0;
}

#[no_mangle]
pub unsafe extern "C" fn ir_atlas_write_clues(
    clues_ptr: *const IrAtlasClue, clues_len: usize, out: *mut IrBytes, err_out: *mut IrError,
) -> bool {
    let slice = if clues_len == 0 { &[] } else { std::slice::from_raw_parts(clues_ptr, clues_len) };
    match write_clues(slice) {
        Ok(b) => { *out = IrBytes::from_vec(b); true }
        Err(f) => { write_error(err_out, &f); false }
    }
}
