use crate::inventory_wire::{wire_err, Wire};
use crate::{slice_from_raw, write_error, IrBytes, IrError, ParseError};

const PLAYER_INVENTORY_ID: u32 = 0;
const PLAYER_INVENTORY_WINDOW_TYPE: u8 = 0xff;
const PLAYER_SLOT_COUNT: usize = 36;
const SINGLE_CHEST_SLOTS: u32 = 27;
const DOUBLE_CHEST_SLOTS: u32 = 54;
const INVENTORY_SLOT_PACKET: u32 = 0x32;
const MAX_OPEN_BYTES: usize = 1024;
const MAX_USER_DATA_BYTES: u32 = 5 * 1024 * 1024;
const NO_ENTITY_ZIGZAG: u64 = 1;

#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct IrSpan {
    pub offset: usize,
    pub len: usize,
}

#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct IrWindowOpen {
    pub id: u8,
    pub player_inventory: bool,
    pub window_type: u8,
    pub x: i32,
    pub y: i32,
    pub z: i32,
}

#[repr(C)]
pub struct IrPlayerContentSpans {
    pub items: [IrSpan; PLAYER_SLOT_COUNT],
    pub slot_context: IrSpan,
}

#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct IrPlayerSlotSpans {
    pub slot: u16,
    pub has_context: bool,
    pub slot_context: IrSpan,
    pub item: IrSpan,
}

fn skip_item(wire: &mut Wire<'_>) -> Result<(), ParseError> {
    let numeric_id = wire.zigzag32()?;
    if numeric_id == 0 {
        return Ok(());
    }
    let count = wire.little(2)?;
    let aux = wire.varint32()?;
    let has_network = wire.byte()?;
    if count == 0 || aux > u16::MAX as u32 || has_network > 1 {
        return Err(wire_err());
    }
    if has_network == 1 {
        let _ = wire.zigzag32()?;
    }
    let _ = wire.zigzag32()?; // Block runtime ID.
    let extra_len = wire.varint32()?;
    if extra_len > MAX_USER_DATA_BYTES {
        return Err(wire_err());
    }
    wire.take(extra_len as usize)?;
    Ok(())
}

fn skip_container(wire: &mut Wire<'_>) -> Result<(), ParseError> {
    let _ = wire.container_name()?;
    skip_item(wire)
}

fn split_fixed_slot(body: &[u8]) -> Result<Option<IrPlayerSlotSpans>, ParseError> {
    let mut wire = Wire::new(body);
    if wire.varint32()? != PLAYER_INVENTORY_ID {
        return Ok(None);
    }
    let slot = wire.varint32()?;
    if slot >= PLAYER_SLOT_COUNT as u32 {
        return Err(wire_err());
    }
    let ctx_start = body.len() - wire.remaining_len();
    skip_container(&mut wire)?;
    let item_start = body.len() - wire.remaining_len();
    skip_item(&mut wire)?;
    if !wire.is_empty() {
        return Err(wire_err());
    }
    Ok(Some(IrPlayerSlotSpans {
        slot: slot as u16,
        has_context: true,
        slot_context: IrSpan {
            offset: ctx_start,
            len: item_start - ctx_start,
        },
        item: IrSpan {
            offset: item_start,
            len: body.len() - item_start,
        },
    }))
}

fn split_optional_slot(body: &[u8]) -> Result<Option<IrPlayerSlotSpans>, ParseError> {
    let mut wire = Wire::new(body);
    if wire.varint32()? != PLAYER_INVENTORY_ID {
        return Ok(None);
    }
    let slot = wire.varint32()?;
    if slot >= PLAYER_SLOT_COUNT as u32 {
        return Err(wire_err());
    }
    let named = wire.byte()?;
    if named > 1 {
        return Err(wire_err());
    }
    if named == 1 {
        let _ = wire.container_name()?;
    }
    let stored = wire.byte()?;
    if stored > 1 {
        return Err(wire_err());
    }
    if stored == 1 {
        skip_item(&mut wire)?;
    }
    let item_start = body.len() - wire.remaining_len();
    skip_item(&mut wire)?;
    if !wire.is_empty() {
        return Err(wire_err());
    }
    Ok(Some(IrPlayerSlotSpans {
        slot: slot as u16,
        has_context: false,
        slot_context: IrSpan::default(),
        item: IrSpan {
            offset: item_start,
            len: body.len() - item_start,
        },
    }))
}

