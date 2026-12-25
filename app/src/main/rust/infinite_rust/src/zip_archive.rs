use std::ffi::c_void;

use crate::{slice_from_raw, vec_into_raw_parts, write_error, IrBytes, IrError, ParseError};

const BUFFER_SIZE: usize = 65_536;
const EOCD_SEARCH_MAX: u64 = 65_557;
const ZIP64_SENTINEL_16: u64 = 0xffff;
const ZIP64_SENTINEL_32: u64 = 0xffff_ffff;

pub type IrZipReadCallback = unsafe extern "C" fn(*mut c_void, u64, *mut u8, usize) -> bool;

#[repr(C)]
pub struct IrZipEntry {
    pub name: IrBytes,
    pub offset: u64,
    pub compressed: u64,
    pub size: u64,
    pub crc: u32,
    pub method: u16,
    pub is_directory: bool,
}

#[repr(C)]
pub struct IrZipDirectory {
    pub entries_ptr: *mut IrZipEntry,
    pub entries_len: usize,
    pub entries_cap: usize,
}

struct ZipReader<'a, F: FnMut(u64, &mut [u8]) -> bool> {
    size: u64,
    read_fn: &'a mut F,
}

impl<'a, F: FnMut(u64, &mut [u8]) -> bool> ZipReader<'a, F> {
    fn at(&mut self, offset: u64, len: usize) -> Result<Vec<u8>, ParseError> {
        let len_u64 = len as u64;
        if offset > self.size || len_u64 > self.size - offset {
            return Err(ParseError::new("zip_truncated", "ZIP 文件不完整"));
        }
        let mut buf = vec![0u8; len];
        if len > 0 && !(self.read_fn)(offset, &mut buf) {
            return Err(ParseError::new("zip_io", "ZIP 文件读取失败"));
        }
        Ok(buf)
    }
}

fn read_le(bytes: &[u8], offset: usize, count: usize) -> Result<u64, ParseError> {
    let end = offset
        .checked_add(count)
        .ok_or_else(|| ParseError::new("zip_format", "ZIP 字段不完整"))?;
    if end > bytes.len() || count > 8 {
        return Err(ParseError::new("zip_format", "ZIP 字段不完整"));
    }
    let mut val = 0u64;
    for i in 0..count {
        val |= (bytes[offset + i] as u64) << (i * 8);
    }
    Ok(val)
}

pub(crate) fn normalize_entry_path(raw: &[u8]) -> Result<String, ParseError> {
    if raw.contains(&0) || raw.contains(&b':') {
        return Err(ParseError::new("zip_path", "ZIP 条目路径无效"));
    }
    let mut name: Vec<u8> = raw.iter().map(|&b| if b == b'\\' { b'/' } else { b }).collect();
    if name.last() == Some(&b'/') {
        name.pop();
    }
    if name.is_empty() || name.first() == Some(&b'/') || name.last() == Some(&b'/') {
        return Err(ParseError::new("zip_path", "ZIP 条目路径无效"));
    }
    let text = String::from_utf8(name).map_err(|_| ParseError::new("zip_path", "ZIP 条目路径编码无效"))?;
    for part in text.split('/') {
        if part.is_empty() || part == "." || part == ".." {
            return Err(ParseError::new("zip_path", "ZIP 条目超出资源目录"));
        }
    }
    Ok(text)
}

fn rfind_sig(haystack: &[u8], sig: &[u8; 4], max_pos: usize) -> Option<usize> {
    if haystack.len() < 4 {
        return None;
    }
    let limit = max_pos.min(haystack.len() - 4);
    for pos in (0..=limit).rev() {
        if &haystack[pos..pos + 4] == sig {
            return Some(pos);
        }
    }
    None
}

fn find_eocd<F: FnMut(u64, &mut [u8]) -> bool>(reader: &mut ZipReader<'_, F>) -> Result<u64, ParseError> {
    let length = reader.size.min(EOCD_SEARCH_MAX) as usize;
    let tail_start = reader.size - (length as u64);
    let tail = reader.at(tail_start, length)?;
    if tail.len() < 22 {
        return Err(ParseError::new("zip_format", "资源文件不是完整 ZIP"));
    }
    let mut search_from = tail.len() - 4;
    while let Some(pos) = rfind_sig(&tail, b"PK\x05\x06", search_from) {
        if tail.len() - pos >= 22 && read_le(&tail, pos + 20, 2)? == (tail.len() - pos - 22) as u64 {
            return Ok(tail_start + pos as u64);
        }
        if pos == 0 {
            break;
        }
        search_from = pos - 1;
    }
    Err(ParseError::new("zip_format", "资源文件不是完整 ZIP"))
}

