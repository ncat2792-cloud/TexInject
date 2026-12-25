use crate::raw_nbt_json::{decode_base64, nbt_err, parse_json_root, JsonVal, MAX_DEPTH};
use crate::{slice_from_raw, write_error, IrBytes, IrError, ParseError};
use std::collections::HashMap;

const MAX_BYTES: usize = 64 * 1024 * 1024;
const ERR_ENT: &str = "world_export_entities";

const TAG_END: u8 = 0;
const TAG_BYTE: u8 = 1;
const TAG_SHORT: u8 = 2;
const TAG_INT: u8 = 3;
const TAG_LONG: u8 = 4;
const TAG_FLOAT: u8 = 5;
const TAG_DOUBLE: u8 = 6;
const TAG_BYTE_ARRAY: u8 = 7;
const TAG_STRING: u8 = 8;
const TAG_LIST: u8 = 9;
const TAG_COMPOUND: u8 = 10;
const TAG_INT_ARRAY: u8 = 11;
const TAG_LONG_ARRAY: u8 = 12;

#[repr(C)]
#[derive(Clone, Copy)]
pub struct IrSlice {
    pub ptr: *const u8,
    pub len: usize,
}

#[repr(C)]
pub struct IrCommandBlockNbtView {
    pub mode: u16,
    pub flags: u8,
    pub tick_delay: i32,
    pub command: IrSlice,
    pub last_output: IrSlice,
    pub name: IrSlice,
    pub filtered_name: IrSlice,
}

#[repr(C)]
pub struct IrBlockEntityNbtView {
    pub position: [i32; 3],
    pub identifier: IrSlice,
    pub entity_json: IrSlice,
    pub has_command: bool,
    pub command: IrCommandBlockNbtView,
}

fn ent_err(msg: &str) -> ParseError {
    ParseError::new(ERR_ENT, msg)
}

fn as_obj<'a>(v: &'a JsonVal) -> Result<&'a HashMap<String, JsonVal>, ParseError> {
    match v {
        JsonVal::Obj(m) => Ok(m),
        _ => Err(nbt_err("NBT 节点必须为对象")),
    }
}

fn int_field(obj: &HashMap<String, JsonVal>, key: &str) -> Result<i64, ParseError> {
    match obj.get(key) {
        Some(JsonVal::Num(n))
            if n.fract() == 0.0 && *n >= -9007199254740992.0 && *n <= 9007199254740992.0 =>
        {
            Ok(*n as i64)
        }
        _ => Err(nbt_err("NBT 整数字段无效")),
    }
}

fn i32_field(obj: &HashMap<String, JsonVal>, key: &str) -> Result<i32, ParseError> {
    let v = int_field(obj, key)?;
    i32::try_from(v).map_err(|_| nbt_err("NBT 整数字段越界"))
}

fn str_field<'a>(obj: &'a HashMap<String, JsonVal>, key: &str) -> Result<&'a str, ParseError> {
    match obj.get(key) {
        Some(JsonVal::Str(s)) => Ok(s.as_str()),
        _ => Err(nbt_err("NBT 字符串字段无效")),
    }
}

fn append_int(out: &mut Vec<u8>, value: u64, width: usize, little: bool) {
    for i in 0..width {
        let shift = if little { i } else { width - 1 - i } * 8;
        out.push((value >> shift) as u8);
    }
}

fn append_text(out: &mut Vec<u8>, text: &[u8], little: bool) -> Result<(), ParseError> {
    if text.len() > u16::MAX as usize {
        return Err(nbt_err("NBT 字符串超过长度限制"));
    }
    append_int(out, text.len() as u64, 2, little);
    out.extend_from_slice(text);
    Ok(())
}

