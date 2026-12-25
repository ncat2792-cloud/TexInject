use crate::ParseError;
use std::collections::HashMap;

pub(crate) const MAX_DEPTH: usize = 64;
pub(crate) const ERR_NBT: &str = "world_export_nbt";

pub(crate) fn nbt_err(msg: &str) -> ParseError {
    ParseError::new(ERR_NBT, msg)
}

#[derive(Debug)]
pub(crate) enum JsonVal {
    Null,
    Bool(bool),
    Num(f64),
    Str(String),
    Arr(Vec<JsonVal>),
    Obj(HashMap<String, JsonVal>),
}

struct JsonParser<'a> {
    src: &'a [u8],
    pos: usize,
}

impl<'a> JsonParser<'a> {
    fn skip_ws(&mut self) {
        while self.pos < self.src.len()
            && matches!(self.src[self.pos], b' ' | b'\t' | b'\r' | b'\n')
        {
            self.pos += 1;
        }
    }

    fn peek(&mut self) -> Option<u8> {
        self.skip_ws();
        self.src.get(self.pos).copied()
    }

    fn parse_val(&mut self, depth: usize) -> Result<JsonVal, ParseError> {
        if depth > MAX_DEPTH * 3 {
            return Err(nbt_err("NBT JSON 嵌套超限"));
        }
        match self.peek().ok_or_else(|| nbt_err("NBT JSON 意外结束"))? {
            b'{' => self.parse_obj(depth + 1),
            b'[' => self.parse_arr(depth + 1),
            b'"' => Ok(JsonVal::Str(self.parse_str()?)),
            b't' => self.expect_lit(b"true", JsonVal::Bool(true)),
            b'f' => self.expect_lit(b"false", JsonVal::Bool(false)),
            b'n' => self.expect_lit(b"null", JsonVal::Null),
            b'-' | b'0'..=b'9' => self.parse_num(),
            _ => Err(nbt_err("NBT JSON 语法无效")),
        }
    }

    fn expect_lit(&mut self, lit: &[u8], val: JsonVal) -> Result<JsonVal, ParseError> {
        if self.src.get(self.pos..self.pos + lit.len()) == Some(lit) {
            self.pos += lit.len();
            Ok(val)
        } else {
            Err(nbt_err("NBT JSON 字面量无效"))
        }
    }

    fn parse_obj(&mut self, depth: usize) -> Result<JsonVal, ParseError> {
        self.pos += 1;
        let mut map = HashMap::new();
        if self.peek() == Some(b'}') {
            self.pos += 1;
            return Ok(JsonVal::Obj(map));
        }
        loop {
            if self.peek() != Some(b'"') {
                return Err(nbt_err("NBT JSON 对象键无效"));
            }
            let key = self.parse_str()?;
            if self.peek() != Some(b':') {
                return Err(nbt_err("NBT JSON 缺少冒号"));
            }
            self.pos += 1;
            let val = self.parse_val(depth)?;
            map.insert(key, val);
            match self.peek() {
                Some(b',') => self.pos += 1,
                Some(b'}') => {
                    self.pos += 1;
                    return Ok(JsonVal::Obj(map));
                }
                _ => return Err(nbt_err("NBT JSON 对象未闭合")),
            }
        }
    }

    fn parse_arr(&mut self, depth: usize) -> Result<JsonVal, ParseError> {
        self.pos += 1;
        let mut out = Vec::new();
        if self.peek() == Some(b']') {
            self.pos += 1;
            return Ok(JsonVal::Arr(out));
        }
        loop {
            out.push(self.parse_val(depth)?);
            match self.peek() {
                Some(b',') => self.pos += 1,
                Some(b']') => {
                    self.pos += 1;
                    return Ok(JsonVal::Arr(out));
                }
                _ => return Err(nbt_err("NBT JSON 数组未闭合")),
            }
        }
    }

    fn parse_hex4(&mut self) -> Result<u16, ParseError> {
        if self.pos + 4 > self.src.len() {
            return Err(nbt_err("NBT JSON Unicode 转义截断"));
        }
        let s = std::str::from_utf8(&self.src[self.pos..self.pos + 4])
            .map_err(|_| nbt_err("NBT JSON Unicode 转义无效"))?;
        self.pos += 4;
        u16::from_str_radix(s, 16).map_err(|_| nbt_err("NBT JSON Unicode 转义无效"))
    }