fn resolve_zip64_eocd<F: FnMut(u64, &mut [u8]) -> bool>(
    reader: &mut ZipReader<'_, F>,
    end: u64,
) -> Result<(u64, u64, u64, u64), ParseError> {
    if end < 20 {
        return Err(ParseError::new("zip_format", "ZIP64 目录缺失"));
    }
    let locator = reader.at(end - 20, 20)?;
    if read_le(&locator, 0, 4)? != 0x0706_4b50
        || read_le(&locator, 4, 4)? != 0
        || read_le(&locator, 16, 4)? != 1
    {
        return Err(ParseError::new("zip_format", "ZIP64 定位记录无效"));
    }
    let stored_offset = read_le(&locator, 8, 8)?;
    let locator_pos = end - 20;
    let mut search_end = locator_pos;
    let mut eocd64_pos = None;
    while search_end >= 56 && eocd64_pos.is_none() {
        let start = search_end.saturating_sub(BUFFER_SIZE as u64);
        let block = reader.at(start, (search_end - start) as usize)?;
        let mut search_from = block.len().saturating_sub(4);
        while let Some(pos) = rfind_sig(&block, b"PK\x06\x06", search_from) {
            let candidate = start + pos as u64;
            if locator_pos - candidate >= 56 {
                let hdr12 = reader.at(candidate, 12)?;
                if read_le(&hdr12, 4, 8)? == locator_pos - candidate - 12 {
                    eocd64_pos = Some(candidate);
                    break;
                }
            }
            if pos == 0 {
                break;
            }
            search_from = pos - 1;
        }
        search_end = start.saturating_add(3);
    }
    let eocd64 = eocd64_pos.ok_or_else(|| ParseError::new("zip_format", "ZIP64 结束记录缺失"))?;
    let record = reader.at(eocd64, 56)?;
    if read_le(&record, 0, 4)? != 0x0606_4b50
        || read_le(&record, 16, 4)? != 0
        || read_le(&record, 20, 4)? != 0
        || read_le(&record, 24, 8)? != read_le(&record, 32, 8)?
    {
        return Err(ParseError::new("zip_format", "ZIP64 目录无效"));
    }
    let count = read_le(&record, 32, 8)?;
    let bytes = read_le(&record, 40, 8)?;
    let offset = read_le(&record, 48, 8)?;
    let total = bytes
        .checked_add(offset)
        .ok_or_else(|| ParseError::new("zip_format", "ZIP64 定位偏移无效"))?;
    if bytes > eocd64 || offset > eocd64 - bytes || stored_offset != total {
        return Err(ParseError::new("zip_format", "ZIP64 定位偏移无效"));
    }
    Ok((eocd64, count, bytes, offset))
}

fn parse_zip64_extra(extra: &[u8], size: &mut u64, compressed: &mut u64, offset: &mut u64) -> Result<(), ParseError> {
    let mut pos = 0usize;
    while pos + 4 <= extra.len() {
        let id = read_le(extra, pos, 2)?;
        let field_len = read_le(extra, pos + 2, 2)? as usize;
        let data_start = pos + 4;
        let data_end = data_start
            .checked_add(field_len)
            .ok_or_else(|| ParseError::new("zip_format", "ZIP64 条目尺寸缺失"))?;
        if data_end > extra.len() {
            return Err(ParseError::new("zip_format", "ZIP64 条目尺寸缺失"));
        }
        if id == 1 {
            let values = &extra[data_start..data_end];
            let mut cursor = 0usize;
            for target in [size, compressed, offset] {
                if *target == ZIP64_SENTINEL_32 {
                    *target = read_le(values, cursor, 8)?;
                    cursor += 8;
                }
            }
            return Ok(());
        }
        pos = data_end;
    }
    Err(ParseError::new("zip_format", "ZIP64 条目尺寸缺失"))
}

struct ParsedEntry {
    name: String,
    offset: u64,
    compressed: u64,
    size: u64,
    crc: u32,
    method: u16,
    is_directory: bool,
}

