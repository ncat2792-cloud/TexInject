use crate::{slice_from_raw, write_error, IrBytes, IrError, ParseError};

const SUBCHUNK_VOLUME: usize = 4096;
const MODE_SPARSE32: u8 = 0;
const MODE_RLE32: u8 = 1;
const MODE_SPARSE16: u8 = 2;
const MODE_RLE16: u8 = 3;

fn push_u16(out: &mut Vec<u8>, v: u16) {
    out.extend_from_slice(&v.to_le_bytes());
}

fn push_u32(out: &mut Vec<u8>, v: u32) {
    out.extend_from_slice(&v.to_le_bytes());
}

fn read_u16(data: &[u8], offset: usize) -> Option<u16> {
    let bytes: [u8; 2] = data.get(offset..offset + 2)?.try_into().ok()?;
    Some(u16::from_le_bytes(bytes))
}

fn read_u32(data: &[u8], offset: usize) -> Option<u32> {
    let bytes: [u8; 4] = data.get(offset..offset + 4)?.try_into().ok()?;
    Some(u32::from_le_bytes(bytes))
}

pub fn encode_subchunk(grid: &[u32; SUBCHUNK_VOLUME], non_air_count: u16, narrow: bool) -> Vec<u8> {
    let mut rle_runs: u16 = 1;
    let mut run_val = grid[0];
    for &val in &grid[1..] {
        if val != run_val {
            rle_runs = rle_runs.saturating_add(1);
            run_val = val;
        }
    }
    let entry_width = if narrow { 4usize } else { 6usize };
    let use_rle = rle_runs <= non_air_count;
    let count = if use_rle { rle_runs } else { non_air_count };
    let mut out = Vec::with_capacity(3 + usize::from(count) * entry_width);
    if use_rle {
        out.push(if narrow { MODE_RLE16 } else { MODE_RLE32 });
        push_u16(&mut out, rle_runs);
        let mut pos = 0usize;
        while pos < SUBCHUNK_VOLUME {
            let val = grid[pos];
            let mut next = pos + 1;
            while next < SUBCHUNK_VOLUME && grid[next] == val {
                next += 1;
            }
            push_u16(&mut out, (next - pos) as u16);
            if narrow {
                push_u16(&mut out, val as u16);
            } else {
                push_u32(&mut out, val);
            }
            pos = next;
        }
    } else {
        out.push(if narrow { MODE_SPARSE16 } else { MODE_SPARSE32 });
        push_u16(&mut out, non_air_count);
        for (idx, &val) in grid.iter().enumerate() {
            if val == 0 {
                continue;
            }
            push_u16(&mut out, idx as u16);
            if narrow {
                push_u16(&mut out, val as u16);
            } else {
                push_u32(&mut out, val);
            }
        }
    }
    out
}

pub fn decode_subchunk_dense(raw: &[u8], out_grid: &mut [u32; SUBCHUNK_VOLUME]) -> Result<(), ParseError> {
    out_grid.fill(0);
    if raw.len() < 3 {
        return Ok(());
    }
    let mode = raw[0];
    let count = usize::from(read_u16(raw, 1).ok_or_else(|| ParseError::new("building_spool", "分块头长度不足"))?);
    let mut pos = 3usize;
    match mode {
        MODE_SPARSE16 => {
            for _ in 0..count {
                let Some(idx) = read_u16(raw, pos) else { break };
                let Some(pal) = read_u16(raw, pos + 2) else { break };
                pos += 4;
                if usize::from(idx) < SUBCHUNK_VOLUME {
                    out_grid[usize::from(idx)] = u32::from(pal);
                }
            }
            Ok(())
        }
        MODE_SPARSE32 => {
            for _ in 0..count {
                let Some(idx) = read_u16(raw, pos) else { break };
                let Some(pal) = read_u32(raw, pos + 2) else { break };
                pos += 6;
                if usize::from(idx) < SUBCHUNK_VOLUME {
                    out_grid[usize::from(idx)] = pal;
                }
            }
            Ok(())
        }
        MODE_RLE16 | MODE_RLE32 => {
            let narrow = mode == MODE_RLE16;
            let stride = if narrow { 4usize } else { 6usize };
            let mut cursor = 0usize;
            for _ in 0..count {
                if cursor >= SUBCHUNK_VOLUME || pos + stride > raw.len() {
                    break;
                }
                let run_len = usize::from(read_u16(raw, pos).unwrap());
                let pal = if narrow {
                    u32::from(read_u16(raw, pos + 2).unwrap())
                } else {
                    read_u32(raw, pos + 2).unwrap()
                };
                pos += stride;
                let fill_end = SUBCHUNK_VOLUME.min(cursor + run_len);
                if pal != 0 {
                    out_grid[cursor..fill_end].fill(pal);
                }
                cursor = fill_end;
            }
            Ok(())
        }
        _ => Err(ParseError::new("building_spool", "未知的分块压缩模式")),
    }
}

