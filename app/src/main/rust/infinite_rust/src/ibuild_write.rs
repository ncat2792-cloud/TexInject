use crate::ibuild::{
    crc32_ieee, err, mark_unique, voxel_count, IrIBuildView, FORMAT_VERSION, HEADER_MAGIC,
    HEADER_SIZE, MAX_COMMAND, MAX_DISPLAY, MAX_ENTITY, MAX_FILE_SIZE, MAX_IDENTIFIER, MAX_PALETTE,
    MAX_RAW, MAX_STATE, TRAILER_MAGIC, TRAILER_SIZE,
};
use crate::{write_error, IrBytes, IrError, ParseError};

fn push_text(out: &mut Vec<u8>, text: &[u8], max: u32, required: bool) -> Result<(), ParseError> {
    if text.len() > max as usize || (required && text.is_empty()) || text.contains(&0) {
        return Err(err("ICBUILD string is invalid"));
    }
    out.extend_from_slice(&(text.len() as u32).to_le_bytes());
    out.extend_from_slice(text);
    Ok(())
}

pub(crate) unsafe fn write_ibuild(view: &IrIBuildView) -> Result<Vec<u8>, ParseError> {
    let volume = voxel_count(view.dimensions)?;
    let palette = if view.palette_len == 0 {
        &[]
    } else {
        std::slice::from_raw_parts(view.palette_ptr, view.palette_len)
    };
    let raw_blocks = if view.raw_len == 0 {
        &[]
    } else {
        std::slice::from_raw_parts(view.raw_ptr, view.raw_len)
    };
    let commands = if view.commands_len == 0 {
        &[]
    } else {
        std::slice::from_raw_parts(view.commands_ptr, view.commands_len)
    };
    let indices = if view.indices_len == 0 {
        &[]
    } else {
        std::slice::from_raw_parts(view.indices_ptr, view.indices_len)
    };
    if indices.len() as u64 != volume
        || palette.is_empty()
        || palette.len() > MAX_PALETTE as usize
        || palette[0].as_bytes() != b"minecraft:air"
        || raw_blocks.len() as u64 > volume
        || commands.len() as u64 > volume
    {
        return Err(err("ICBUILD sections do not match the volume"));
    }

    let mut flags = 0u32;
    if !raw_blocks.is_empty() {
        flags |= 1;
    }
    if !commands.is_empty() {
        flags |= 2;
    }
    for b in raw_blocks {
        if b.state_json.len != 0 {
            flags |= 4;
        }
        if b.entity_json.len != 0 {
            flags |= 8;
        }
    }

    let name_bytes = view.name.as_bytes();
    let mut out = Vec::with_capacity(HEADER_SIZE + TRAILER_SIZE + indices.len() * 2 + 256);
    out.extend_from_slice(HEADER_MAGIC);
    out.extend_from_slice(&FORMAT_VERSION.to_le_bytes());
    out.extend_from_slice(&flags.to_le_bytes());
    for c in view.dimensions {
        out.extend_from_slice(&c.to_le_bytes());
    }
    for c in view.source_origin {
        out.extend_from_slice(&c.to_le_bytes());
    }
    out.extend_from_slice(&volume.to_le_bytes());
    out.extend_from_slice(&(palette.len() as u32).to_le_bytes());
    out.extend_from_slice(&volume.to_le_bytes());
    out.extend_from_slice(&(raw_blocks.len() as u64).to_le_bytes());
    out.extend_from_slice(&(commands.len() as u64).to_le_bytes());
    out.extend_from_slice(&(name_bytes.len() as u32).to_le_bytes());
    out.extend_from_slice(&(HEADER_SIZE as u32).to_le_bytes());
    out.extend_from_slice(&(TRAILER_SIZE as u32).to_le_bytes());
    out.resize(HEADER_SIZE, 0);

    push_text(&mut out, name_bytes, MAX_DISPLAY, false)?;
    for entry in palette {
        push_text(&mut out, entry.as_bytes(), MAX_STATE, true)?;
    }

    let bitset_len = ((volume as usize) + 7) >> 3;
    if !raw_blocks.is_empty() {
        let mut seen = vec![0u8; bitset_len];
        let mut raw_bytes = 0usize;
        for b in raw_blocks {
            mark_unique(&mut seen, view.dimensions, b.position)?;
            let id = b.identifier.as_bytes();
            let st = b.state_json.as_bytes();
            let ent = b.entity_json.as_bytes();
            let sz = id.len() + st.len() + ent.len();
            if sz > MAX_RAW - raw_bytes {
                return Err(err("ICBUILD raw block payload exceeds the limit"));
            }
            raw_bytes += sz;
            for c in b.position {
                out.extend_from_slice(&c.to_le_bytes());
            }
            out.extend_from_slice(&b.aux.to_le_bytes());
            out.extend_from_slice(&b.legacy_id.to_le_bytes());
            push_text(&mut out, id, MAX_IDENTIFIER, true)?;
            push_text(&mut out, st, MAX_STATE, false)?;
            push_text(&mut out, ent, MAX_ENTITY, false)?;
        }
    }

    if !commands.is_empty() {
        let mut seen = vec![0u8; bitset_len];
        for c in commands {
            mark_unique(&mut seen, view.dimensions, c.position)?;
            if c.mode > 2 || c.tick_delay < 0 {
                return Err(err("ICBUILD command block fields are invalid"));
            }
            for coord in c.position {
                out.extend_from_slice(&coord.to_le_bytes());
            }
            out.extend_from_slice(&c.mode.to_le_bytes());
            out.push(c.flags);
            out.push(0);
            out.extend_from_slice(&c.tick_delay.to_le_bytes());
            push_text(&mut out, c.command.as_bytes(), MAX_COMMAND, false)?;
            push_text(&mut out, c.last_output.as_bytes(), MAX_COMMAND, false)?;
            push_text(&mut out, c.name.as_bytes(), MAX_COMMAND, false)?;
            push_text(&mut out, c.filtered_name.as_bytes(), MAX_COMMAND, false)?;
            if out.len() > MAX_FILE_SIZE - TRAILER_SIZE {
                return Err(err("ICBUILD file exceeds the size limit"));
            }
        }
    }

    for &idx in indices {
        if (idx as usize) >= palette.len() {
            return Err(err("ICBUILD voxel references an invalid palette index"));
        }
        out.extend_from_slice(&idx.to_le_bytes());
    }
    if out.len() > MAX_FILE_SIZE - TRAILER_SIZE {
        return Err(err("ICBUILD file exceeds the size limit"));
    }
    let payload_len = out.len() - HEADER_SIZE;
    let checksum = crc32_ieee(&out[HEADER_SIZE..]);
    out.extend_from_slice(TRAILER_MAGIC);
    out.extend_from_slice(&(payload_len as u64).to_le_bytes());
    out.extend_from_slice(&checksum.to_le_bytes());
    out.extend_from_slice(&0u32.to_le_bytes());
    Ok(out)
}

#[no_mangle]
pub unsafe extern "C" fn ir_ibuild_write(
    view: *const IrIBuildView,
    out: *mut IrBytes,
    err_out: *mut IrError,
) -> bool {
    match write_ibuild(&*view) {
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
