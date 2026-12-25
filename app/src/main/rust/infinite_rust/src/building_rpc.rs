use crate::{slice_from_raw, write_error, IrBytes, IrError, ParseError};

const SERVER_RPC_MESSAGE: u32 = 9_753_608;
const MAX_COMMAND_BYTES: usize = 1024 * 1024;
const MAX_UUID_BYTES: usize = 256;
const MAX_REPLY_BYTES: usize = 64 * 1024;
const MAX_TEXT_BYTES: usize = 16 * 1024;
const MAX_REASON_BYTES: usize = 4096;
const MAX_REPLY_UUID_BYTES: usize = 128;
const MAX_DEPTH: u32 = 8;
const MAX_ENTRIES: u32 = 256;
const MAX_SKIPPED: u32 = 4096;

const CONTINUATION_BIT: u8 = 0x80;
const VARINT_MASK: u8 = 0x7f;
const BIN8: u8 = 0xc4;
const BIN16: u8 = 0xc5;
const BIN32: u8 = 0xc6;
const MAP_BASE: u8 = 0x80;
const ARRAY_BASE: u8 = 0x90;
const NIL: u8 = 0xc0;

#[repr(C)]
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum IrBuildingReplyKind {
    None = 0,
    Executed = 1,
    Output = 2,
    Unavailable = 3,
}

#[repr(C)]
pub struct IrBuildingReply {
    pub kind: IrBuildingReplyKind,
    pub success: bool,
    pub uuid: IrBytes,
    pub reason: IrBytes,
}

fn wire_err() -> ParseError {
    ParseError::new("building_rpc_wire", "建筑 RPC 响应格式无效")
}

fn push_binary(output: &mut Vec<u8>, value: &[u8]) {
    let length = value.len() as u32;
    if length > u16::MAX as u32 {
        output.push(BIN32);
        output.extend_from_slice(&length.to_be_bytes());
    } else if length > u8::MAX as u32 {
        output.push(BIN16);
        output.extend_from_slice(&(length as u16).to_be_bytes());
    } else {
        output.push(BIN8);
        output.push(length as u8);
    }
    output.extend_from_slice(value);
}

fn push_tuple(output: &mut Vec<u8>, count: u8) {
    debug_assert!(count < 16);
    output.push(MAP_BASE + 2);
    push_binary(output, b"__type__");
    push_binary(output, b"tuple");
    push_binary(output, b"value");
    output.push(ARRAY_BASE + count);
}

pub(crate) fn encode_command(player: i64, command: &[u8], uuid: &[u8]) -> Result<Vec<u8>, ParseError> {
    if player == -1
        || command.is_empty()
        || command.len() > MAX_COMMAND_BYTES
        || uuid.is_empty()
        || uuid.len() > MAX_UUID_BYTES
        || command.contains(&0)
        || uuid.contains(&0)
    {
        return Err(ParseError::new("building_rpc_argument", "建筑 RPC 命令或身份无效"));
    }
    let player_text = player.to_string();
    let mut output = Vec::with_capacity(command.len() + uuid.len() + 256);
    push_tuple(&mut output, 3);
    push_binary(&mut output, b"ModEventC2S");
    push_tuple(&mut output, 4);
    push_binary(&mut output, b"Minecraft");
    push_binary(&mut output, b"aiCommand");
    push_binary(&mut output, b"ExecuteCommandEvent");
    output.push(MAP_BASE + 4);
    push_binary(&mut output, b"playerId");
    push_binary(&mut output, player_text.as_bytes());
    push_binary(&mut output, b"cmd");
    push_binary(&mut output, command);
    push_binary(&mut output, b"uuid");
    push_binary(&mut output, uuid);
    push_binary(&mut output, b"aiModel");
    push_binary(&mut output, b"-1");
    output.push(NIL);
    Ok(output)
}

struct Reader<'a> {
    input: &'a [u8],
    skipped: u32,
}

impl<'a> Reader<'a> {
    fn new(input: &'a [u8]) -> Self {
        Self { input, skipped: 0 }
    }

    fn is_empty(&self) -> bool {
        self.input.is_empty()
    }