fn encode_payload(
    node: &HashMap<String, JsonVal>,
    out: &mut Vec<u8>,
    depth: usize,
    little: bool,
) -> Result<(), ParseError> {
    if depth >= MAX_DEPTH {
        return Err(nbt_err("NBT 嵌套超过 64 层"));
    }
    if out.len() > MAX_BYTES {
        return Err(nbt_err("NBT 超过 64 MiB 限制"));
    }
    let tag_type =
        u8::try_from(i32_field(node, "type")?).map_err(|_| nbt_err("NBT 节点类型不受支持"))?;
    match tag_type {
        TAG_BYTE => {
            let n = i8::try_from(int_field(node, "value")?).map_err(|_| nbt_err("NBT Byte 越界"))?;
            out.push(n as u8);
        }
        TAG_SHORT => {
            let n =
                i16::try_from(int_field(node, "value")?).map_err(|_| nbt_err("NBT Short 越界"))?;
            append_int(out, n as u16 as u64, 2, little);
        }
        TAG_INT => append_int(out, i32_field(node, "value")? as u32 as u64, 4, little),
        TAG_LONG => {
            let n: i64 = str_field(node, "value")?
                .parse()
                .map_err(|_| nbt_err("NBT Int64 文本无效"))?;
            append_int(out, n as u64, 8, little);
        }
        TAG_FLOAT => {
            let bits: u64 = str_field(node, "value")?
                .parse()
                .map_err(|_| nbt_err("NBT 位模式文本无效"))?;
            if bits > u32::MAX as u64 {
                return Err(nbt_err("NBT Float 位模式越界"));
            }
            append_int(out, bits, 4, little);
        }
        TAG_DOUBLE => {
            let bits: u64 = str_field(node, "value")?
                .parse()
                .map_err(|_| nbt_err("NBT 位模式文本无效"))?;
            append_int(out, bits, 8, little);
        }
        TAG_BYTE_ARRAY | TAG_STRING => {
            let b64 = str_field(node, "value").map_err(|_| nbt_err("NBT 字节或字符串值无效"))?;
            let bytes = decode_base64(b64)?;
            if tag_type == TAG_BYTE_ARRAY {
                append_int(out, bytes.len() as u64, 4, little);
            } else {
                if bytes.len() > u16::MAX as usize {
                    return Err(nbt_err("NBT 字符串超过长度限制"));
                }
                append_int(out, bytes.len() as u64, 2, little);
            }
            out.extend_from_slice(&bytes);
        }
        TAG_LIST => {
            let arr = match node.get("value") {
                Some(JsonVal::Arr(a)) => a,
                _ => return Err(nbt_err("NBT List 值无效")),
            };
            let child = match node.get("elementType") {
                Some(JsonVal::Num(n)) if n.fract() == 0.0 => *n as i64,
                _ => 0,
            };
            if !(TAG_BYTE as i64..=TAG_LONG_ARRAY as i64).contains(&child)
                && (!arr.is_empty() || child != 0)
            {
                return Err(nbt_err("NBT List 元素类型无效"));
            }
            out.push(child as u8);
            append_int(out, arr.len() as u64, 4, little);
            for item in arr {
                let m = as_obj(item)?;
                if i32_field(m, "type")? as i64 != child {
                    return Err(nbt_err("NBT List 元素类型不一致"));
                }
                encode_payload(m, out, depth + 1, little)?;
            }
        }
        TAG_COMPOUND => {
            let arr = match node.get("value") {
                Some(JsonVal::Arr(a)) => a,
                _ => return Err(nbt_err("NBT Compound 值无效")),
            };
            for entry in arr {
                let em = as_obj(entry).map_err(|_| nbt_err("NBT Compound 成员无效"))?;
                let name = decode_base64(str_field(em, "name")?)?;
                let tag = em
                    .get("tag")
                    .ok_or_else(|| nbt_err("NBT Compound 成员缺少标签"))
                    .and_then(as_obj)?;
                let child = i32_field(tag, "type")?;
                if !(TAG_BYTE as i32..=TAG_LONG_ARRAY as i32).contains(&child) {
                    return Err(nbt_err("NBT Compound 子节点类型无效"));
                }
                out.push(child as u8);
                append_text(out, &name, little)?;
                encode_payload(tag, out, depth + 1, little)?;
            }
            out.push(TAG_END);
        }
        TAG_INT_ARRAY => {
            let arr = match node.get("value") {
                Some(JsonVal::Arr(a)) => a,
                _ => return Err(nbt_err("NBT IntArray 值无效")),
            };
            append_int(out, arr.len() as u64, 4, little);
            for item in arr {
                match item {
                    JsonVal::Num(n)
                        if n.fract() == 0.0 && *n >= i32::MIN as f64 && *n <= i32::MAX as f64 =>
                    {
                        append_int(out, (*n as i32) as u32 as u64, 4, little);
                    }
                    _ => return Err(nbt_err("NBT IntArray 元素无效")),
                }
            }
        }
        TAG_LONG_ARRAY => {
            let arr = match node.get("value") {
                Some(JsonVal::Arr(a)) => a,
                _ => return Err(nbt_err("NBT LongArray 值无效")),
            };
            append_int(out, arr.len() as u64, 4, little);
            for item in arr {
                let v: i64 = match item {
                    JsonVal::Str(s) => s.parse().map_err(|_| nbt_err("NBT LongArray 元素无效"))?,
                    JsonVal::Num(n) if n.fract() == 0.0 => *n as i64,
                    _ => return Err(nbt_err("NBT LongArray 元素无效")),
                };
                append_int(out, v as u64, 8, little);
            }
        }
        _ => return Err(nbt_err("NBT 节点类型不受支持")),
    }
    Ok(())
}

