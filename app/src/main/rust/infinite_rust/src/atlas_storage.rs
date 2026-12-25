use crate::{drop_raw_vec, slice_from_raw, vec_into_raw_parts, write_error, IrBytes, IrError, ParseError};
use std::collections::HashSet;
use std::ptr;

const HISTORY_MAGIC: u32 = 0x3141_544d;
const FIRST_VERSION: u32 = 1;
const HISTORY_VERSION: u32 = 2;
const WORLD_LIMIT: i32 = 30_000_000;
const HEIGHT_LIMIT: i32 = 2048;
const NO_OBJECT: i32 = i32::MIN;
const LAYER_LIMIT: usize = 260;
const CELL_LIMIT: usize = 262_144;
const DETAIL_LIMIT: usize = 1536;
const MAX_TERRAIN: u8 = 20;

fn corrupt() -> ParseError {
    ParseError::new("atlas_history_invalid", "探险图志地形文件损坏")
}

#[repr(C)]
pub struct IrAtlasTile {
    pub x: i32,
    pub z: i32,
    pub y: i32,
    pub object: i32,
    pub flags: u32,
    pub material: u8,
    pub seen: u64,
}

#[repr(C)]
pub struct IrAtlasStep {
    pub x: i32,
    pub z: i32,
    pub y: i32,
}

#[repr(C)]
pub struct IrAtlasDetail {
    pub x: i32,
    pub z: i32,
    pub ys: [i32; 4],
    pub materials: [u8; 4],
}

#[repr(C)]
pub struct IrAtlasLayer {
    pub id: i32,
    pub ticks: u64,
    pub tiles_ptr: *mut IrAtlasTile,
    pub tiles_len: usize,
    pub tiles_cap: usize,
    pub steps_ptr: *mut IrAtlasStep,
    pub steps_len: usize,
    pub steps_cap: usize,
    pub details_ptr: *mut IrAtlasDetail,
    pub details_len: usize,
    pub details_cap: usize,
}

#[repr(C)]
pub struct IrAtlasHistory {
    pub layers_ptr: *mut IrAtlasLayer,
    pub layers_len: usize,
    pub layers_cap: usize,
}

#[repr(C)]
pub struct IrAtlasLayerView {
    pub id: i32,
    pub ticks: u64,
    pub tiles_ptr: *const IrAtlasTile,
    pub tiles_len: usize,
    pub steps_ptr: *const IrAtlasStep,
    pub steps_len: usize,
    pub details_ptr: *const IrAtlasDetail,
    pub details_len: usize,
}

#[repr(C)]
pub struct IrAtlasHistoryView {
    pub layers_ptr: *const IrAtlasLayerView,
    pub layers_len: usize,
}

struct Cursor<'a> {
    data: &'a [u8],
    pos: usize,
}

impl<'a> Cursor<'a> {
    fn take(&mut self, n: usize) -> Result<&'a [u8], ParseError> {
        let end = self.pos.checked_add(n).ok_or_else(corrupt)?;
        if end > self.data.len() {
            return Err(corrupt());
        }
        let slice = &self.data[self.pos..end];
        self.pos = end;
        Ok(slice)
    }

    fn u8(&mut self) -> Result<u8, ParseError> {
        Ok(self.take(1)?[0])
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
        Ok(u64::from_le_bytes([
            b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7],
        ]))
    }

    fn count(&mut self, limit: usize) -> Result<usize, ParseError> {
        let n = self.u32()? as usize;
        if n > limit {
            return Err(corrupt());
        }
        Ok(n)
    }

    fn terrain(&mut self) -> Result<u8, ParseError> {
        let v = self.u8()?;
        if v > MAX_TERRAIN {
            return Err(corrupt());
        }
        Ok(v)
    }

    fn height(&mut self) -> Result<i32, ParseError> {
        let y = self.i32()?;
        if !(-HEIGHT_LIMIT..=HEIGHT_LIMIT).contains(&y) {
            return Err(corrupt());
        }
        Ok(y)
    }

    fn point(&mut self) -> Result<(i32, i32), ParseError> {
        let x = self.i32()?;
        let z = self.i32()?;
        if !(-WORLD_LIMIT..=WORLD_LIMIT).contains(&x) || !(-WORLD_LIMIT..=WORLD_LIMIT).contains(&z)
        {
            return Err(corrupt());
        }
        Ok((x, z))
    }
}

