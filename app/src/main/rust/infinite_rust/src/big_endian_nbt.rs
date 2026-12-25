use std::collections::HashSet;

use crate::ParseError;

pub(crate) const MAX_NBT_DEPTH: u32 = 64;

#[repr(u8)]
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub(crate) enum Tag {
    End = 0,
    Byte = 1,
    Short = 2,
    Int = 3,
    Long = 4,
    Float = 5,
    Double = 6,
    ByteArray = 7,
    String = 8,
    List = 9,
    Compound = 10,
    IntArray = 11,
    LongArray = 12,
}

impl Tag {
    pub(crate) fn from_u8(v: u8, code: &'static str) -> Result<Self, ParseError> {
        match v {
            0 => Ok(Self::End),
            1 => Ok(Self::Byte),
            2 => Ok(Self::Short),
            3 => Ok(Self::Int),
            4 => Ok(Self::Long),
            5 => Ok(Self::Float),
            6 => Ok(Self::Double),
            7 => Ok(Self::ByteArray),
            8 => Ok(Self::String),
            9 => Ok(Self::List),
            10 => Ok(Self::Compound),
            11 => Ok(Self::IntArray),
            12 => Ok(Self::LongArray),
            _ => Err(ParseError::new(code, "Unknown NBT type")),
        }
    }
}

pub(crate) struct Field<'a> {
    pub tag: Tag,
    pub name: &'a [u8],
    pub payload: &'a [u8],
    pub encoded: &'a [u8],
}

pub(crate) struct NbtInput<'a> {
    source: &'a [u8],
    code: &'static str,
}

impl<'a> NbtInput<'a> {
    pub(crate) fn new(source: &'a [u8], code: &'static str) -> Self {
        Self { source, code }
    }

    pub(crate) fn remaining(&self) -> &'a [u8] {
        self.source
    }

    pub(crate) fn err(&self, msg: &'static str) -> ParseError {
        ParseError::new(self.code, msg)
    }

    pub(crate) fn take(&mut self, len: usize) -> Result<&'a [u8], ParseError> {
        let Some((head, tail)) = self.source.split_at_checked(len) else {
            return Err(self.err("Truncated NBT"));
        };
        self.source = tail;
        Ok(head)
    }

    pub(crate) fn octet(&mut self) -> Result<u8, ParseError> {
        Ok(self.take(1)?[0])
    }

    pub(crate) fn u16(&mut self) -> Result<u16, ParseError> {
        let b = self.take(2)?;
        Ok(u16::from_be_bytes([b[0], b[1]]))
    }

    pub(crate) fn u32(&mut self) -> Result<u32, ParseError> {
        let b = self.take(4)?;
        Ok(u32::from_be_bytes([b[0], b[1], b[2], b[3]]))
    }

    pub(crate) fn i32(&mut self) -> Result<i32, ParseError> {
        Ok(self.u32()? as i32)
    }

    pub(crate) fn u64(&mut self) -> Result<u64, ParseError> {
        let b = self.take(8)?;
        Ok(u64::from_be_bytes([b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7]]))
    }

    pub(crate) fn length(&mut self) -> Result<usize, ParseError> {
        let n = self.i32()?;
        if n < 0 {
            return Err(self.err("Negative NBT length"));
        }
        Ok(n as usize)
    }

    pub(crate) fn string_bytes(&mut self) -> Result<&'a [u8], ParseError> {
        let len = self.u16()? as usize;
        self.take(len)
    }

    pub(crate) fn number(&mut self, tag: Tag) -> Result<i32, ParseError> {
        match tag {
            Tag::Byte => Ok((self.octet()? as i8) as i32),
            Tag::Short => Ok((self.u16()? as i16) as i32),
            Tag::Int => self.i32(),
            _ => Err(self.err("Expected integer NBT tag")),
        }
    }

    pub(crate) fn string(&mut self, tag: Tag) -> Result<&'a [u8], ParseError> {
        if tag != Tag::String {
            return Err(self.err("Expected string NBT tag"));
        }
        self.string_bytes()
    }

    pub(crate) fn byte_array(&mut self, tag: Tag) -> Result<&'a [u8], ParseError> {
        if tag != Tag::ByteArray {
            return Err(self.err("Expected NBT byte array"));
        }
        let len = self.length()?;
        self.take(len)
    }

    pub(crate) fn fields(&mut self, depth: u32) -> Result<Vec<Field<'a>>, ParseError> {
        let mut out = Vec::new();
        let mut seen: HashSet<&'a [u8]> = HashSet::new();
        loop {
            let entry = self.source;
            let tag = Tag::from_u8(self.octet()?, self.code)?;
            if tag == Tag::End {
                return Ok(out);
            }
            let name = self.string_bytes()?;
            if !seen.insert(name) {
                return Err(self.err("Duplicate NBT compound tag"));
            }
            let payload_start = self.source;
            self.skip(tag, depth)?;
            let payload_len = payload_start.len() - self.source.len();
            let entry_len = entry.len() - self.source.len();
            out.push(Field {
                tag,
                name,
                payload: &payload_start[..payload_len],
                encoded: &entry[..entry_len],
            });
        }
    }

    pub(crate) fn skip(&mut self, tag: Tag, depth: u32) -> Result<(), ParseError> {
        if depth >= MAX_NBT_DEPTH {
            return Err(self.err("NBT exceeds the nesting limit"));
        }
        match tag {
            Tag::Byte => { self.take(1)?; Ok(()) }
            Tag::Short => { self.take(2)?; Ok(()) }
            Tag::Int | Tag::Float => { self.take(4)?; Ok(()) }
            Tag::Long | Tag::Double => { self.take(8)?; Ok(()) }
            Tag::ByteArray => { let n = self.length()?; self.take(n)?; Ok(()) }
            Tag::String => { self.string_bytes()?; Ok(()) }
            Tag::IntArray => self.skip_array(4),
            Tag::LongArray => self.skip_array(8),
            Tag::List => self.skip_list(depth + 1),
            Tag::Compound => self.skip_compound(depth + 1),
            Tag::End => Err(self.err("Unknown NBT type")),
        }
    }

    fn skip_array(&mut self, width: usize) -> Result<(), ParseError> {
        let count = self.length()?;
        let total = count.checked_mul(width).ok_or_else(|| self.err("Truncated NBT array"))?;
        self.take(total)?;
        Ok(())
    }

    fn skip_list(&mut self, depth: u32) -> Result<(), ParseError> {
        let raw = self.octet()?;
        let count = self.length()?;
        if raw > Tag::LongArray as u8 || (raw == 0 && count != 0) || count > self.source.len() {
            return Err(self.err("Invalid NBT list"));
        }
        if count == 0 {
            return Ok(());
        }
        let child = Tag::from_u8(raw, self.code)?;
        for _ in 0..count {
            self.skip(child, depth)?;
        }
        Ok(())
    }

    fn skip_compound(&mut self, depth: u32) -> Result<(), ParseError> {
        loop {
            let child = Tag::from_u8(self.octet()?, self.code)?;
            if child == Tag::End {
                return Ok(());
            }
            self.string_bytes()?;
            self.skip(child, depth)?;
        }
    }
}