    fn parse_str(&mut self) -> Result<String, ParseError> {
        self.pos += 1;
        let mut out = String::new();
        while self.pos < self.src.len() {
            let b = self.src[self.pos];
            if b == b'"' {
                self.pos += 1;
                return Ok(out);
            }
            if b == b'\\' {
                self.pos += 1;
                let esc = *self.src.get(self.pos).ok_or_else(|| nbt_err("NBT JSON 转义截断"))?;
                self.pos += 1;
                match esc {
                    b'"' => out.push('"'),
                    b'\\' => out.push('\\'),
                    b'/' => out.push('/'),
                    b'b' => out.push('\u{0008}'),
                    b'f' => out.push('\u{000C}'),
                    b'n' => out.push('\n'),
                    b'r' => out.push('\r'),
                    b't' => out.push('\t'),
                    b'u' => {
                        let hi = self.parse_hex4()?;
                        if (0xD800..=0xDBFF).contains(&hi) {
                            if self.src.get(self.pos..self.pos + 2) != Some(b"\\u") {
                                return Err(nbt_err("NBT JSON 代理对无效"));
                            }
                            self.pos += 2;
                            let lo = self.parse_hex4()?;
                            if !(0xDC00..=0xDFFF).contains(&lo) {
                                return Err(nbt_err("NBT JSON 代理对无效"));
                            }
                            let cp = 0x10000 + (((hi as u32 - 0xD800) << 10) | (lo as u32 - 0xDC00));
                            out.push(char::from_u32(cp).ok_or_else(|| nbt_err("NBT JSON 字符无效"))?);
                        } else {
                            out.push(char::from_u32(hi as u32).ok_or_else(|| nbt_err("NBT JSON 字符无效"))?);
                        }
                    }
                    _ => return Err(nbt_err("NBT JSON 未知转义字符")),
                }
                continue;
            }
            let start = self.pos;
            while self.pos < self.src.len() && self.src[self.pos] != b'"' && self.src[self.pos] != b'\\' {
                self.pos += 1;
            }
            let chunk = std::str::from_utf8(&self.src[start..self.pos])
                .map_err(|_| nbt_err("NBT JSON UTF-8 无效"))?;
            out.push_str(chunk);
        }
        Err(nbt_err("NBT JSON 字符串未闭合"))
    }

    fn parse_num(&mut self) -> Result<JsonVal, ParseError> {
        let start = self.pos;
        if self.src.get(self.pos) == Some(&b'-') {
            self.pos += 1;
        }
        while self.pos < self.src.len()
            && matches!(self.src[self.pos], b'0'..=b'9' | b'.' | b'e' | b'E' | b'+' | b'-')
        {
            self.pos += 1;
        }
        let s = std::str::from_utf8(&self.src[start..self.pos])
            .map_err(|_| nbt_err("NBT JSON 数字无效"))?;
        let n: f64 = s.parse().map_err(|_| nbt_err("NBT JSON 数字无效"))?;
        if !n.is_finite() {
            return Err(nbt_err("NBT JSON 数字溢出"));
        }
        Ok(JsonVal::Num(n))
    }
}

pub(crate) fn parse_json_root(src: &[u8]) -> Result<JsonVal, ParseError> {
    let mut p = JsonParser { src, pos: 0 };
    let val = p.parse_val(0)?;
    p.skip_ws();
    if p.pos != p.src.len() {
        return Err(nbt_err("NBT JSON 尾部包含多余字符"));
    }
    Ok(val)
}

pub(crate) fn decode_base64(input: &str) -> Result<Vec<u8>, ParseError> {
    let bytes = input.as_bytes();
    if bytes.is_empty() {
        return Ok(Vec::new());
    }
    if bytes.len() % 4 != 0 {
        return Err(nbt_err("NBT Base64 长度无效"));
    }
    let val = |c: u8| -> Option<u8> {
        match c {
            b'A'..=b'Z' => Some(c - b'A'),
            b'a'..=b'z' => Some(c - b'a' + 26),
            b'0'..=b'9' => Some(c - b'0' + 52),
            b'+' => Some(62),
            b'/' => Some(63),
            _ => None,
        }
    };
    let mut out = Vec::with_capacity((bytes.len() / 4) * 3);
    for chunk in bytes.chunks_exact(4) {
        let a = val(chunk[0]).ok_or_else(|| nbt_err("NBT Base64 字符无效"))?;
        let b = val(chunk[1]).ok_or_else(|| nbt_err("NBT Base64 字符无效"))?;
        out.push((a << 2) | (b >> 4));
        if chunk[2] == b'=' {
            if chunk[3] != b'=' {
                return Err(nbt_err("NBT Base64 填充无效"));
            }
            break;
        }
        let c = val(chunk[2]).ok_or_else(|| nbt_err("NBT Base64 字符无效"))?;
        out.push((b << 4) | (c >> 2));
        if chunk[3] == b'=' {
            break;
        }
        let d = val(chunk[3]).ok_or_else(|| nbt_err("NBT Base64 字符无效"))?;
        out.push((c << 6) | d);
    }
    Ok(out)
}