fn is_command_field(name: &[u8]) -> bool {
    matches!(
        name,
        b"Command"
            | b"LastOutput"
            | b"CustomName"
            | b"FilteredName"
            | b"LPCommandMode"
            | b"TickDelay"
            | b"SuccessCount"
            | b"powered"
            | b"auto"
            | b"conditionMet"
            | b"LPCondionalMode"
            | b"LPRedstoneMode"
            | b"TrackOutput"
            | b"ExecuteOnFirstTick"
    )
}

fn append_be_byte(out: &mut Vec<u8>, name: &[u8], val: u8) -> Result<(), ParseError> {
    out.push(TAG_BYTE);
    append_text(out, name, false)?;
    out.push(val);
    Ok(())
}

fn append_be_int(out: &mut Vec<u8>, name: &[u8], val: u32) -> Result<(), ParseError> {
    out.push(TAG_INT);
    append_text(out, name, false)?;
    append_int(out, val as u64, 4, false);
    Ok(())
}

fn append_be_str(out: &mut Vec<u8>, name: &[u8], val: &[u8]) -> Result<(), ParseError> {
    out.push(TAG_STRING);
    append_text(out, name, false)?;
    append_text(out, val, false)
}

fn append_be_pos(out: &mut Vec<u8>, name: &[u8], pos: [i32; 3]) -> Result<(), ParseError> {
    out.push(TAG_INT_ARRAY);
    append_text(out, name, false)?;
    append_int(out, 3, 4, false);
    for c in pos {
        append_int(out, c as u32 as u64, 4, false);
    }
    Ok(())
}

unsafe fn slice_of<'a>(s: IrSlice) -> &'a [u8] {
    slice_from_raw(s.ptr, s.len)
}

unsafe fn append_command_fields(
    out: &mut Vec<u8>,
    cmd: &IrCommandBlockNbtView,
) -> Result<(), ParseError> {
    if cmd.mode > 2 || (cmd.flags & !15u8) != 0 || cmd.tick_delay < 0 {
        return Err(nbt_err("命令方块字段无效"));
    }
    let cond = u8::from((cmd.flags & 4) != 0);
    let redstone = u8::from((cmd.flags & 8) != 0);
    append_be_byte(out, b"ExecuteOnFirstTick", u8::from((cmd.flags & 1) != 0))?;
    append_be_byte(out, b"TrackOutput", u8::from((cmd.flags & 2) != 0))?;
    append_be_byte(out, b"conditionMet", cond)?;
    append_be_byte(out, b"LPCondionalMode", cond)?;
    append_be_byte(out, b"LPRedstoneMode", redstone)?;
    append_be_byte(out, b"auto", u8::from(redstone == 0))?;
    append_be_byte(out, b"powered", 0)?;
    append_be_int(out, b"LPCommandMode", cmd.mode as u32)?;
    append_be_int(out, b"TickDelay", cmd.tick_delay as u32)?;
    append_be_int(out, b"SuccessCount", 0)?;
    append_be_str(out, b"Command", slice_of(cmd.command))?;
    append_be_str(out, b"LastOutput", slice_of(cmd.last_output))?;
    append_be_str(out, b"CustomName", slice_of(cmd.name))?;
    append_be_str(out, b"FilteredName", slice_of(cmd.filtered_name))
}