fn append_varuint(out: &mut Vec<u8>, mut value: u32) {
    loop {
        let mut byte = (value & 0x7f) as u8;
        value >>= 7;
        if value != 0 {
            byte |= 0x80;
        }
        out.push(byte);
        if value == 0 {
            break;
        }
    }
}

fn append_varint(out: &mut Vec<u8>, value: i32) {
    let zigzag = ((value as u32) << 1) ^ ((value >> 31) as u32);
    append_varuint(out, zigzag);
}

fn build_patched_slot(
    container_id: u32,
    target_slot: u16,
    slot_context: &[u8],
    template_item: &[u8],
    count: u16,
    network_id: i32,
) -> Option<Vec<u8>> {
    if (container_id == PLAYER_INVENTORY_ID && target_slot >= PLAYER_SLOT_COUNT as u16)
        || slot_context.is_empty()
        || count > u8::MAX as u16
    {
        return None;
    }
    let mut packet = Vec::with_capacity(slot_context.len() + template_item.len() + 16);
    append_varuint(&mut packet, INVENTORY_SLOT_PACKET);
    append_varuint(&mut packet, container_id);
    append_varuint(&mut packet, target_slot as u32);
    packet.extend_from_slice(slot_context);
    if count == 0 {
        packet.push(0);
        return Some(packet);
    }
    if network_id <= 0 || template_item.is_empty() {
        return None;
    }
    let mut wire = Wire::new(template_item);
    let numeric_id = wire.zigzag32().ok()?;
    if numeric_id == 0 {
        return None;
    }
    let id_end = template_item.len() - wire.remaining_len();
    let _ = wire.little(2).ok()?;
    let aux_start = template_item.len() - wire.remaining_len();
    let _ = wire.varint32().ok()?;
    let aux_end = template_item.len() - wire.remaining_len();
    let had_network = wire.byte().ok()?;
    if had_network > 1 {
        return None;
    }
    if had_network == 1 {
        let _ = wire.zigzag32().ok()?;
    }
    let tail = wire.remaining();
    let _ = wire.zigzag32().ok()?; // Block runtime ID.
    let extra_len = wire.varint32().ok()?;
    wire.take(extra_len as usize).ok()?;
    if !wire.is_empty() {
        return None;
    }
    packet.extend_from_slice(&template_item[..id_end]);
    packet.push((count & 0xff) as u8);
    packet.push(((count >> 8) & 0xff) as u8);
    packet.extend_from_slice(&template_item[aux_start..aux_end]);
    packet.push(1);
    append_varint(&mut packet, network_id);
    packet.extend_from_slice(tail);
    Some(packet)
}

