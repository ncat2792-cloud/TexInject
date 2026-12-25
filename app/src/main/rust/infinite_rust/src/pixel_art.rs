use crate::ibuild::{IrIBuildRawBlockView, IrIBuildView, IrSlice};
use crate::ibuild_write::write_ibuild;
use crate::{drop_raw_vec, slice_from_raw, vec_into_raw_parts, write_error, IrBytes, IrError, ParseError};
use std::ptr;

const MAX_SIDE: usize = 512;
const BYTES_PER_PIXEL: usize = 4;
const VISIBLE_ALPHA: u8 = 128;
const MAX_COLOR: f32 = 255.0;

struct PaletteBlock {
    rgb: [u8; 3],
    name: &'static [u8],
    data: u8,
}

// Palette order resolves ties identically to the legacy converter.
const PALETTE: &[PaletteBlock] = &[
    PaletteBlock { rgb: [220, 220, 220], name: b"minecraft:wool", data: 0 },
    PaletteBlock { rgb: [186, 109, 44], name: b"minecraft:wool", data: 1 },
    PaletteBlock { rgb: [153, 65, 186], name: b"minecraft:wool", data: 2 },
    PaletteBlock { rgb: [88, 132, 186], name: b"minecraft:wool", data: 3 },
    PaletteBlock { rgb: [197, 197, 44], name: b"minecraft:wool", data: 4 },
    PaletteBlock { rgb: [109, 176, 21], name: b"minecraft:wool", data: 5 },
    PaletteBlock { rgb: [208, 109, 142], name: b"minecraft:wool", data: 6 },
    PaletteBlock { rgb: [65, 65, 65], name: b"minecraft:wool", data: 7 },
    PaletteBlock { rgb: [132, 132, 132], name: b"minecraft:wool", data: 8 },
    PaletteBlock { rgb: [65, 109, 132], name: b"minecraft:wool", data: 9 },
    PaletteBlock { rgb: [109, 54, 153], name: b"minecraft:wool", data: 10 },
    PaletteBlock { rgb: [44, 65, 153], name: b"minecraft:wool", data: 11 },
    PaletteBlock { rgb: [88, 65, 44], name: b"minecraft:wool", data: 12 },
    PaletteBlock { rgb: [88, 109, 44], name: b"minecraft:wool", data: 13 },
    PaletteBlock { rgb: [132, 44, 44], name: b"minecraft:wool", data: 14 },
    PaletteBlock { rgb: [21, 21, 21], name: b"minecraft:wool", data: 15 },
    PaletteBlock { rgb: [180, 152, 138], name: b"minecraft:stained_hardened_clay", data: 0 },
    PaletteBlock { rgb: [137, 70, 31], name: b"minecraft:stained_hardened_clay", data: 1 },
    PaletteBlock { rgb: [128, 75, 93], name: b"minecraft:stained_hardened_clay", data: 2 },
    PaletteBlock { rgb: [96, 93, 119], name: b"minecraft:stained_hardened_clay", data: 3 },
    PaletteBlock { rgb: [160, 114, 31], name: b"minecraft:stained_hardened_clay", data: 4 },
    PaletteBlock { rgb: [88, 100, 45], name: b"minecraft:stained_hardened_clay", data: 5 },
    PaletteBlock { rgb: [138, 66, 67], name: b"minecraft:stained_hardened_clay", data: 6 },
    PaletteBlock { rgb: [49, 35, 30], name: b"minecraft:stained_hardened_clay", data: 7 },
    PaletteBlock { rgb: [116, 92, 84], name: b"minecraft:stained_hardened_clay", data: 8 },
    PaletteBlock { rgb: [75, 79, 79], name: b"minecraft:stained_hardened_clay", data: 9 },
    PaletteBlock { rgb: [105, 62, 75], name: b"minecraft:stained_hardened_clay", data: 10 },
    PaletteBlock { rgb: [65, 53, 79], name: b"minecraft:stained_hardened_clay", data: 11 },
    PaletteBlock { rgb: [65, 43, 30], name: b"minecraft:stained_hardened_clay", data: 12 },
    PaletteBlock { rgb: [65, 70, 36], name: b"minecraft:stained_hardened_clay", data: 13 },
    PaletteBlock { rgb: [122, 51, 39], name: b"minecraft:stained_hardened_clay", data: 14 },
    PaletteBlock { rgb: [31, 18, 13], name: b"minecraft:stained_hardened_clay", data: 15 },
    PaletteBlock { rgb: [109, 153, 48], name: b"minecraft:grass_block", data: 0 },
    PaletteBlock { rgb: [213, 201, 140], name: b"minecraft:planks", data: 2 },
    PaletteBlock { rgb: [130, 94, 66], name: b"minecraft:planks", data: 3 },
    PaletteBlock { rgb: [123, 102, 62], name: b"minecraft:planks", data: 0 },
    PaletteBlock { rgb: [111, 74, 42], name: b"minecraft:planks", data: 1 },
    PaletteBlock { rgb: [220, 0, 0], name: b"minecraft:redstone_block", data: 0 },
    PaletteBlock { rgb: [144, 144, 144], name: b"minecraft:iron_block", data: 0 },
    PaletteBlock { rgb: [215, 205, 66], name: b"minecraft:gold_block", data: 0 },
    PaletteBlock { rgb: [79, 188, 183], name: b"minecraft:diamond_block", data: 0 },
    PaletteBlock { rgb: [63, 110, 220], name: b"minecraft:lapis_block", data: 0 },
    PaletteBlock { rgb: [0, 187, 50], name: b"minecraft:emerald_block", data: 0 },
    PaletteBlock { rgb: [220, 217, 211], name: b"minecraft:quartz_block", data: 0 },
    PaletteBlock { rgb: [96, 96, 96], name: b"minecraft:cobblestone", data: 0 },
    PaletteBlock { rgb: [96, 1, 0], name: b"minecraft:netherrack", data: 0 },
    PaletteBlock { rgb: [141, 144, 158], name: b"minecraft:clay", data: 0 },
    PaletteBlock { rgb: [138, 138, 220], name: b"minecraft:ice", data: 0 },
    PaletteBlock { rgb: [0, 106, 0], name: b"minecraft:leaves", data: 0 },
    PaletteBlock { rgb: [55, 55, 220], name: b"minecraft:water", data: 0 },
    PaletteBlock { rgb: [163, 41, 42], name: b"minecraft:crimson_nylium", data: 0 },
    PaletteBlock { rgb: [127, 54, 83], name: b"minecraft:crimson_planks", data: 0 },
    PaletteBlock { rgb: [79, 21, 25], name: b"minecraft:crimson_hyphae", data: 0 },
    PaletteBlock { rgb: [18, 108, 115], name: b"minecraft:warped_nylium", data: 0 },
    PaletteBlock { rgb: [50, 122, 120], name: b"minecraft:warped_planks", data: 0 },
    PaletteBlock { rgb: [74, 37, 53], name: b"minecraft:warped_hyphae", data: 0 },
    PaletteBlock { rgb: [17, 155, 114], name: b"minecraft:warped_wart_block", data: 0 },
    PaletteBlock { rgb: [86, 86, 86], name: b"minecraft:cobbled_deepslate", data: 0 },
    PaletteBlock { rgb: [186, 150, 126], name: b"minecraft:raw_iron_block", data: 0 },
    PaletteBlock { rgb: [109, 144, 129], name: b"minecraft:glow_lichen", data: 63 },
];