pub fn decode_subchunk_sparse(
    raw: &[u8],
    out_indices: &mut [u16; SUBCHUNK_VOLUME],
    out_palette: &mut [u32; SUBCHUNK_VOLUME],
) -> Result<usize, ParseError> {
    if raw.len() < 3 {
        return Ok(0);
    }
    let mode = raw[0];
    let count = usize::from(read_u16(raw, 1).ok_or_else(|| ParseError::new("building_spool", "分块头长度不足"))?);
    let mut pos = 3usize;
    let mut written = 0usize;
    match mode {
        MODE_SPARSE16 => {
            for _ in 0..count {
                if written >= SUBCHUNK_VOLUME {
                    break;
                }
                let Some(idx) = read_u16(raw, pos) else { break };
                let Some(pal) = read_u16(raw, pos + 2) else { break };
                pos += 4;
                out_indices[written] = idx;
                out_palette[written] = u32::from(pal);
                written += 1;
            }
            Ok(written)
        }
        MODE_SPARSE32 => {
            for _ in 0..count {
                if written >= SUBCHUNK_VOLUME {
                    break;
                }
                let Some(idx) = read_u16(raw, pos) else { break };
                let Some(pal) = read_u32(raw, pos + 2) else { break };
                pos += 6;
                out_indices[written] = idx;
                out_palette[written] = pal;
                written += 1;
            }
            Ok(written)
        }
        MODE_RLE16 | MODE_RLE32 => {
            let narrow = mode == MODE_RLE16;
            let stride = if narrow { 4usize } else { 6usize };
            let mut cursor = 0usize;
            for _ in 0..count {
                if cursor >= SUBCHUNK_VOLUME || pos + stride > raw.len() {
                    break;
                }
                let run_len = usize::from(read_u16(raw, pos).unwrap());
                let pal = if narrow {
                    u32::from(read_u16(raw, pos + 2).unwrap())
                } else {
                    read_u32(raw, pos + 2).unwrap()
                };
                pos += stride;
                let fill_end = SUBCHUNK_VOLUME.min(cursor + run_len);
                if pal != 0 {
                    for idx in cursor..fill_end {
                        out_indices[written] = idx as u16;
                        out_palette[written] = pal;
                        written += 1;
                    }
                }
                cursor = fill_end;
            }
            Ok(written)
        }
        _ => Err(ParseError::new("building_spool", "未知的分块压缩模式")),
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_cbs_encode_subchunk(
    grid: *const u32,
    non_air_count: u16,
    narrow: bool,
    out: *mut IrBytes,
    err: *mut IrError,
) -> bool {
    if grid.is_null() || out.is_null() {
        write_error(err, &ParseError::new("building_spool", "分块编码参数为空"));
        return false;
    }
    let slice = &*(grid as *const [u32; SUBCHUNK_VOLUME]);
    *out = IrBytes::from_vec(encode_subchunk(slice, non_air_count, narrow));
    true
}

#[no_mangle]
pub unsafe extern "C" fn ir_cbs_decode_subchunk_dense(
    data: *const u8,
    len: usize,
    out_grid: *mut u32,
    err: *mut IrError,
) -> bool {
    if out_grid.is_null() {
        write_error(err, &ParseError::new("building_spool", "分块解码缓冲为空"));
        return false;
    }
    let raw = slice_from_raw(data, len);
    let dst = &mut *(out_grid as *mut [u32; SUBCHUNK_VOLUME]);
    match decode_subchunk_dense(raw, dst) {
        Ok(()) => true,
        Err(e) => {
            write_error(err, &e);
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_cbs_decode_subchunk_sparse(
    data: *const u8,
    len: usize,
    out_indices: *mut u16,
    out_palette: *mut u32,
    out_len: *mut usize,
    err: *mut IrError,
) -> bool {
    if out_indices.is_null() || out_palette.is_null() || out_len.is_null() {
        write_error(err, &ParseError::new("building_spool", "分块稀疏解码缓冲为空"));
        return false;
    }
    let raw = slice_from_raw(data, len);
    let indices = &mut *(out_indices as *mut [u16; SUBCHUNK_VOLUME]);
    let palette = &mut *(out_palette as *mut [u32; SUBCHUNK_VOLUME]);
    match decode_subchunk_sparse(raw, indices, palette) {
        Ok(n) => {
            *out_len = n;
            true
        }
        Err(e) => {
            write_error(err, &e);
            false
        }
    }
}