pub(crate) struct NbtOutput {
    pub bytes: Vec<u8>,
    byte_limit: usize,
    code: &'static str,
}

impl NbtOutput {
    pub(crate) fn new(byte_limit: usize, code: &'static str) -> Self {
        Self { bytes: Vec::new(), byte_limit, code }
    }

    fn check(&self, add: usize) -> Result<(), ParseError> {
        if add > self.byte_limit.saturating_sub(self.bytes.len()) {
            return Err(ParseError::new(self.code, "NBT exceeds the byte limit"));
        }
        Ok(())
    }

    pub(crate) fn octet(&mut self, v: u8) -> Result<(), ParseError> {
        self.check(1)?;
        self.bytes.push(v);
        Ok(())
    }

    pub(crate) fn u16(&mut self, v: u16) -> Result<(), ParseError> {
        self.raw(&v.to_be_bytes())
    }

    pub(crate) fn i32(&mut self, v: i32) -> Result<(), ParseError> {
        self.raw(&v.to_be_bytes())
    }

    pub(crate) fn u64(&mut self, v: u64) -> Result<(), ParseError> {
        self.raw(&v.to_be_bytes())
    }

    pub(crate) fn raw(&mut self, data: &[u8]) -> Result<(), ParseError> {
        self.check(data.len())?;
        self.bytes.extend_from_slice(data);
        Ok(())
    }

    pub(crate) fn string(&mut self, value: &[u8]) -> Result<(), ParseError> {
        if value.len() > u16::MAX as usize {
            return Err(ParseError::new(self.code, "NBT string exceeds its byte limit"));
        }
        self.u16(value.len() as u16)?;
        self.raw(value)
    }

    pub(crate) fn named(&mut self, tag: Tag, name: &[u8]) -> Result<(), ParseError> {
        self.octet(tag as u8)?;
        self.string(name)
    }

    pub(crate) fn number(&mut self, name: &[u8], value: i32) -> Result<(), ParseError> {
        self.named(Tag::Int, name)?;
        self.i32(value)
    }

    pub(crate) fn byte_array_header(&mut self, name: &[u8], len: usize) -> Result<(), ParseError> {
        if len > i32::MAX as usize {
            return Err(ParseError::new(self.code, "NBT array exceeds its byte limit"));
        }
        self.named(Tag::ByteArray, name)?;
        self.i32(len as i32)?;
        self.check(len)
    }
}