    fn take(&mut self, len: usize) -> Result<&'a [u8], ParseError> {
        let Some((head, tail)) = self.input.split_at_checked(len) else {
            return Err(wire_err());
        };
        self.input = tail;
        Ok(head)
    }

    fn byte(&mut self) -> Result<u8, ParseError> {
        Ok(self.take(1)?[0])
    }

    fn big(&mut self, width: usize) -> Result<u64, ParseError> {
        let bytes = self.take(width)?;
        let mut result = 0u64;
        for &b in bytes {
            result = (result << 8) | (b as u64);
        }
        Ok(result)
    }

    fn varint_len(&mut self) -> Result<u32, ParseError> {
        let mut value = 0u32;
        let mut shift = 0u32;
        while shift < 32 {
            let group = self.byte()?;
            if shift == 28 && group > 15 {
                return Err(wire_err());
            }
            value |= ((group & VARINT_MASK) as u32) << shift;
            if (group & CONTINUATION_BIT) == 0 {
                return Ok(value);
            }
            shift += 7;
        }
        Err(wire_err())
    }

    fn container_len(&mut self, tag: u8, base: u8, wide: u8) -> Result<u32, ParseError> {
        let count = if tag >= base && tag <= base + 15 {
            (tag - base) as u64
        } else if tag == wide {
            self.big(2)?
        } else if tag == wide + 1 {
            self.big(4)?
        } else {
            return Err(wire_err());
        };
        if count > MAX_ENTRIES as u64 {
            return Err(wire_err());
        }
        Ok(count as u32)
    }

    fn array(&mut self) -> Result<u32, ParseError> {
        let tag = self.byte()?;
        self.container_len(tag, ARRAY_BASE, 0xdc)
    }

    fn map(&mut self) -> Result<u32, ParseError> {
        let tag = self.byte()?;
        self.container_len(tag, MAP_BASE, 0xde)
    }

    fn text_with_tag(&mut self, tag: u8) -> Result<&'a [u8], ParseError> {
        let len = if (tag & 0xe0) == 0xa0 {
            (tag & 0x1f) as u64
        } else if tag == BIN8 || tag == 0xd9 {
            self.big(1)?
        } else if tag == BIN16 || tag == 0xda {
            self.big(2)?
        } else if tag == BIN32 || tag == 0xdb {
            self.big(4)?
        } else {
            return Err(wire_err());
        };
        if len > MAX_TEXT_BYTES as u64 {
            return Err(wire_err());
        }
        self.take(len as usize)
    }

    fn text(&mut self) -> Result<&'a [u8], ParseError> {
        let tag = self.byte()?;
        self.text_with_tag(tag)
    }

    fn boolean(&mut self) -> Result<bool, ParseError> {
        let tag = self.byte()?;
        if tag == 0xc2 || tag == 0xc3 {
            return Ok(tag == 0xc3);
        }
        if tag <= 1 {
            return Ok(tag == 1);
        }
        let width = if (0xcc..=0xcf).contains(&tag) {
            1usize << (tag - 0xcc)
        } else if (0xd0..=0xd3).contains(&tag) {
            1usize << (tag - 0xd0)
        } else {
            return Err(wire_err());
        };
        let value = self.big(width)?;
        if value > 1 {
            return Err(wire_err());
        }
        Ok(value == 1)
    }

    fn skip(&mut self, depth: u32) -> Result<(), ParseError> {
        if depth > MAX_DEPTH {
            return Err(wire_err());
        }
        self.skipped = self.skipped.checked_add(1).ok_or_else(wire_err)?;
        if self.skipped > MAX_SKIPPED {
            return Err(wire_err());
        }
        let tag = self.byte()?;
        if tag <= 0x7f || tag >= 0xe0 || tag == NIL || tag == 0xc2 || tag == 0xc3 {
            return Ok(());
        }
        if (0xa0..=0xbf).contains(&tag)
            || tag == BIN8
            || tag == BIN16
            || tag == BIN32
            || tag == 0xd9
            || tag == 0xda
            || tag == 0xdb
        {
            self.text_with_tag(tag)?;
            return Ok(());
        }
        if (ARRAY_BASE..=ARRAY_BASE + 15).contains(&tag) || tag == 0xdc || tag == 0xdd {
            let count = self.container_len(tag, ARRAY_BASE, 0xdc)?;
            return self.skip_children(count, depth);
        }
        if (MAP_BASE..=MAP_BASE + 15).contains(&tag) || tag == 0xde || tag == 0xdf {
            let count = self.container_len(tag, MAP_BASE, 0xde)?;
            return self.skip_children(count.checked_mul(2).ok_or_else(wire_err)?, depth);
        }
        if (0xcc..=0xd3).contains(&tag) {
            let width = 1usize << ((tag - 0xcc) % 4);
            self.take(width)?;
            return Ok(());
        }
        if tag == 0xca || tag == 0xcb {
            self.take(if tag == 0xca { 4 } else { 8 })?;
            return Ok(());
        }
        if (0xd4..=0xd8).contains(&tag) {
            self.take((1usize << (tag - 0xd4)) + 1)?;
            return Ok(());
        }
        if (0xc7..=0xc9).contains(&tag) {
            let width = 1usize << (tag - 0xc7);
            let len = self.big(width)?;
            if len > MAX_TEXT_BYTES as u64 {
                return Err(wire_err());
            }
            self.take((len as usize) + 1)?;
            return Ok(());
        }
        Err(wire_err())
    }

    fn skip_children(&mut self, count: u32, depth: u32) -> Result<(), ParseError> {
        if depth >= MAX_DEPTH {
            return Err(wire_err());
        }
        for _ in 0..count {
            self.skip(depth + 1)?;
        }
        Ok(())
    }
}