fn parse_directory<F: FnMut(u64, &mut [u8]) -> bool>(reader: &mut ZipReader<'_, F>) -> Result<Vec<ParsedEntry>, ParseError> {
    let mut end = find_eocd(reader)?;
    let record = reader.at(end, 22)?;
    if read_le(&record, 4, 2)? != 0
        || read_le(&record, 6, 2)? != 0
        || read_le(&record, 8, 2)? != read_le(&record, 10, 2)?
    {
        return Err(ParseError::new("zip_format", "资源包不支持分卷 ZIP"));
    }
    let mut count = read_le(&record, 10, 2)?;
    let mut bytes = read_le(&record, 12, 4)?;
    let mut offset = read_le(&record, 16, 4)?;
    if count == ZIP64_SENTINEL_16 || bytes == ZIP64_SENTINEL_32 || offset == ZIP64_SENTINEL_32 {
        (end, count, bytes, offset) = resolve_zip64_eocd(reader, end)?;
    }
    if count == 0 || bytes > end || offset > end - bytes || count > bytes / 46 {
        return Err(ParseError::new("zip_format", "ZIP 目录尺寸无效"));
    }
    let prefix = end - bytes - offset;
    let mut cursor = offset + prefix;
    let directory_start = cursor;
    let directory_end = end;

    let mut entries = Vec::with_capacity(count as usize);
    for _ in 0..count {
        let header = reader.at(cursor, 46)?;
        if read_le(&header, 0, 4)? != 0x0201_4b50 {
            return Err(ParseError::new("zip_format", "ZIP 中央条目无效"));
        }
        let flags = read_le(&header, 8, 2)?;
        let method = read_le(&header, 10, 2)? as u16;
        if (flags & 1) != 0 || (method != 0 && method != 8) {
            return Err(ParseError::new("zip_format", "ZIP 条目加密或压缩方式不支持"));
        }
        let name_size = read_le(&header, 28, 2)? as usize;
        let extra_size = read_le(&header, 30, 2)? as usize;
        let comment_size = read_le(&header, 32, 2)?;
        let disk_start = read_le(&header, 34, 2)?;
        let raw_name = reader.at(cursor + 46, name_size)?;
        let extra = reader.at(cursor + 46 + name_size as u64, extra_size)?;
        let is_directory = raw_name.ends_with(b"/") || raw_name.ends_with(b"\\");
        let clean_name = normalize_entry_path(&raw_name)?;

        let mut entry_offset = read_le(&header, 42, 4)?;
        let mut compressed = read_le(&header, 20, 4)?;
        let mut size = read_le(&header, 24, 4)?;
        let crc = read_le(&header, 16, 4)? as u32;
        if entry_offset == ZIP64_SENTINEL_32 || compressed == ZIP64_SENTINEL_32 || size == ZIP64_SENTINEL_32 {
            parse_zip64_extra(&extra, &mut size, &mut compressed, &mut entry_offset)?;
        }
        if entry_offset >= directory_start - prefix || disk_start != 0 {
            return Err(ParseError::new("zip_format", "ZIP 条目位置无效"));
        }
        let absolute_offset = entry_offset
            .checked_add(prefix)
            .ok_or_else(|| ParseError::new("zip_format", "ZIP 条目位置无效"))?;
        entries.push(ParsedEntry {
            name: clean_name,
            offset: absolute_offset,
            compressed,
            size,
            crc,
            method,
            is_directory,
        });
        cursor = cursor
            .checked_add(46u64 + name_size as u64 + extra_size as u64 + comment_size)
            .ok_or_else(|| ParseError::new("zip_format", "ZIP 条目超出目录"))?;
        if cursor > directory_end {
            return Err(ParseError::new("zip_format", "ZIP 条目超出目录"));
        }
    }
    entries.sort_by_key(|e| e.offset);
    Ok(entries)
}