#[repr(C)]
pub struct IrPixelArtMaterial {
    pub index: u8,
    pub argb: u32,
    pub name_ptr: *const u8,
    pub name_len: usize,
    pub data: u8,
    pub count: u32,
}

#[repr(C)]
pub struct IrPixelArtPreview {
    pub indices: IrBytes,
    pub materials_ptr: *mut IrPixelArtMaterial,
    pub materials_len: usize,
    pub materials_cap: usize,
}

fn distance_squared(block: &PaletteBlock, color: [f32; 3]) -> f32 {
    let mut distance = 0.0f32;
    for ch in 0..3 {
        let diff = color[ch] - block.rgb[ch] as f32;
        distance += diff * diff;
    }
    distance
}

fn closest_block(color: [f32; 3]) -> usize {
    let mut best = 0usize;
    let mut best_dist = distance_squared(&PALETTE[0], color);
    for (idx, block) in PALETTE.iter().enumerate().skip(1) {
        let dist = distance_squared(block, color);
        if dist < best_dist {
            best = idx;
            best_dist = dist;
        }
    }
    best
}

fn diffuse(target: &mut [f32; 3], error: [f32; 3], weight: f32) {
    for ch in 0..3 {
        target[ch] = (target[ch] + error[ch] * weight).clamp(-MAX_COLOR, MAX_COLOR);
    }
}

fn preview_color(block: &PaletteBlock) -> u32 {
    0xff00_0000
        | ((block.rgb[0] as u32) << 16)
        | ((block.rgb[1] as u32) << 8)
        | (block.rgb[2] as u32)
}