fn append_compound_entries(
    out: &mut Vec<u8>,
    root: &HashMap<String, JsonVal>,
    skip_cmd: bool,
    skip_identity: bool,
) -> Result<(), ParseError> {
    let entries = match root.get("value") {
        Some(JsonVal::Arr(a)) => a,
        _ => return Err(nbt_err("NBT Compound 值无效")),
    };
    for entry in entries {
        let em = as_obj(entry).map_err(|_| nbt_err("NBT Compound 成员无效"))?;
        let name = decode_base64(str_field(em, "name")?)?;
        if skip_identity && (name == b"id" || name == b"pos") {
            continue;
        }
        if skip_cmd && is_command_field(&name) {
            continue;
        }
        let tag = em
            .get("tag")
            .ok_or_else(|| nbt_err("NBT Compound 成员缺少标签"))
            .and_then(as_obj)?;
        let child = i32_field(tag, "type")?;
        if !(TAG_BYTE as i32..=TAG_LONG_ARRAY as i32).contains(&child) {
            return Err(nbt_err("NBT Compound 子节点类型无效"));
        }
        out.push(child as u8);
        append_text(out, &name, false)?;
        encode_payload(tag, out, 0, false)?;
    }
    Ok(())
}

fn extract_raw_root(
    json_bytes: &[u8],
    has_command: bool,
) -> Result<Option<HashMap<String, JsonVal>>, ParseError> {
    if json_bytes.is_empty() {
        return if has_command {
            Ok(None)
        } else {
            Err(ent_err("方块实体缺少完整 rawNbt，无法保留"))
        };
    }
    let parsed = parse_json_root(json_bytes)?;
    let mut top = match parsed {
        JsonVal::Obj(m) => m,
        _ => return Err(nbt_err("方块实体 JSON 必须为对象")),
    };
    let root = match top.remove("rawNbt") {
        Some(JsonVal::Obj(m)) => m,
        _ => {
            return if has_command {
                Ok(None)
            } else {
                Err(ent_err("方块实体缺少完整 rawNbt，无法保留"))
            }
        }
    };
    if i32_field(&root, "type")? != TAG_COMPOUND as i32 {
        return Err(nbt_err("方块实体根标签必须为 Compound"));
    }
    Ok(Some(root))
}

