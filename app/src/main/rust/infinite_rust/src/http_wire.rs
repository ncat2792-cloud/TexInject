use std::collections::BTreeMap;

use crate::{slice_from_raw, vec_into_raw_parts, write_error, IrBytes, IrError, ParseError};

const MAX_HEADER_BYTES: usize = 64 * 1024;
const MAX_CHUNK_LINE_BYTES: usize = 8 * 1024;
const MAX_PORT: u64 = 65_535;

#[repr(C)]
pub struct IrHttpUrl {
    pub scheme: IrBytes,
    pub host: IrBytes,
    pub port: IrBytes,
    pub authority: IrBytes,
    pub path: IrBytes,
}

#[repr(C)]
pub struct IrHttpHeader {
    pub name: IrBytes,
    pub value: IrBytes,
}

#[repr(C)]
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum IrHttpParseStatus {
    NeedMore = 0,
    Ready = 1,
    Error = 2,
}

#[repr(C)]
pub struct IrHttpHead {
    pub status: i32,
    pub consumed: usize,
    pub headers_ptr: *mut IrHttpHeader,
    pub headers_len: usize,
    pub headers_cap: usize,
    pub cookies_ptr: *mut IrBytes,
    pub cookies_len: usize,
    pub cookies_cap: usize,
}

fn trim_ows(text: &str) -> &str {
    text.trim_matches(|c| c == ' ' || c == '\t' || c == '\r')
}

fn parse_unsigned(text: &str, radix: u32) -> Result<u64, ParseError> {
    if text.is_empty() || !text.bytes().all(|b| b.is_ascii_alphanumeric()) {
        return Err(ParseError::new("http_format", "HTTP 长度字段无效"));
    }
    u64::from_str_radix(text, radix)
        .map_err(|_| ParseError::new("http_format", "HTTP 长度字段无效"))
}

pub(crate) struct ParsedUrl {
    pub scheme: String,
    pub host: String,
    pub port: String,
    pub authority: String,
    pub path: String,
}

pub(crate) fn parse_url(raw: &[u8]) -> Result<ParsedUrl, ParseError> {
    let text = std::str::from_utf8(raw)
        .map_err(|_| ParseError::new("invalid_url", "网络地址必须为有效的 HTTP 或 HTTPS 地址"))?;
    let Some(scheme_end) = text.find("://") else {
        return Err(ParseError::new("invalid_url", "网络地址必须为有效的 HTTP 或 HTTPS 地址"));
    };
    let scheme = text[..scheme_end].to_ascii_lowercase();
    if (scheme != "http" && scheme != "https")
        || text.bytes().any(|b| matches!(b, b'\r' | b'\n' | b'\t' | b' '))
    {
        return Err(ParseError::new("invalid_url", "网络地址必须为有效的 HTTP 或 HTTPS 地址"));
    }
    let after = &text[scheme_end + 3..];
    let boundary = after.find(['/', '?', '#']).unwrap_or(after.len());
    let authority = &after[..boundary];
    if authority.is_empty() || authority.contains('@') {
        return Err(ParseError::new("invalid_url", "网络地址缺少主机"));
    }
    let (host, port_at) = if authority.starts_with('[') {
        let Some(closing) = authority.find(']') else {
            return Err(ParseError::new("invalid_url", "IPv6 地址格式错误"));
        };
        (&authority[1..closing], closing + 1)
    } else {
        let colon = authority.find(':').unwrap_or(authority.len());
        (&authority[..colon], colon)
    };
    let port = if port_at < authority.len() {
        if authority.as_bytes()[port_at] != b':' {
            return Err(ParseError::new("invalid_url", "端口格式错误"));
        }
        let port_str = &authority[port_at + 1..];
        let port_num = parse_unsigned(port_str, 10)?;
        if port_num == 0 || port_num > MAX_PORT {
            return Err(ParseError::new("invalid_url", "端口超出范围"));
        }
        port_str.to_string()
    } else if scheme == "https" {
        "443".to_string()
    } else {
        "80".to_string()
    };
    let mut path = if boundary == after.len() {
        "/".to_string()
    } else {
        let tail = &after[boundary..];
        let frag = tail.find('#').unwrap_or(tail.len());
        tail[..frag].to_string()
    };
    if path.is_empty() || !path.starts_with('/') {
        path.insert(0, '/');
    }
    Ok(ParsedUrl {
        scheme,
        host: host.to_string(),
        port,
        authority: authority.to_string(),
        path,
    })
}