fn run_preview(argb: &[u8], width: usize) -> Result<IrPixelArtPreview, ParseError> {
    if width == 0 || width > MAX_SIDE {
        return Err(ParseError::new("invalid_argument", "像素画尺寸超出范围"));
    }
    let row_bytes = width
        .checked_mul(BYTES_PER_PIXEL)
        .ok_or_else(|| ParseError::new("invalid_argument", "像素画尺寸超出范围"))?;
    if argb.is_empty() || argb.len() % row_bytes != 0 {
        return Err(ParseError::new("invalid_argument", "像素画数据长度与尺寸不符"));
    }
    let height = argb.len() / row_bytes;
    if height == 0 || height > MAX_SIDE {
        return Err(ParseError::new("invalid_argument", "像素画尺寸超出范围"));
    }
    let pixels = width * height;
    let mut indices = vec![0u8; pixels];
    let mut counts = vec![0u32; PALETTE.len()];
    let mut previous = vec![[0.0f32; 3]; width + 2];
    let mut next = vec![[0.0f32; 3]; width + 2];
    let mut right = [0.0f32; 3];

    for (pos, pixel) in argb.chunks_exact(BYTES_PER_PIXEL).enumerate() {
        let x = pos % width;
        let col = x + 1;
        if pixel[0] >= VISIBLE_ALPHA {
            let mut color = [0.0f32; 3];
            for ch in 0..3 {
                let adjusted = pixel[ch + 1] as f32 + previous[col][ch] + right[ch];
                color[ch] = adjusted.clamp(0.0, MAX_COLOR);
            }
            let block = closest_block(color);
            let mut error = [0.0f32; 3];
            for ch in 0..3 {
                error[ch] = color[ch] - PALETTE[block].rgb[ch] as f32;
            }
            right = [0.0; 3];
            diffuse(&mut right, error, 7.0 / 16.0);
            diffuse(&mut next[col - 1], error, 3.0 / 16.0);
            diffuse(&mut next[col], error, 5.0 / 16.0);
            diffuse(&mut next[col + 1], error, 1.0 / 16.0);
            indices[pos] = (block + 1) as u8;
            counts[block] += 1;
        } else {
            right = [0.0; 3];
        }
        if x + 1 == width {
            std::mem::swap(&mut previous, &mut next);
            next.fill([0.0; 3]);
            right = [0.0; 3];
        }
    }

    let mut materials = Vec::new();
    for (idx, &count) in counts.iter().enumerate() {
        if count == 0 {
            continue;
        }
        let block = &PALETTE[idx];
        materials.push(IrPixelArtMaterial {
            index: (idx + 1) as u8,
            argb: preview_color(block),
            name_ptr: block.name.as_ptr(),
            name_len: block.name.len(),
            data: block.data,
            count,
        });
    }
    let (materials_ptr, materials_len, materials_cap) = vec_into_raw_parts(materials);
    Ok(IrPixelArtPreview {
        indices: IrBytes::from_vec(indices),
        materials_ptr,
        materials_len,
        materials_cap,
    })
}

fn slice_of(bytes: &[u8]) -> IrSlice {
    IrSlice {
        ptr: if bytes.is_empty() { ptr::null() } else { bytes.as_ptr() },
        len: bytes.len(),
    }
}

fn valid_angle(angle: i32) -> bool {
    matches!(angle, 0 | 90 | 180 | 270)
}

fn rotate_point(p: [i32; 3], rotate_x: i32, rotate_y: i32) -> [i32; 3] {
    let rx = match rotate_x {
        90 => [p[0], -p[2] - 1, p[1]],
        180 => [p[0], -p[1] - 1, -p[2] - 1],
        270 => [p[0], p[2], -p[1] - 1],
        _ => p,
    };
    match rotate_y {
        90 => [-rx[2] - 1, rx[1], rx[0]],
        180 => [-rx[0] - 1, rx[1], -rx[2] - 1],
        270 => [rx[2], rx[1], -rx[0] - 1],
        _ => rx,
    }
}