pub(crate) fn validate_local_header(
    header30: &[u8],
    raw_name: &[u8],
    expected_name: &[u8],
    expected_method: u16,
    entry_offset: u64,
    compressed_size: u64,
    file_size: u64,
) -> Result<u64, ParseError> {
    if header30.len() != 30 {
        return Err(ParseError::new("zip_format", "ZIP 本地条目头长度无效"));
    }
    let sig = read_le(header30, 0, 4)?;
    let flags = read_le(header30, 6, 2)?;
    let method = read_le(header30, 8, 2)? as u16;
    let name_len = read_le(header30, 26, 2)? as usize;
    let extra_len = read_le(header30, 28, 2)?;
    if sig != 0x0403_4b50 || method != expected_method || (flags & 1) != 0 || raw_name.len() != name_len {
        return Err(ParseError::new("zip_format", "ZIP 本地条目与目录不一致"));
    }
    let clean = normalize_entry_path(raw_name)?;
    if clean.as_bytes() != expected_name {
        return Err(ParseError::new("zip_format", "ZIP 本地条目与目录不一致"));
    }
    let data_offset = entry_offset
        .checked_add(30u64 + name_len as u64 + extra_len)
        .ok_or_else(|| ParseError::new("zip_truncated", "ZIP 条目不完整"))?;
    if data_offset > file_size || compressed_size > file_size - data_offset {
        return Err(ParseError::new("zip_truncated", "ZIP 条目不完整"));
    }
    Ok(data_offset)
}

#[no_mangle]
pub unsafe extern "C" fn ir_zip_find_eocd(
    file_size: u64,
    read_cb: IrZipReadCallback,
    ctx: *mut c_void,
    out_offset: *mut u64,
    err: *mut IrError,
) -> bool {
    let mut bridge = |offset: u64, dst: &mut [u8]| read_cb(ctx, offset, dst.as_mut_ptr(), dst.len());
    let mut reader = ZipReader { size: file_size, read_fn: &mut bridge };
    match find_eocd(&mut reader) {
        Ok(pos) => {
            *out_offset = pos;
            true
        }
        Err(failure) => {
            write_error(err, &failure);
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_zip_parse_directory(
    file_size: u64,
    read_cb: IrZipReadCallback,
    ctx: *mut c_void,
    out: *mut IrZipDirectory,
    err: *mut IrError,
) -> bool {
    let mut bridge = |offset: u64, dst: &mut [u8]| read_cb(ctx, offset, dst.as_mut_ptr(), dst.len());
    let mut reader = ZipReader { size: file_size, read_fn: &mut bridge };
    match parse_directory(&mut reader) {
        Ok(parsed) => {
            let raw: Vec<IrZipEntry> = parsed
                .into_iter()
                .map(|e| IrZipEntry {
                    name: IrBytes::from_string(e.name),
                    offset: e.offset,
                    compressed: e.compressed,
                    size: e.size,
                    crc: e.crc,
                    method: e.method,
                    is_directory: e.is_directory,
                })
                .collect();
            let (entries_ptr, entries_len, entries_cap) = vec_into_raw_parts(raw);
            *out = IrZipDirectory { entries_ptr, entries_len, entries_cap };
            true
        }
        Err(failure) => {
            write_error(err, &failure);
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_zip_directory_free(dir: *mut IrZipDirectory) {
    if dir.is_null() {
        return;
    }
    let d = &mut *dir;
    if !d.entries_ptr.is_null() && d.entries_cap > 0 {
        let entries = Vec::from_raw_parts(d.entries_ptr, d.entries_len, d.entries_cap);
        for entry in entries {
            crate::ir_bytes_free(entry.name);
        }
        d.entries_ptr = std::ptr::null_mut();
        d.entries_len = 0;
        d.entries_cap = 0;
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_zip_validate_local_header(
    header30: *const u8,
    name: *const u8,
    name_len: usize,
    expected_name: *const u8,
    expected_name_len: usize,
    expected_method: u16,
    entry_offset: u64,
    compressed_size: u64,
    file_size: u64,
    out_data_offset: *mut u64,
    err: *mut IrError,
) -> bool {
    let hdr = slice_from_raw(header30, 30);
    let raw_name = slice_from_raw(name, name_len);
    let exp_name = slice_from_raw(expected_name, expected_name_len);
    match validate_local_header(hdr, raw_name, exp_name, expected_method, entry_offset, compressed_size, file_size) {
        Ok(offset) => {
            *out_data_offset = offset;
            true
        }
        Err(failure) => {
            write_error(err, &failure);
            false
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn blocks_path_traversal_and_drive_letters() {
        assert!(normalize_entry_path(b"../evil.txt").is_err());
        assert!(normalize_entry_path(b"textures/../../evil.png").is_err());
        assert!(normalize_entry_path(b"/etc/passwd").is_err());
        assert!(normalize_entry_path(b"C:evil.txt").is_err());
        assert!(normalize_entry_path(b"a\0b.png").is_err());
        assert_eq!(normalize_entry_path(b"textures\\blocks\\stone.png").unwrap(), "textures/blocks/stone.png");
    }
}
