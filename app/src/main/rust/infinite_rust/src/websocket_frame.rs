use std::collections::HashMap;

use crate::{slice_from_raw, write_error, IrBytes, IrError, ParseError};

#[repr(C)]
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum IrWsDecodeStatus {
    NeedMore = 0,
    FrameReady = 1,
    Error = 2,
}

#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct IrWsFrameView {
    pub opcode: u8,
    pub fin: bool,
    pub payload_offset: usize,
    pub payload_len: usize,
    pub frame_len: usize,
}

pub(crate) fn validate_handshake(headers: &[u8], expected_accept: &[u8]) -> Result<(), ParseError> {
    let text = std::str::from_utf8(headers)
        .map_err(|_| ParseError::new("ws_handshake", "推送握手响应头编码无效"))?;
    let mut lines = text.split("\r\n");
    let status_line = lines
        .next()
        .ok_or_else(|| ParseError::new("ws_handshake", "推送握手响应为空"))?;
    if status_line != "HTTP/1.1 101 Switching Protocols" && !status_line.starts_with("HTTP/1.1 101 ") {
        return Err(ParseError::new("ws_handshake", "推送握手未返回 101"));
    }
    let mut fields: HashMap<String, &str> = HashMap::new();
    for line in lines {
        let Some((name, value)) = line.split_once(':') else {
            return Err(ParseError::new("ws_handshake", "推送握手响应头无效"));
        };
        fields.insert(name.to_ascii_lowercase(), value.trim_matches(|c| c == ' ' || c == '\t'));
    }
    let accept_ok = fields
        .get("sec-websocket-accept")
        .map(|v| v.as_bytes() == expected_accept)
        .unwrap_or(false);
    let upgrade_ok = fields
        .get("upgrade")
        .map(|v| v.eq_ignore_ascii_case("websocket"))
        .unwrap_or(false);
    if !accept_ok || !upgrade_ok {
        return Err(ParseError::new("ws_handshake", "推送握手校验失败"));
    }
    Ok(())
}

pub(crate) fn encode_frame(opcode: u8, payload: &[u8], mask: [u8; 4]) -> Vec<u8> {
    let len = payload.len();
    let header_extra = if len < 126 { 0 } else if len <= 65_535 { 2 } else { 8 };
    let mut out = Vec::with_capacity(2 + header_extra + 4 + len);
    out.push(0x80 | (opcode & 0x0f));
    if len < 126 {
        out.push(0x80 | (len as u8));
    } else if len <= 65_535 {
        out.push(0x80 | 126);
        out.extend_from_slice(&(len as u16).to_be_bytes());
    } else {
        out.push(0x80 | 127);
        out.extend_from_slice(&(len as u64).to_be_bytes());
    }
    out.extend_from_slice(&mask);
    for (i, &byte) in payload.iter().enumerate() {
        out.push(byte ^ mask[i & 3]);
    }
    out
}

pub(crate) fn decode_frame(buf: &[u8], max_payload: usize) -> Result<Option<IrWsFrameView>, ParseError> {
    if buf.len() < 2 {
        return Ok(None);
    }
    let first = buf[0];
    let second = buf[1];
    let opcode = first & 0x0f;
    let valid_opcode = matches!(opcode, 0 | 1 | 2 | 8 | 9 | 10);
    if (first & 0x70) != 0 || (second & 0x80) != 0 || !valid_opcode {
        return Err(ParseError::new("ws_frame", "推送帧头无效"));
    }
    let mut header_len = 2usize;
    let length = match second & 0x7f {
        126 => {
            header_len += 2;
            if buf.len() < header_len {
                return Ok(None);
            }
            u16::from_be_bytes([buf[2], buf[3]]) as u64
        }
        127 => {
            header_len += 8;
            if buf.len() < header_len {
                return Ok(None);
            }
            u64::from_be_bytes([buf[2], buf[3], buf[4], buf[5], buf[6], buf[7], buf[8], buf[9]])
        }
        n => n as u64,
    };
    let fin = (first & 0x80) != 0;
    if length > max_payload as u64 || (opcode >= 8 && (!fin || length > 125)) {
        return Err(ParseError::new("ws_frame", "推送帧长度或控制帧无效"));
    }
    let payload_len = length as usize;
    let frame_len = header_len
        .checked_add(payload_len)
        .ok_or_else(|| ParseError::new("ws_frame", "推送帧长度溢出"))?;
    if buf.len() < frame_len {
        return Ok(None);
    }
    Ok(Some(IrWsFrameView {
        opcode,
        fin,
        payload_offset: header_len,
        payload_len,
        frame_len,
    }))
}

#[no_mangle]
pub unsafe extern "C" fn ir_ws_validate_handshake(
    headers: *const u8,
    headers_len: usize,
    expected_accept: *const u8,
    expected_accept_len: usize,
    err: *mut IrError,
) -> bool {
    let hdr = slice_from_raw(headers, headers_len);
    let exp = slice_from_raw(expected_accept, expected_accept_len);
    match validate_handshake(hdr, exp) {
        Ok(()) => true,
        Err(failure) => {
            write_error(err, &failure);
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_ws_encode_frame(
    opcode: u8,
    payload: *const u8,
    payload_len: usize,
    mask: *const u8,
    out: *mut IrBytes,
    _err: *mut IrError,
) -> bool {
    let data = slice_from_raw(payload, payload_len);
    let m = slice_from_raw(mask, 4);
    let frame = encode_frame(opcode, data, [m[0], m[1], m[2], m[3]]);
    *out = IrBytes::from_vec(frame);
    true
}

#[no_mangle]
pub unsafe extern "C" fn ir_ws_decode_frame(
    buf: *const u8,
    buf_len: usize,
    max_payload: usize,
    out: *mut IrWsFrameView,
    err: *mut IrError,
) -> IrWsDecodeStatus {
    let slice = slice_from_raw(buf, buf_len);
    match decode_frame(slice, max_payload) {
        Ok(Some(view)) => {
            *out = view;
            IrWsDecodeStatus::FrameReady
        }
        Ok(None) => IrWsDecodeStatus::NeedMore,
        Err(failure) => {
            write_error(err, &failure);
            IrWsDecodeStatus::Error
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn validates_handshake_and_frame_bounds() {
        let hdr = b"HTTP/1.1 101 Switching Protocols\r\nUpgrade: WebSocket\r\nSec-WebSocket-Accept: abc123=";
        assert!(validate_handshake(hdr, b"abc123=").is_ok());
        assert!(validate_handshake(hdr, b"wrong").is_err());

        // Reject oversized 64-bit length frame without panicking or allocating
        let bad = [0x81, 127, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff];
        assert!(decode_frame(&bad, 1024 * 1024).is_err());

        // Reject fragmented control frame
        let frag_ping = [0x09, 0x00];
        assert!(decode_frame(&frag_ping, 1024).is_err());

        // Encode masked frame
        let encoded = encode_frame(1, b"hi", [0x11, 0x22, 0x33, 0x44]);
        assert_eq!(encoded, vec![0x81, 0x82, 0x11, 0x22, 0x33, 0x44, b'h' ^ 0x11, b'i' ^ 0x22]);
    }
}