pub(crate) fn resolve_redirect(
    from_scheme: &[u8],
    from_authority: &[u8],
    from_path: &[u8],
    location: &[u8],
) -> Result<String, ParseError> {
    let scheme = std::str::from_utf8(from_scheme)
        .map_err(|_| ParseError::new("invalid_url", "重定向源协议无效"))?;
    let authority = std::str::from_utf8(from_authority)
        .map_err(|_| ParseError::new("invalid_url", "重定向源主机无效"))?;
    let path_full = std::str::from_utf8(from_path)
        .map_err(|_| ParseError::new("invalid_url", "重定向源路径无效"))?;
    let loc = std::str::from_utf8(location)
        .map_err(|_| ParseError::new("invalid_url", "重定向目标地址编码无效"))?;
    if loc.contains("://") {
        parse_url(location)?;
        return Ok(loc.to_string());
    }
    if loc.starts_with("//") {
        return Ok(format!("{scheme}:{loc}"));
    }
    let origin = format!("{scheme}://{authority}");
    if loc.starts_with('/') {
        return Ok(format!("{origin}{loc}"));
    }
    let query_pos = path_full.find('?').unwrap_or(path_full.len());
    let base_path = &path_full[..query_pos];
    if loc.starts_with('?') {
        return Ok(format!("{origin}{base_path}{loc}"));
    }
    let dir = match base_path.rfind('/') {
        Some(idx) => &base_path[..=idx],
        None => "/",
    };
    Ok(format!("{origin}{dir}{loc}"))
}

fn find_subslice(haystack: &[u8], needle: &[u8]) -> Option<usize> {
    if needle.is_empty() || haystack.len() < needle.len() {
        return None;
    }
    haystack.windows(needle.len()).position(|w| w == needle)
}

pub(crate) struct ParsedHead {
    pub status: i32,
    pub consumed: usize,
    pub headers: Vec<(String, String)>,
    pub cookies: Vec<String>,
}

pub(crate) fn parse_head(buf: &[u8]) -> Result<Option<ParsedHead>, ParseError> {
    let Some(end) = find_subslice(buf, b"\r\n\r\n") else {
        if buf.len() > MAX_HEADER_BYTES {
            return Err(ParseError::new("http_format", "HTTP 响应头超出大小限制"));
        }
        return Ok(None);
    };
    if end > MAX_HEADER_BYTES {
        return Err(ParseError::new("http_format", "HTTP 响应头超出大小限制"));
    }
    let text = std::str::from_utf8(&buf[..end])
        .map_err(|_| ParseError::new("http_format", "HTTP 响应头编码无效"))?;
    let mut lines = text.split("\r\n");
    let status_line = lines
        .next()
        .ok_or_else(|| ParseError::new("http_format", "HTTP 状态行无效"))?;
    let mut parts = status_line.split_ascii_whitespace();
    let protocol = parts.next().unwrap_or("");
    let code_str = parts.next().unwrap_or("");
    let status: i32 = code_str
        .parse()
        .map_err(|_| ParseError::new("http_format", "HTTP 状态行无效"))?;
    if !protocol.starts_with("HTTP/1.") || !(100..=599).contains(&status) {
        return Err(ParseError::new("http_format", "HTTP 状态行无效"));
    }
    let mut merged: BTreeMap<String, String> = BTreeMap::new();
    let mut cookies = Vec::new();
    for line in lines {
        let Some((raw_name, raw_value)) = line.split_once(':') else {
            return Err(ParseError::new("http_format", "HTTP 响应头无效"));
        };
        let name = raw_name.to_ascii_lowercase();
        let value = trim_ows(raw_value);
        if name == "set-cookie" {
            cookies.push(value.to_string());
        }
        merged
            .entry(name)
            .and_modify(|existing| {
                existing.push_str(", ");
                existing.push_str(value);
            })
            .or_insert_with(|| value.to_string());
    }
    Ok(Some(ParsedHead {
        status,
        consumed: end + 4,
        headers: merged.into_iter().collect(),
        cookies,
    }))
}