fn encode_ibuild(
    indices: &[u8],
    width: usize,
    height: usize,
    rotate_x: i32,
    rotate_y: i32,
) -> Result<Vec<u8>, ParseError> {
    if width == 0 || width > MAX_SIDE || height == 0 || height > MAX_SIDE {
        return Err(ParseError::new("invalid_argument", "像素画尺寸超出范围"));
    }
    if !valid_angle(rotate_x) || !valid_angle(rotate_y) {
        return Err(ParseError::new("invalid_argument", "像素画旋转角度仅支持 0/90/180/270"));
    }
    let expected = width
        .checked_mul(height)
        .ok_or_else(|| ParseError::new("invalid_argument", "像素画尺寸超出范围"))?;
    if indices.len() != expected {
        return Err(ParseError::new("invalid_argument", "像素画数据长度与尺寸不符"));
    }
    let mut visible = 0usize;
    for &idx in indices {
        if (idx as usize) > PALETTE.len() {
            return Err(ParseError::new(
                "invalid_argument",
                "像素画包含无效的调色板索引",
            ));
        }
        if idx != 0 {
            visible += 1;
        }
    }
    if visible == 0 {
        return Err(ParseError::new(
            "invalid_argument",
            "图片全透明，没有可导出的方块",
        ));
    }

    let c0 = rotate_point([0, 0, 0], rotate_x, rotate_y);
    let c1 = rotate_point([(width - 1) as i32, 0, (height - 1) as i32], rotate_x, rotate_y);
    let min_c = [c0[0].min(c1[0]), c0[1].min(c1[1]), c0[2].min(c1[2])];
    let max_c = [c0[0].max(c1[0]), c0[1].max(c1[1]), c0[2].max(c1[2])];
    let dims = [max_c[0] - min_c[0] + 1, max_c[1] - min_c[1] + 1, max_c[2] - min_c[2] + 1];
    let dx = dims[0] as usize;
    let dz = dims[2] as usize;

    let mut palette = Vec::with_capacity(PALETTE.len() + 1);
    palette.push(slice_of(b"minecraft:air"));
    for block in PALETTE {
        palette.push(slice_of(block.name));
    }
    let mut indices_u16 = vec![0u16; expected];
    let mut raw_blocks = Vec::with_capacity(visible);
    let empty = slice_of(&[]);
    for (pos, &idx) in indices.iter().enumerate() {
        if idx == 0 {
            continue;
        }
        let rp = rotate_point([(pos % width) as i32, 0, (pos / width) as i32], rotate_x, rotate_y);
        let mapped = [rp[0] - min_c[0], rp[1] - min_c[1], rp[2] - min_c[2]];
        let flat = ((mapped[1] as usize) * dz + (mapped[2] as usize)) * dx + (mapped[0] as usize);
        indices_u16[flat] = idx as u16;
        let block = &PALETTE[(idx - 1) as usize];
        raw_blocks.push(IrIBuildRawBlockView {
            position: mapped,
            aux: block.data as u16,
            legacy_id: 0,
            identifier: slice_of(block.name),
            state_json: empty,
            entity_json: empty,
        });
    }
    let view = IrIBuildView {
        dimensions: dims,
        source_origin: [0, 0, 0],
        name: slice_of(b"Pixel Art"),
        palette_ptr: palette.as_ptr(),
        palette_len: palette.len(),
        raw_ptr: raw_blocks.as_ptr(),
        raw_len: raw_blocks.len(),
        commands_ptr: ptr::null(),
        commands_len: 0,
        indices_ptr: indices_u16.as_ptr(),
        indices_len: indices_u16.len(),
    };
    unsafe { write_ibuild(&view) }
}

#[no_mangle]
pub unsafe extern "C" fn ir_pixel_art_preview(
    argb: *const u8,
    argb_len: usize,
    width: usize,
    out: *mut IrPixelArtPreview,
    err_out: *mut IrError,
) -> bool {
    let slice = slice_from_raw(argb, argb_len);
    match run_preview(slice, width) {
        Ok(preview) => {
            *out = preview;
            true
        }
        Err(f) => {
            write_error(err_out, &f);
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_pixel_art_preview_free(preview: *mut IrPixelArtPreview) {
    if preview.is_null() {
        return;
    }
    let p = &mut *preview;
    drop_raw_vec(p.indices.ptr, p.indices.len, p.indices.cap);
    drop_raw_vec(p.materials_ptr, p.materials_len, p.materials_cap);
    p.indices = IrBytes::empty();
    p.materials_ptr = ptr::null_mut();
    p.materials_len = 0;
    p.materials_cap = 0;
}

#[no_mangle]
pub unsafe extern "C" fn ir_pixel_art_encode_ibuild(
    indices: *const u8,
    indices_len: usize,
    width: usize,
    height: usize,
    rotate_x: i32,
    rotate_y: i32,
    out: *mut IrBytes,
    err_out: *mut IrError,
) -> bool {
    let slice = slice_from_raw(indices, indices_len);
    match encode_ibuild(slice, width, height, rotate_x, rotate_y) {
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