pub(crate) struct DecodedReply {
    pub kind: IrBuildingReplyKind,
    pub success: bool,
    pub uuid: Vec<u8>,
    pub reason: Vec<u8>,
}

fn parse_payload(bytes: &[u8]) -> Result<Option<DecodedReply>, ParseError> {
    let mut reader = Reader::new(bytes);
    if reader.array()? != 3 {
        return Err(wire_err());
    }
    if reader.text()? != b"ModEventS2C" {
        return Ok(None);
    }
    if reader.array()? != 4 {
        return Err(wire_err());
    }
    if reader.text()? != b"Minecraft" || reader.text()? != b"aiCommand" {
        return Ok(None);
    }
    let kind = match reader.text()? {
        b"AfterExecuteCommandEvent" => IrBuildingReplyKind::Executed,
        b"ExecuteCommandOutputEvent" => IrBuildingReplyKind::Output,
        b"AvailableCheckFailed" => IrBuildingReplyKind::Unavailable,
        _ => return Ok(None),
    };
    let count = reader.map()?;
    let mut uuid: Option<Vec<u8>> = None;
    let mut result_flag: Option<bool> = None;
    let mut reason: Option<Vec<u8>> = None;
    for _ in 0..count {
        let key = reader.text()?;
        if key == b"uuid" && kind != IrBuildingReplyKind::Unavailable {
            if uuid.is_some() {
                return Err(wire_err());
            }
            let value = reader.text()?;
            if value.is_empty() || value.len() > MAX_REPLY_UUID_BYTES {
                return Err(wire_err());
            }
            uuid = Some(value.to_vec());
        } else if key == b"executeResult" && kind == IrBuildingReplyKind::Executed {
            if result_flag.is_some() {
                return Err(wire_err());
            }
            result_flag = Some(reader.boolean()?);
        } else if key == b"reason" && kind == IrBuildingReplyKind::Unavailable {
            if reason.is_some() {
                return Err(wire_err());
            }
            let value = reader.text()?;
            if value.is_empty() || value.len() > MAX_REASON_BYTES {
                return Err(wire_err());
            }
            reason = Some(value.to_vec());
        } else {
            reader.skip(2)?;
        }
    }
    if reader.byte()? != NIL || !reader.is_empty() {
        return Err(wire_err());
    }
    if kind != IrBuildingReplyKind::Unavailable && uuid.is_none() {
        return Err(wire_err());
    }
    if kind == IrBuildingReplyKind::Executed && result_flag.is_none() {
        return Err(wire_err());
    }
    if kind == IrBuildingReplyKind::Unavailable && reason.is_none() {
        return Err(wire_err());
    }
    Ok(Some(DecodedReply {
        kind,
        success: result_flag.unwrap_or(false),
        uuid: uuid.unwrap_or_default(),
        reason: reason.unwrap_or_default(),
    }))
}