pub(crate) fn parse_content_length(raw: &[u8]) -> Result<u64, ParseError> {
    let text = std::str::from_utf8(raw)
        .map_err(|_| ParseError::new("http_format", "HTTP 长度字段无效"))?;
    if text.is_empty() || text.ends_with(',') {
        return Err(ParseError::new("http_format", "HTTP 长度字段无效"));
    }
    let mut expected: Option<u64> = None;
    for part in text.split(',') {
        let value = parse_unsigned(trim_ows(part), 10)?;
        if let Some(prev) = expected {
            if prev != value {
                return Err(ParseError::new("http_format", "HTTP 长度字段冲突"));
            }
        } else {
            expected = Some(value);
        }
    }
    expected.ok_or_else(|| ParseError::new("http_format", "HTTP 长度字段无效"))
}

pub(crate) fn parse_chunk_size(buf: &[u8]) -> Result<Option<(u64, usize)>, ParseError> {
    let Some(end) = find_subslice(buf, b"\r\n") else {
        if buf.len() > MAX_CHUNK_LINE_BYTES {
            return Err(ParseError::new("http_format", "HTTP 分块头超出限制"));
        }
        return Ok(None);
    };
    if end > MAX_CHUNK_LINE_BYTES {
        return Err(ParseError::new("http_format", "HTTP 分块头超出限制"));
    }
    let line = std::str::from_utf8(&buf[..end])
        .map_err(|_| ParseError::new("http_format", "HTTP 长度字段无效"))?;
    let hex_part = line.split(';').next().unwrap_or("");
    let size = parse_unsigned(hex_part, 16)?;
    Ok(Some((size, end + 2)))
}

