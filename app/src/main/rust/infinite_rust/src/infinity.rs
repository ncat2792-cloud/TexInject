use crate::{slice_from_raw, write_error, IrError, ParseError};

const CRYPTO_MAGIC: &[u8; 8] = b"INFCRYPT";
const COMP_MAGIC: &[u8; 8] = b"INFCOMP\0";
const CRYPTO_HEADER_SIZE: usize = 64;
const COMP_HEADER_SIZE: usize = 32;
const NONCE_OFFSET: usize = 32;
const NONCE_SIZE: usize = 12;
const TAG_SIZE: usize = 16;
const MAX_BYTES: u64 = 1024 * 1024 * 1024;
const VERSION: u32 = 1;
const ALGORITHM: u32 = 1;
const ERROR_CODE: &str = "infinity_file";

fn err(msg: &str) -> ParseError {
    ParseError::new(ERROR_CODE, msg)
}

fn read_u32_le(data: &[u8], offset: usize) -> u32 {
    u32::from_le_bytes([
        data[offset],
        data[offset + 1],
        data[offset + 2],
        data[offset + 3],
    ])
}

fn read_u64_le(data: &[u8], offset: usize) -> u64 {
    u64::from_le_bytes([
        data[offset],
        data[offset + 1],
        data[offset + 2],
        data[offset + 3],
        data[offset + 4],
        data[offset + 5],
        data[offset + 6],
        data[offset + 7],
    ])
}

fn validate_common(data: &[u8], magic: &[u8; 8], header_size: usize) -> Result<u64, ParseError> {
    if (data.len() as u64) > MAX_BYTES {
        return Err(err("Infinity file exceeds its byte limit"));
    }
    if data.len() < header_size
        || &data[..8] != magic
        || read_u32_le(data, 8) != VERSION
        || read_u32_le(data, 12) != header_size as u32
        || read_u32_le(data, 16) != ALGORITHM
        || read_u32_le(data, 20) != 0
    {
        return Err(err("Infinity envelope header is invalid"));
    }
    let length = read_u64_le(data, 24);
    if length > MAX_BYTES {
        return Err(err("Infinity payload exceeds its byte limit"));
    }
    Ok(length)
}

fn parse_crypto_header(data: &[u8]) -> Result<(u64, [u8; NONCE_SIZE]), ParseError> {
    let length = validate_common(data, CRYPTO_MAGIC, CRYPTO_HEADER_SIZE)?;
    let expected_body = length
        .checked_add(TAG_SIZE as u64)
        .ok_or_else(|| err("Infinity encrypted length or reserved bytes are invalid"))?;
    let actual_body = (data.len() - CRYPTO_HEADER_SIZE) as u64;
    let reserved = &data[NONCE_OFFSET + NONCE_SIZE..CRYPTO_HEADER_SIZE];
    if actual_body != expected_body || reserved.iter().any(|&b| b != 0) {
        return Err(err(
            "Infinity encrypted length or reserved bytes are invalid",
        ));
    }
    let mut nonce = [0u8; NONCE_SIZE];
    nonce.copy_from_slice(&data[NONCE_OFFSET..NONCE_OFFSET + NONCE_SIZE]);
    Ok((length, nonce))
}

fn build_common(dst: &mut [u8], magic: &[u8; 8], header_size: u32, payload_len: u64) {
    dst.fill(0);
    dst[..8].copy_from_slice(magic);
    dst[8..12].copy_from_slice(&VERSION.to_le_bytes());
    dst[12..16].copy_from_slice(&header_size.to_le_bytes());
    dst[16..20].copy_from_slice(&ALGORITHM.to_le_bytes());
    dst[24..32].copy_from_slice(&payload_len.to_le_bytes());
}

#[no_mangle]
pub unsafe extern "C" fn ir_infinity_parse_crypto_header(
    data: *const u8,
    len: usize,
    out_payload_len: *mut u64,
    out_nonce: *mut u8,
    err_out: *mut IrError,
) -> bool {
    let slice = slice_from_raw(data, len);
    match parse_crypto_header(slice) {
        Ok((payload_len, nonce)) => {
            *out_payload_len = payload_len;
            std::ptr::copy_nonoverlapping(nonce.as_ptr(), out_nonce, NONCE_SIZE);
            true
        }
        Err(f) => {
            write_error(err_out, &f);
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_infinity_parse_comp_header(
    data: *const u8,
    len: usize,
    out_decoded_len: *mut u64,
    err_out: *mut IrError,
) -> bool {
    let slice = slice_from_raw(data, len);
    match validate_common(slice, COMP_MAGIC, COMP_HEADER_SIZE) {
        Ok(decoded_len) => {
            *out_decoded_len = decoded_len;
            true
        }
        Err(f) => {
            write_error(err_out, &f);
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_infinity_build_crypto_header(
    payload_len: u64,
    nonce: *const u8,
    out_header: *mut u8,
    err_out: *mut IrError,
) -> bool {
    let max_payload = MAX_BYTES - CRYPTO_HEADER_SIZE as u64 - TAG_SIZE as u64;
    if payload_len > max_payload {
        write_error(
            err_out,
            &err("Infinity compressed payload exceeds its byte limit"),
        );
        return false;
    }
    let dst = std::slice::from_raw_parts_mut(out_header, CRYPTO_HEADER_SIZE);
    build_common(dst, CRYPTO_MAGIC, CRYPTO_HEADER_SIZE as u32, payload_len);
    let nonce_slice = std::slice::from_raw_parts(nonce, NONCE_SIZE);
    dst[NONCE_OFFSET..NONCE_OFFSET + NONCE_SIZE].copy_from_slice(nonce_slice);
    true
}

#[no_mangle]
pub unsafe extern "C" fn ir_infinity_build_comp_header(
    plain_len: u64,
    out_header: *mut u8,
    err_out: *mut IrError,
) -> bool {
    if plain_len > MAX_BYTES {
        write_error(err_out, &err("Infinity payload exceeds its byte limit"));
        return false;
    }
    let dst = std::slice::from_raw_parts_mut(out_header, COMP_HEADER_SIZE);
    build_common(dst, COMP_MAGIC, COMP_HEADER_SIZE as u32, plain_len);
    true
}