fn parse_tiles(cur: &mut Cursor<'_>, layer_ticks: u64) -> Result<Vec<IrAtlasTile>, ParseError> {
    let count = cur.count(CELL_LIMIT)?;
    // Serialized tile layout is x, z, y, object, flags (5*4B) + material (1B) + seen (8B) = 29 bytes.
    let min_bytes = count.checked_mul(29).ok_or_else(corrupt)?;
    if cur.data.len() - cur.pos < min_bytes {
        return Err(corrupt());
    }
    let mut seen_pts = HashSet::with_capacity(count);
    let mut tiles = Vec::with_capacity(count);
    for _ in 0..count {
        let (x, z) = cur.point()?;
        let y = cur.height()?;
        let object = cur.i32()?;
        if object != NO_OBJECT && !(-HEIGHT_LIMIT..=HEIGHT_LIMIT).contains(&object) {
            return Err(corrupt());
        }
        let flags = cur.u32()?;
        let material = cur.terrain()?;
        let seen = cur.u64()?;
        if seen > layer_ticks || !seen_pts.insert((x, z)) {
            return Err(corrupt());
        }
        tiles.push(IrAtlasTile {
            x,
            z,
            y,
            object,
            flags,
            material,
            seen,
        });
    }
    Ok(tiles)
}

fn parse_steps(cur: &mut Cursor<'_>) -> Result<Vec<IrAtlasStep>, ParseError> {
    let count = cur.count(CELL_LIMIT)?;
    let min_bytes = count.checked_mul(12).ok_or_else(corrupt)?;
    if cur.data.len() - cur.pos < min_bytes {
        return Err(corrupt());
    }
    let mut seen_pts = HashSet::with_capacity(count);
    let mut steps = Vec::with_capacity(count);
    for _ in 0..count {
        let (x, z) = cur.point()?;
        let y = cur.height()?;
        if !seen_pts.insert((x, z)) {
            return Err(corrupt());
        }
        steps.push(IrAtlasStep { x, z, y });
    }
    Ok(steps)
}

fn parse_details(cur: &mut Cursor<'_>) -> Result<Vec<IrAtlasDetail>, ParseError> {
    let count = cur.count(DETAIL_LIMIT)?;
    let min_bytes = count.checked_mul(28).ok_or_else(corrupt)?;
    if cur.data.len() - cur.pos < min_bytes {
        return Err(corrupt());
    }
    let mut seen_pts = HashSet::with_capacity(count);
    let mut details = Vec::with_capacity(count);
    for _ in 0..count {
        let (x, z) = cur.point()?;
        let mut ys = [0i32; 4];
        let mut materials = [0u8; 4];
        for i in 0..4 {
            ys[i] = cur.height()?;
            materials[i] = cur.terrain()?;
        }
        if !seen_pts.insert((x, z)) {
            return Err(corrupt());
        }
        details.push(IrAtlasDetail {
            x,
            z,
            ys,
            materials,
        });
    }
    Ok(details)
}

fn parse_history(data: &[u8]) -> Result<IrAtlasHistory, ParseError> {
    let mut cur = Cursor { data, pos: 0 };
    if cur.u32()? != HISTORY_MAGIC {
        return Err(corrupt());
    }
    let version = cur.u32()?;
    if version != FIRST_VERSION && version != HISTORY_VERSION {
        return Err(corrupt());
    }
    let count = cur.count(LAYER_LIMIT)?;
    let mut seen_layers = HashSet::with_capacity(count);
    let mut parsed_layers = Vec::with_capacity(count);
    for _ in 0..count {
        let id = cur.i32()?;
        if !seen_layers.insert(id) {
            return Err(corrupt());
        }
        let ticks = cur.u64()?;
        let tiles = parse_tiles(&mut cur, ticks)?;
        let steps = parse_steps(&mut cur)?;
        let details = if version == HISTORY_VERSION {
            parse_details(&mut cur)?
        } else {
            Vec::new()
        };
        parsed_layers.push((id, ticks, tiles, steps, details));
    }
    if cur.pos != data.len() {
        return Err(corrupt());
    }
    let layers: Vec<IrAtlasLayer> = parsed_layers
        .into_iter()
        .map(|(id, ticks, tiles, steps, details)| {
            let (tiles_ptr, tiles_len, tiles_cap) = vec_into_raw_parts(tiles);
            let (steps_ptr, steps_len, steps_cap) = vec_into_raw_parts(steps);
            let (details_ptr, details_len, details_cap) = vec_into_raw_parts(details);
            IrAtlasLayer {
                id,
                ticks,
                tiles_ptr,
                tiles_len,
                tiles_cap,
                steps_ptr,
                steps_len,
                steps_cap,
                details_ptr,
                details_len,
                details_cap,
            }
        })
        .collect();
    let (layers_ptr, layers_len, layers_cap) = vec_into_raw_parts(layers);
    Ok(IrAtlasHistory {
        layers_ptr,
        layers_len,
        layers_cap,
    })
}