unsafe fn finish(res: Result<Vec<u8>, ParseError>, out: *mut IrBytes, err: *mut IrError) -> bool {
    match res {
        Ok(buf) => {
            *out = IrBytes::from_vec(buf);
            true
        }
        Err(e) => {
            write_error(err, &e);
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_raw_nbt_encode_bedrock(
    entity_json_ptr: *const u8,
    entity_json_len: usize,
    out: *mut IrBytes,
    err: *mut IrError,
) -> bool {
    let input = slice_from_raw(entity_json_ptr, entity_json_len);
    let res = (|| -> Result<Vec<u8>, ParseError> {
        let root = extract_raw_root(input, false)?.unwrap();
        let mut buf = Vec::new();
        buf.push(TAG_COMPOUND);
        append_text(&mut buf, &[], true)?;
        encode_payload(&root, &mut buf, 0, true)?;
        if buf.len() > MAX_BYTES {
            return Err(nbt_err("NBT 超过 64 MiB 限制"));
        }
        Ok(buf)
    })();
    finish(res, out, err)
}

#[no_mangle]
pub unsafe extern "C" fn ir_raw_nbt_encode_sponge(
    entities_ptr: *const IrBlockEntityNbtView,
    entities_len: usize,
    out: *mut IrBytes,
    err: *mut IrError,
) -> bool {
    let entities = if entities_len == 0 {
        &[]
    } else {
        std::slice::from_raw_parts(entities_ptr, entities_len)
    };
    let res = (|| -> Result<Vec<u8>, ParseError> {
        let mut buf = Vec::new();
        buf.push(TAG_LIST);
        append_text(&mut buf, b"BlockEntities", false)?;
        buf.push(TAG_COMPOUND);
        append_int(&mut buf, entities.len() as u64, 4, false);
        for entity in entities {
            let root = extract_raw_root(slice_of(entity.entity_json), entity.has_command)?;
            append_be_str(&mut buf, b"Id", slice_of(entity.identifier))?;
            append_be_pos(&mut buf, b"Pos", entity.position)?;
            buf.push(TAG_COMPOUND);
            append_text(&mut buf, b"Data", false)?;
            if let Some(ref r) = root {
                append_compound_entries(&mut buf, r, entity.has_command, false)?;
            }
            if entity.has_command {
                append_command_fields(&mut buf, &entity.command)?;
            }
            buf.push(TAG_END);
            buf.push(TAG_END);
        }
        if buf.len() > MAX_BYTES {
            return Err(nbt_err("NBT 超过 64 MiB 限制"));
        }
        Ok(buf)
    })();
    finish(res, out, err)
}

#[no_mangle]
pub unsafe extern "C" fn ir_raw_nbt_encode_litematic(
    entities_ptr: *const IrBlockEntityNbtView,
    entities_len: usize,
    out: *mut IrBytes,
    err: *mut IrError,
) -> bool {
    let entities = if entities_len == 0 {
        &[]
    } else {
        std::slice::from_raw_parts(entities_ptr, entities_len)
    };
    let res = (|| -> Result<Vec<u8>, ParseError> {
        let mut buf = Vec::new();
        buf.push(TAG_LIST);
        append_text(&mut buf, b"TileEntities", false)?;
        buf.push(TAG_COMPOUND);
        append_int(&mut buf, entities.len() as u64, 4, false);
        for entity in entities {
            let root = extract_raw_root(slice_of(entity.entity_json), entity.has_command)?;
            if entity.has_command {
                if let Some(ref r) = root {
                    append_compound_entries(&mut buf, r, true, true)?;
                }
                append_command_fields(&mut buf, &entity.command)?;
                append_be_str(&mut buf, b"id", slice_of(entity.identifier))?;
                append_be_pos(&mut buf, b"pos", entity.position)?;
                buf.push(TAG_END);
                continue;
            }
            let r = root.as_ref().unwrap();
            let entries = match r.get("value") {
                Some(JsonVal::Arr(a)) => a,
                _ => return Err(nbt_err("NBT Compound 值无效")),
            };
            let mut has_id = false;
            for entry in entries {
                let em = as_obj(entry).map_err(|_| nbt_err("NBT Compound 成员无效"))?;
                let name = decode_base64(str_field(em, "name")?)?;
                if name == b"pos" {
                    continue;
                }
                let tag = em
                    .get("tag")
                    .ok_or_else(|| nbt_err("NBT Compound 成员缺少标签"))
                    .and_then(as_obj)?;
                let child = i32_field(tag, "type")?;
                if !(TAG_BYTE as i32..=TAG_LONG_ARRAY as i32).contains(&child) {
                    return Err(nbt_err("NBT Compound 子节点类型无效"));
                }
                if name == b"id" {
                    if child != TAG_STRING as i32 {
                        return Err(nbt_err("Litematic 方块实体 id 必须为字符串"));
                    }
                    has_id = true;
                }
                buf.push(child as u8);
                append_text(&mut buf, &name, false)?;
                encode_payload(tag, &mut buf, 0, false)?;
            }
            if !has_id {
                append_be_str(&mut buf, b"id", slice_of(entity.identifier))?;
            }
            append_be_pos(&mut buf, b"pos", entity.position)?;
            buf.push(TAG_END);
        }
        if buf.len() > MAX_BYTES {
            return Err(nbt_err("NBT 超过 64 MiB 限制"));
        }
        Ok(buf)
    })();
    finish(res, out, err)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn bedrock_le_compound_and_long_array() {
        let json = br#"{"rawNbt":{"type":10,"value":[{"name":"bGE=","tag":{"type":12,"value":["1","-2"]}}]}}"#;
        let mut out = IrBytes::empty();
        let mut err = IrError { code: [0; 64], message: [0; 256] };
        assert!(unsafe { ir_raw_nbt_encode_bedrock(json.as_ptr(), json.len(), &mut out, &mut err) });
        let bytes = unsafe { std::slice::from_raw_parts(out.ptr, out.len) };
        assert_eq!(bytes[0], TAG_COMPOUND);
        assert_eq!(bytes[3], TAG_LONG_ARRAY);
        assert_eq!(&bytes[4..8], &[2, 0, b'l', b'a']);
        assert_eq!(&bytes[8..12], &2u32.to_le_bytes());
        assert_eq!(&bytes[12..20], &1i64.to_le_bytes());
        assert_eq!(&bytes[20..28], &(-2i64).to_le_bytes());
        assert_eq!(bytes[28], TAG_END);
        unsafe { crate::ir_bytes_free(out) };
    }
}