#[no_mangle]
pub unsafe extern "C" fn ir_inventory_window_open_parse(
    body: *const u8,
    body_len: usize,
    out: *mut IrWindowOpen,
    err: *mut IrError,
) -> bool {
    let slice = slice_from_raw(body, body_len);
    let result = (|| {
        if slice.len() > MAX_OPEN_BYTES {
            return Err(wire_err());
        }
        let mut wire = Wire::new(slice);
        let id = wire.byte()?;
        let window_type = wire.byte()?;
        let x = wire.zigzag32()?;
        let y = wire.varint32()? as i32;
        let z = wire.zigzag32()?;
        let entity = wire.varint(64)?;
        Ok(IrWindowOpen {
            id,
            player_inventory: window_type == PLAYER_INVENTORY_WINDOW_TYPE && entity == NO_ENTITY_ZIGZAG,
            window_type,
            x,
            y,
            z,
        })
    })();
    match result {
        Ok(val) => {
            *out = val;
            true
        }
        Err(e) => {
            write_error(err, &e);
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_inventory_window_close_parse(
    body: *const u8,
    body_len: usize,
    out_id: *mut u8,
    err: *mut IrError,
) -> bool {
    let slice = slice_from_raw(body, body_len);
    let result = (|| {
        let mut wire = Wire::new(slice);
        let id = wire.byte()?;
        let _ = wire.byte()?;
        if wire.byte()? > 1 || !wire.is_empty() {
            return Err(wire_err());
        }
        Ok(id)
    })();
    match result {
        Ok(id) => {
            *out_id = id;
            true
        }
        Err(e) => {
            write_error(err, &e);
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_inventory_is_player_content(
    body: *const u8,
    body_len: usize,
    out_matched: *mut bool,
    err: *mut IrError,
) -> bool {
    let slice = slice_from_raw(body, body_len);
    let result = (|| {
        let mut wire = Wire::new(slice);
        if wire.varint32()? != PLAYER_INVENTORY_ID {
            return Ok(false);
        }
        if wire.varint32()? != PLAYER_SLOT_COUNT as u32 {
            return Err(wire_err());
        }
        for _ in 0..PLAYER_SLOT_COUNT {
            skip_item(&mut wire)?;
        }
        skip_container(&mut wire)?;
        if !wire.is_empty() {
            return Err(wire_err());
        }
        Ok(true)
    })();
    match result {
        Ok(matched) => {
            *out_matched = matched;
            true
        }
        Err(e) => {
            write_error(err, &e);
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_inventory_read_container_content(
    body: *const u8,
    body_len: usize,
    window: u8,
    out_found: *mut bool,
    out_slots: *mut u16,
    err: *mut IrError,
) -> bool {
    let slice = slice_from_raw(body, body_len);
    let result = (|| {
        let mut wire = Wire::new(slice);
        if wire.varint32()? != window as u32 {
            return Ok(None);
        }
        let slots = wire.varint32()?;
        if slots != SINGLE_CHEST_SLOTS && slots != DOUBLE_CHEST_SLOTS {
            return Err(wire_err());
        }
        for _ in 0..slots {
            skip_item(&mut wire)?;
        }
        skip_container(&mut wire)?;
        if !wire.is_empty() {
            return Err(wire_err());
        }
        Ok(Some(slots as u16))
    })();
    match result {
        Ok(Some(slots)) => {
            *out_found = true;
            *out_slots = slots;
            true
        }
        Ok(None) => {
            *out_found = false;
            *out_slots = 0;
            true
        }
        Err(e) => {
            write_error(err, &e);
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_inventory_capture_player_content(
    body: *const u8,
    body_len: usize,
    out_matched: *mut bool,
    out: *mut IrPlayerContentSpans,
    err: *mut IrError,
) -> bool {
    let slice = slice_from_raw(body, body_len);
    let result = (|| {
        let mut wire = Wire::new(slice);
        if wire.varint32()? != PLAYER_INVENTORY_ID {
            return Ok(None);
        }
        if wire.varint32()? != PLAYER_SLOT_COUNT as u32 {
            return Err(wire_err());
        }
        let mut items = [IrSpan::default(); PLAYER_SLOT_COUNT];
        for slot in &mut items {
            let start = slice.len() - wire.remaining_len();
            skip_item(&mut wire)?;
            let end = slice.len() - wire.remaining_len();
            *slot = IrSpan {
                offset: start,
                len: end - start,
            };
        }
        let ctx_start = slice.len() - wire.remaining_len();
        skip_container(&mut wire)?;
        if !wire.is_empty() {
            return Err(wire_err());
        }
        Ok(Some(IrPlayerContentSpans {
            items,
            slot_context: IrSpan {
                offset: ctx_start,
                len: slice.len() - ctx_start,
            },
        }))
    })();
    match result {
        Ok(Some(spans)) => {
            *out_matched = true;
            *out = spans;
            true
        }
        Ok(None) => {
            *out_matched = false;
            true
        }
        Err(e) => {
            write_error(err, &e);
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_inventory_capture_player_slot(
    body: *const u8,
    body_len: usize,
    out_matched: *mut bool,
    out: *mut IrPlayerSlotSpans,
    err: *mut IrError,
) -> bool {
    let slice = slice_from_raw(body, body_len);
    let parsed = split_fixed_slot(slice).or_else(|_| split_optional_slot(slice));
    match parsed {
        Ok(Some(spans)) => {
            *out_matched = true;
            *out = spans;
            true
        }
        Ok(None) => {
            *out_matched = false;
            true
        }
        Err(e) => {
            write_error(err, &e);
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_inventory_extract_player_slot(
    body: *const u8,
    body_len: usize,
    expected_slot: u16,
    out_matched: *mut bool,
    out: *mut IrPlayerSlotSpans,
    err: *mut IrError,
) -> bool {
    let slice = slice_from_raw(body, body_len);
    match split_fixed_slot(slice) {
        Ok(Some(spans)) if spans.slot == expected_slot => {
            *out_matched = true;
            *out = spans;
            true
        }
        Ok(_) => {
            *out_matched = false;
            true
        }
        Err(e) => {
            write_error(err, &e);
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_inventory_build_patched_slot(
    container_id: u32,
    target_slot: u16,
    slot_context: *const u8,
    slot_context_len: usize,
    template_item: *const u8,
    template_item_len: usize,
    count: u16,
    network_id: i32,
    out_ok: *mut bool,
    out_bytes: *mut IrBytes,
) -> bool {
    let ctx = slice_from_raw(slot_context, slot_context_len);
    let tmpl = slice_from_raw(template_item, template_item_len);
    match build_patched_slot(container_id, target_slot, ctx, tmpl, count, network_id) {
        Some(packet) => {
            *out_ok = true;
            *out_bytes = IrBytes::from_vec(packet);
            true
        }
        None => {
            *out_ok = false;
            *out_bytes = IrBytes::empty();
            true
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn open_and_close_roundtrip() {
        let mut body = vec![3, 0xff];
        append_varint(&mut body, -12);
        append_varuint(&mut body, 64);
        append_varint(&mut body, 25);
        body.push(1); // entity == -1 zigzag
        let mut open = IrWindowOpen::default();
        let mut err = IrError {
            code: [0; 64],
            message: [0; 256],
        };
        assert!(unsafe { ir_inventory_window_open_parse(body.as_ptr(), body.len(), &mut open, &mut err) });
        assert_eq!(open.id, 3);
        assert!(open.player_inventory);
        assert_eq!((open.x, open.y, open.z), (-12, 64, 25));

        let close = [3u8, 0u8, 0u8];
        let mut id = 0u8;
        assert!(unsafe { ir_inventory_window_close_parse(close.as_ptr(), close.len(), &mut id, &mut err) });
        assert_eq!(id, 3);
        let bad_close = [3u8, 0u8, 2u8];
        assert!(!unsafe { ir_inventory_window_close_parse(bad_close.as_ptr(), bad_close.len(), &mut id, &mut err) });
    }

    #[test]
    fn patched_slot_clears_and_updates_network_id() {
        let ctx = [0x01u8, 0x00u8, 0x00u8];
        let mut tmpl = Vec::new();
        append_varint(&mut tmpl, 358); // filled_map id
        tmpl.extend_from_slice(&[1, 0]); // count = 1
        append_varuint(&mut tmpl, 0); // aux = 0
        tmpl.push(1); // has_network = 1
        append_varint(&mut tmpl, 42); // old net id
        append_varint(&mut tmpl, 0); // block runtime id
        append_varuint(&mut tmpl, 0); // extra len = 0

        let cleared = build_patched_slot(0, 2, &ctx, &[], 0, 0).expect("clear");
        assert_eq!(cleared, vec![0x32, 0x00, 0x02, 0x01, 0x00, 0x00, 0x00]);
        let patched = build_patched_slot(0, 2, &ctx, &tmpl, 1, 99).expect("patch");
        let mut spans = IrPlayerSlotSpans::default();
        let mut matched = false;
        let mut err = IrError {
            code: [0; 64],
            message: [0; 256],
        };
        let payload = &patched[1..];
        assert!(unsafe {
            ir_inventory_extract_player_slot(payload.as_ptr(), payload.len(), 2, &mut matched, &mut spans, &mut err)
        });
        assert!(matched);
        assert!(spans.has_context);
        assert_eq!(spans.slot, 2);
    }

    #[test]
    fn rejects_oversized_open_and_truncated_varint() {
        let big = vec![0u8; MAX_OPEN_BYTES + 1];
        let mut open = IrWindowOpen::default();
        let mut err = IrError {
            code: [0; 64],
            message: [0; 256],
        };
        assert!(!unsafe { ir_inventory_window_open_parse(big.as_ptr(), big.len(), &mut open, &mut err) });
        let trunc = [0x80u8, 0x80u8];
        let mut matched = false;
        assert!(!unsafe { ir_inventory_is_player_content(trunc.as_ptr(), trunc.len(), &mut matched, &mut err) });
    }
}