pub(crate) fn parse_reply(body: &[u8]) -> Result<Option<DecodedReply>, ParseError> {
    let mut reader = Reader::new(body);
    let len = reader.varint_len()? as usize;
    if len == 0 || len > MAX_REPLY_BYTES {
        return Err(wire_err());
    }
    let payload = reader.take(len)?;
    let trailer = reader.take(4)?;
    if !reader.is_empty() {
        return Err(wire_err());
    }
    let message = u32::from_le_bytes([trailer[0], trailer[1], trailer[2], trailer[3]]);
    if message != SERVER_RPC_MESSAGE {
        return Err(wire_err());
    }
    parse_payload(payload)
}

#[no_mangle]
pub unsafe extern "C" fn ir_building_rpc_encode(
    player: i64,
    command: *const u8,
    command_len: usize,
    uuid: *const u8,
    uuid_len: usize,
    out: *mut IrBytes,
    err: *mut IrError,
) -> bool {
    let cmd_slice = slice_from_raw(command, command_len);
    let uuid_slice = slice_from_raw(uuid, uuid_len);
    match encode_command(player, cmd_slice, uuid_slice) {
        Ok(bytes) => {
            *out = IrBytes::from_vec(bytes);
            true
        }
        Err(failure) => {
            write_error(err, &failure);
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_building_rpc_parse_reply(
    body: *const u8,
    body_len: usize,
    out: *mut IrBuildingReply,
    err: *mut IrError,
) -> bool {
    let slice = slice_from_raw(body, body_len);
    match parse_reply(slice) {
        Ok(Some(reply)) => {
            *out = IrBuildingReply {
                kind: reply.kind,
                success: reply.success,
                uuid: IrBytes::from_vec(reply.uuid),
                reason: IrBytes::from_vec(reply.reason),
            };
            true
        }
        Ok(None) => {
            *out = IrBuildingReply {
                kind: IrBuildingReplyKind::None,
                success: false,
                uuid: IrBytes::empty(),
                reason: IrBytes::empty(),
            };
            true
        }
        Err(failure) => {
            write_error(err, &failure);
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_building_reply_free(reply: *mut IrBuildingReply) {
    if reply.is_null() {
        return;
    }
    let r = &mut *reply;
    crate::ir_bytes_free(std::mem::replace(&mut r.uuid, IrBytes::empty()));
    crate::ir_bytes_free(std::mem::replace(&mut r.reason, IrBytes::empty()));
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn encodes_and_rejects_invalid_args() {
        let encoded = encode_command(42, b"/setblock 0 64 0 stone", b"u1").unwrap();
        assert!(encoded.starts_with(&[MAP_BASE + 2]));
        assert!(encode_command(-1, b"/say hi", b"u1").is_err());
        assert!(encode_command(1, b"/say\0hi", b"u1").is_err());
    }

    #[test]
    fn rejects_truncated_and_deep_replies() {
        assert!(parse_reply(&[]).is_err());
        assert!(parse_reply(&[0xff, 0xff, 0xff, 0xff, 0x10]).is_err());
        // Valid Executed reply
        let mut msg = vec![ARRAY_BASE + 3];
        push_binary(&mut msg, b"ModEventS2C");
        msg.push(ARRAY_BASE + 4);
        push_binary(&mut msg, b"Minecraft");
        push_binary(&mut msg, b"aiCommand");
        push_binary(&mut msg, b"AfterExecuteCommandEvent");
        msg.push(MAP_BASE + 2);
        push_binary(&mut msg, b"uuid");
        push_binary(&mut msg, b"req_1");
        push_binary(&mut msg, b"executeResult");
        msg.push(0xc3);
        msg.push(NIL);
        let mut packet = vec![msg.len() as u8];
        packet.extend_from_slice(&msg);
        packet.extend_from_slice(&SERVER_RPC_MESSAGE.to_le_bytes());
        let decoded = parse_reply(&packet).unwrap().unwrap();
        assert_eq!(decoded.kind, IrBuildingReplyKind::Executed);
        assert!(decoded.success);
        assert_eq!(decoded.uuid, b"req_1");
    }
}