unsafe fn write_history(view: &IrAtlasHistoryView) -> Result<Vec<u8>, ParseError> {
    let layers = if view.layers_len == 0 {
        &[]
    } else {
        std::slice::from_raw_parts(view.layers_ptr, view.layers_len)
    };
    if layers.len() > LAYER_LIMIT {
        return Err(corrupt());
    }
    let mut out = Vec::with_capacity(12 + layers.len() * 64);
    out.extend_from_slice(&HISTORY_MAGIC.to_le_bytes());
    out.extend_from_slice(&HISTORY_VERSION.to_le_bytes());
    out.extend_from_slice(&(layers.len() as u32).to_le_bytes());
    for layer in layers {
        let tiles = if layer.tiles_len == 0 {
            &[]
        } else {
            std::slice::from_raw_parts(layer.tiles_ptr, layer.tiles_len)
        };
        let steps = if layer.steps_len == 0 {
            &[]
        } else {
            std::slice::from_raw_parts(layer.steps_ptr, layer.steps_len)
        };
        let details = if layer.details_len == 0 {
            &[]
        } else {
            std::slice::from_raw_parts(layer.details_ptr, layer.details_len)
        };
        if tiles.len() > CELL_LIMIT || steps.len() > CELL_LIMIT || details.len() > DETAIL_LIMIT {
            return Err(corrupt());
        }
        out.extend_from_slice(&layer.id.to_le_bytes());
        out.extend_from_slice(&layer.ticks.to_le_bytes());
        out.extend_from_slice(&(tiles.len() as u32).to_le_bytes());
        for t in tiles {
            out.extend_from_slice(&t.x.to_le_bytes());
            out.extend_from_slice(&t.z.to_le_bytes());
            out.extend_from_slice(&t.y.to_le_bytes());
            out.extend_from_slice(&t.object.to_le_bytes());
            out.extend_from_slice(&t.flags.to_le_bytes());
            out.push(t.material);
            out.extend_from_slice(&t.seen.to_le_bytes());
        }
        out.extend_from_slice(&(steps.len() as u32).to_le_bytes());
        for s in steps {
            out.extend_from_slice(&s.x.to_le_bytes());
            out.extend_from_slice(&s.z.to_le_bytes());
            out.extend_from_slice(&s.y.to_le_bytes());
        }
        out.extend_from_slice(&(details.len() as u32).to_le_bytes());
        for d in details {
            out.extend_from_slice(&d.x.to_le_bytes());
            out.extend_from_slice(&d.z.to_le_bytes());
            for i in 0..4 {
                out.extend_from_slice(&d.ys[i].to_le_bytes());
                out.push(d.materials[i]);
            }
        }
    }
    Ok(out)
}

#[no_mangle]
pub unsafe extern "C" fn ir_atlas_parse_history(
    data: *const u8,
    len: usize,
    out: *mut IrAtlasHistory,
    err_out: *mut IrError,
) -> bool {
    let slice = slice_from_raw(data, len);
    match parse_history(slice) {
        Ok(history) => {
            *out = history;
            true
        }
        Err(f) => {
            write_error(err_out, &f);
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_atlas_history_free(history: *mut IrAtlasHistory) {
    if history.is_null() {
        return;
    }
    let h = &mut *history;
    if !h.layers_ptr.is_null() {
        let layers = std::slice::from_raw_parts_mut(h.layers_ptr, h.layers_len);
        for layer in layers {
            drop_raw_vec(layer.tiles_ptr, layer.tiles_len, layer.tiles_cap);
            drop_raw_vec(layer.steps_ptr, layer.steps_len, layer.steps_cap);
            drop_raw_vec(layer.details_ptr, layer.details_len, layer.details_cap);
        }
    }
    drop_raw_vec(h.layers_ptr, h.layers_len, h.layers_cap);
    h.layers_ptr = ptr::null_mut();
    h.layers_len = 0;
    h.layers_cap = 0;
}

#[no_mangle]
pub unsafe extern "C" fn ir_atlas_write_history(
    view: *const IrAtlasHistoryView,
    out: *mut IrBytes,
    err_out: *mut IrError,
) -> bool {
    match write_history(&*view) {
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