pub(crate) fn parse_chunk_trailers(buf: &[u8]) -> Result<Option<usize>, ParseError> {
    let mut pos = 0usize;
    loop {
        let Some(rel) = find_subslice(&buf[pos..], b"\r\n") else {
            if buf.len() > MAX_HEADER_BYTES {
                return Err(ParseError::new("http_format", "HTTP 分块尾部超出限制"));
            }
            return Ok(None);
        };
        if rel == 0 {
            return Ok(Some(pos + 2));
        }
        pos = pos
            .checked_add(rel + 2)
            .ok_or_else(|| ParseError::new("http_format", "HTTP 分块尾部超出限制"))?;
        if pos > MAX_HEADER_BYTES {
            return Err(ParseError::new("http_format", "HTTP 分块尾部超出限制"));
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_http_parse_url(
    text: *const u8,
    len: usize,
    out: *mut IrHttpUrl,
    err: *mut IrError,
) -> bool {
    match parse_url(slice_from_raw(text, len)) {
        Ok(u) => {
            *out = IrHttpUrl {
                scheme: IrBytes::from_string(u.scheme),
                host: IrBytes::from_string(u.host),
                port: IrBytes::from_string(u.port),
                authority: IrBytes::from_string(u.authority),
                path: IrBytes::from_string(u.path),
            };
            true
        }
        Err(f) => {
            write_error(err, &f);
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_http_url_free(url: *mut IrHttpUrl) {
    if url.is_null() {
        return;
    }
    let u = &mut *url;
    crate::ir_bytes_free(std::mem::replace(&mut u.scheme, IrBytes::empty()));
    crate::ir_bytes_free(std::mem::replace(&mut u.host, IrBytes::empty()));
    crate::ir_bytes_free(std::mem::replace(&mut u.port, IrBytes::empty()));
    crate::ir_bytes_free(std::mem::replace(&mut u.authority, IrBytes::empty()));
    crate::ir_bytes_free(std::mem::replace(&mut u.path, IrBytes::empty()));
}

#[no_mangle]
pub unsafe extern "C" fn ir_http_redirect(
    scheme: *const u8,
    scheme_len: usize,
    authority: *const u8,
    authority_len: usize,
    path: *const u8,
    path_len: usize,
    location: *const u8,
    location_len: usize,
    out: *mut IrBytes,
    err: *mut IrError,
) -> bool {
    match resolve_redirect(
        slice_from_raw(scheme, scheme_len),
        slice_from_raw(authority, authority_len),
        slice_from_raw(path, path_len),
        slice_from_raw(location, location_len),
    ) {
        Ok(next) => {
            *out = IrBytes::from_string(next);
            true
        }
        Err(f) => {
            write_error(err, &f);
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_http_parse_head(
    buf: *const u8,
    len: usize,
    out: *mut IrHttpHead,
    err: *mut IrError,
) -> IrHttpParseStatus {
    match parse_head(slice_from_raw(buf, len)) {
        Ok(Some(head)) => {
            let hdrs: Vec<IrHttpHeader> = head
                .headers
                .into_iter()
                .map(|(k, v)| IrHttpHeader {
                    name: IrBytes::from_string(k),
                    value: IrBytes::from_string(v),
                })
                .collect();
            let cks: Vec<IrBytes> = head.cookies.into_iter().map(IrBytes::from_string).collect();
            let (headers_ptr, headers_len, headers_cap) = vec_into_raw_parts(hdrs);
            let (cookies_ptr, cookies_len, cookies_cap) = vec_into_raw_parts(cks);
            *out = IrHttpHead {
                status: head.status,
                consumed: head.consumed,
                headers_ptr,
                headers_len,
                headers_cap,
                cookies_ptr,
                cookies_len,
                cookies_cap,
            };
            IrHttpParseStatus::Ready
        }
        Ok(None) => IrHttpParseStatus::NeedMore,
        Err(f) => {
            write_error(err, &f);
            IrHttpParseStatus::Error
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_http_head_free(head: *mut IrHttpHead) {
    if head.is_null() {
        return;
    }
    let h = &mut *head;
    if !h.headers_ptr.is_null() && h.headers_cap > 0 {
        for item in Vec::from_raw_parts(h.headers_ptr, h.headers_len, h.headers_cap) {
            crate::ir_bytes_free(item.name);
            crate::ir_bytes_free(item.value);
        }
        h.headers_ptr = std::ptr::null_mut();
        h.headers_len = 0;
        h.headers_cap = 0;
    }
    if !h.cookies_ptr.is_null() && h.cookies_cap > 0 {
        for item in Vec::from_raw_parts(h.cookies_ptr, h.cookies_len, h.cookies_cap) {
            crate::ir_bytes_free(item);
        }
        h.cookies_ptr = std::ptr::null_mut();
        h.cookies_len = 0;
        h.cookies_cap = 0;
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_http_parse_content_length(
    text: *const u8,
    len: usize,
    out: *mut u64,
    err: *mut IrError,
) -> bool {
    match parse_content_length(slice_from_raw(text, len)) {
        Ok(v) => {
            *out = v;
            true
        }
        Err(f) => {
            write_error(err, &f);
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_http_parse_chunk_size(
    buf: *const u8,
    len: usize,
    out_size: *mut u64,
    out_consumed: *mut usize,
    err: *mut IrError,
) -> IrHttpParseStatus {
    match parse_chunk_size(slice_from_raw(buf, len)) {
        Ok(Some((size, consumed))) => {
            *out_size = size;
            *out_consumed = consumed;
            IrHttpParseStatus::Ready
        }
        Ok(None) => IrHttpParseStatus::NeedMore,
        Err(f) => {
            write_error(err, &f);
            IrHttpParseStatus::Error
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_http_parse_chunk_trailers(
    buf: *const u8,
    len: usize,
    out_consumed: *mut usize,
    err: *mut IrError,
) -> IrHttpParseStatus {
    match parse_chunk_trailers(slice_from_raw(buf, len)) {
        Ok(Some(consumed)) => {
            *out_consumed = consumed;
            IrHttpParseStatus::Ready
        }
        Ok(None) => IrHttpParseStatus::NeedMore,
        Err(f) => {
            write_error(err, &f);
            IrHttpParseStatus::Error
        }
    }
}
