use crate::{slice_from_raw, vec_into_raw_parts, write_error, IrBytes, IrError, ParseError};

const MAX_PACKET_BYTES: usize = 10 * 1024 * 1024;
const MAX_RESPONSES: u32 = 64;
const MAX_CONTAINERS: u32 = 64;
const MAX_SLOTS: u32 = 256;
const MAX_NAME_BYTES: u32 = 256;
const MAX_RESTRICTIONS: u32 = 256;
const MAX_RESTRICTION_BYTES: usize = 4096;
const MAX_NBT_DEPTH: u32 = 32;

#[repr(C)]
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub struct IrStackAddress {
    pub container: u8,
    pub slot: u8,
}

#[repr(C)]
#[derive(Clone, Copy, PartialEq, Eq, Debug, Default)]
pub struct IrStackValue {
    pub id: i32,
    pub count: u8,
}

#[repr(C)]
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum IrItemStackStatus {
    None = 0,
    Accepted = 1,
    Rejected = 2,
    Uncertain = 3,
}

#[repr(C)]
pub struct IrItemStackResponse {
    pub status: IrItemStackStatus,
    pub stacks: [IrStackValue; 2],
}

#[repr(C)]
pub struct IrRestrictionList {
    pub items_ptr: *mut IrBytes,
    pub items_len: usize,
    pub items_cap: usize,
}

#[repr(C)]
pub struct IrItemRestrictions {
    pub can_place_on: IrRestrictionList,
    pub can_destroy: IrRestrictionList,
}

pub(crate) fn wire_err() -> ParseError {
    ParseError::new("inventory_wire", "原生物品序列化格式已变化")
}

pub(crate) struct Wire<'a> {
    bytes: &'a [u8],
}

impl<'a> Wire<'a> {
    pub(crate) fn new(bytes: &'a [u8]) -> Self {
        Self { bytes }
    }

    pub(crate) fn is_empty(&self) -> bool {
        self.bytes.is_empty()
    }

    pub(crate) fn remaining_len(&self) -> usize {
        self.bytes.len()
    }

    pub(crate) fn remaining(&self) -> &'a [u8] {
        self.bytes
    }

    pub(crate) fn take(&mut self, len: usize) -> Result<&'a [u8], ParseError> {
        let Some((head, tail)) = self.bytes.split_at_checked(len) else {
            return Err(wire_err());
        };
        self.bytes = tail;
        Ok(head)
    }

    pub(crate) fn byte(&mut self) -> Result<u8, ParseError> {
        Ok(self.take(1)?[0])
    }

    pub(crate) fn little(&mut self, width: usize) -> Result<u32, ParseError> {
        let part = self.take(width)?;
        let mut out = 0u32;
        for (i, &b) in part.iter().enumerate() {
            out |= (b as u32) << (i * 8);
        }
        Ok(out)
    }

    pub(crate) fn varint(&mut self, width: u32) -> Result<u64, ParseError> {
        let mut result = 0u64;
        let mut shift = 0u32;
        while shift < width {
            let group = self.byte()?;
            let part = (group & 0x7f) as u64;
            if width - shift < 7 && part >= (1u64 << (width - shift)) {
                return Err(wire_err());
            }
            result |= part << shift;
            if (group & 0x80) == 0 {
                return Ok(result);
            }
            shift += 7;
        }
        Err(wire_err())
    }

    pub(crate) fn varint32(&mut self) -> Result<u32, ParseError> {
        Ok(self.varint(32)? as u32)
    }

    pub(crate) fn zigzag32(&mut self) -> Result<i32, ParseError> {
        let value = self.varint32()?;
        let magnitude = (value >> 1) as i32;
        if (value & 1) != 0 {
            Ok(-1 - magnitude)
        } else {
            Ok(magnitude)
        }
    }

    pub(crate) fn container_name(&mut self) -> Result<(u8, bool), ParseError> {
        let name = self.byte()?;
        let dynamic = self.byte()?;
        if dynamic > 1 {
            return Err(wire_err());
        }
        if dynamic == 1 {
            self.take(4)?;
        }
        Ok((name, dynamic == 1))
    }

    fn skip_name(&mut self) -> Result<(), ParseError> {
        let len = self.varint32()?;
        if len > MAX_NAME_BYTES {
            return Err(wire_err());
        }
        self.take(len as usize)?;
        Ok(())
    }

    fn text16(&mut self) -> Result<&'a [u8], ParseError> {
        let len = self.little(2)? as usize;
        self.take(len)
    }

    fn skip_nbt_tag(&mut self, tag_type: u8, depth: u32) -> Result<(), ParseError> {
        if depth > MAX_NBT_DEPTH {
            return Err(wire_err());
        }
        match tag_type {
            1..=4 => {
                self.take(1usize << (tag_type - 1))?;
                Ok(())
            }
            5 => {
                self.take(4)?;
                Ok(())
            }
            6 => {
                self.take(8)?;
                Ok(())
            }
            7 | 11 | 12 => {
                let count = self.little(4)? as usize;
                let width = match tag_type {
                    11 => 4usize,
                    12 => 8usize,
                    _ => 1usize,
                };
                let total = count.checked_mul(width).ok_or_else(wire_err)?;
                self.take(total)?;
                Ok(())
            }
            8 => {
                self.text16()?;
                Ok(())
            }
            9 => {
                let elem = self.byte()?;
                let count = self.little(4)? as usize;
                if count > self.bytes.len() || (count > 0 && (elem == 0 || elem > 12)) {
                    return Err(wire_err());
                }
                for _ in 0..count {
                    self.skip_nbt_tag(elem, depth + 1)?;
                }
                Ok(())
            }
            10 => {
                loop {
                    let child = self.byte()?;
                    if child == 0 {
                        return Ok(());
                    }
                    self.text16()?;
                    self.skip_nbt_tag(child, depth + 1)?;
                }
            }
            _ => Err(wire_err()),
        }
    }
}

fn valid_item_text(text: &[u8]) -> bool {
    if text.iter().any(|&b| b < b' ' || b == 0x7f) {
        return false;
    }
    std::str::from_utf8(text).is_ok()
}

struct ResponseSlots {
    found: [Option<IrStackValue>; 2],
    conflict: bool,
}

impl ResponseSlots {
    fn new() -> Self {
        Self {
            found: [None, None],
            conflict: false,
        }
    }

    fn add(&mut self, container: u8, dynamic: bool, slot: u8, value: IrStackValue, addrs: [IrStackAddress; 2]) {
        for (i, addr) in addrs.iter().enumerate() {
            if addr.container != container || addr.slot != slot {
                continue;
            }
            if dynamic
                || self.found[i].is_some()
                || (value.count == 0 && value.id != 0)
                || (value.count != 0 && value.id <= 0)
            {
                self.conflict = true;
                return;
            }
            self.found[i] = Some(value);
            return;
        }
    }

    fn into_response(self) -> IrItemStackResponse {
        if self.conflict || self.found[0].is_none() || self.found[1].is_none() {
            return IrItemStackResponse {
                status: IrItemStackStatus::Uncertain,
                stacks: [IrStackValue::default(); 2],
            };
        }
        IrItemStackResponse {
            status: IrItemStackStatus::Accepted,
            stacks: [self.found[0].unwrap(), self.found[1].unwrap()],
        }
    }
}

fn read_containers(wire: &mut Wire<'_>, addrs: [IrStackAddress; 2]) -> Result<IrItemStackResponse, ParseError> {
    let mut slots_acc = ResponseSlots::new();
    let containers = wire.varint32()?;
    if containers > MAX_CONTAINERS {
        return Err(wire_err());
    }
    for _ in 0..containers {
        let (container, dynamic) = wire.container_name()?;
        let slots = wire.varint32()?;
        if slots > MAX_SLOTS {
            return Err(wire_err());
        }
        for _ in 0..slots {
            let slot = wire.byte()?;
            let _hotbar = wire.byte()?;
            let count = wire.byte()?;
            let id = wire.zigzag32()?;
            wire.skip_name()?;
            wire.skip_name()?;
            let _durability = wire.zigzag32()?;
            slots_acc.add(container, dynamic, slot, IrStackValue { id, count }, addrs);
        }
    }
    Ok(slots_acc.into_response())
}

pub(crate) fn parse_item_stack_response(
    body: &[u8],
    request_id: i32,
    addrs: [IrStackAddress; 2],
) -> Result<IrItemStackResponse, ParseError> {
    if body.len() > MAX_PACKET_BYTES {
        return Err(wire_err());
    }
    let mut wire = Wire::new(body);
    let responses = wire.varint32()?;
    if responses > MAX_RESPONSES {
        return Err(wire_err());
    }
    let mut matched: Option<IrItemStackResponse> = None;
    for _ in 0..responses {
        let status = wire.byte()?;
        let id = wire.zigzag32()?;
        let response = if status == 0 {
            read_containers(&mut wire, addrs)?
        } else {
            IrItemStackResponse {
                status: IrItemStackStatus::Rejected,
                stacks: [IrStackValue::default(); 2],
            }
        };
        if id != request_id {
            continue;
        }
        if matched.is_some() {
            matched = Some(IrItemStackResponse {
                status: IrItemStackStatus::Uncertain,
                stacks: [IrStackValue::default(); 2],
            });
        } else {
            matched = Some(response);
        }
    }
    if !wire.is_empty() {
        return Err(wire_err());
    }
    Ok(matched.unwrap_or(IrItemStackResponse {
        status: IrItemStackStatus::None,
        stacks: [IrStackValue::default(); 2],
    }))
}

pub(crate) fn parse_item_restrictions(extra: &[u8]) -> Result<(Vec<Vec<u8>>, Vec<Vec<u8>>), ParseError> {
    let mut wire = Wire::new(extra);
    let marker = wire.little(2)?;
    if marker == 65_535 {
        if wire.byte()? != 1 || wire.byte()? != 10 {
            return Err(wire_err());
        }
        wire.text16()?;
        wire.skip_nbt_tag(10, 0)?;
    } else if marker != 0 {
        return Err(wire_err());
    }
    let mut lists = [Vec::new(), Vec::new()];
    for slot in &mut lists {
        let count = wire.little(4)?;
        if count > MAX_RESTRICTIONS {
            return Err(wire_err());
        }
        slot.reserve(count as usize);
        for _ in 0..count {
            let value = wire.text16()?;
            if value.len() > MAX_RESTRICTION_BYTES || !valid_item_text(value) {
                return Err(wire_err());
            }
            slot.push(value.to_vec());
        }
    }
    if !wire.is_empty() {
        return Err(wire_err());
    }
    let [place, destroy] = lists;
    Ok((place, destroy))
}

fn pack_list(items: Vec<Vec<u8>>) -> IrRestrictionList {
    let raw: Vec<IrBytes> = items.into_iter().map(IrBytes::from_vec).collect();
    let (items_ptr, items_len, items_cap) = vec_into_raw_parts(raw);
    IrRestrictionList {
        items_ptr,
        items_len,
        items_cap,
    }
}

unsafe fn free_list(list: &mut IrRestrictionList) {
    if !list.items_ptr.is_null() && list.items_cap > 0 {
        let items = Vec::from_raw_parts(list.items_ptr, list.items_len, list.items_cap);
        for item in items {
            crate::ir_bytes_free(item);
        }
        list.items_ptr = std::ptr::null_mut();
        list.items_len = 0;
        list.items_cap = 0;
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_item_stack_response_parse(
    body: *const u8,
    body_len: usize,
    request_id: i32,
    addr0: IrStackAddress,
    addr1: IrStackAddress,
    out: *mut IrItemStackResponse,
    err: *mut IrError,
) -> bool {
    let slice = slice_from_raw(body, body_len);
    match parse_item_stack_response(slice, request_id, [addr0, addr1]) {
        Ok(res) => {
            *out = res;
            true
        }
        Err(failure) => {
            write_error(err, &failure);
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn ir_item_restrictions_parse(
    extra: *const u8,
    extra_len: usize,
    out: *mut IrItemRestrictions,
    err: *mut IrError,
) -> bool {
    let slice = slice_from_raw(extra, extra_len);
    match parse_item_restrictions(slice) {
        Ok((place, destroy)) => {
            *out = IrItemRestrictions {
                can_place_on: pack_list(place),
                can_destroy: pack_list(destroy),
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
pub unsafe extern "C" fn ir_item_restrictions_free(value: *mut IrItemRestrictions) {
    if value.is_null() {
        return;
    }
    let v = &mut *value;
    free_list(&mut v.can_place_on);
    free_list(&mut v.can_destroy);
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn rejects_nbt_array_mul_overflow_and_deep_nesting() {
        // marker=65535, ver=1, root=10, name="", child=12 (LongArray), name="a", count=0x4000_0000
        let mut data = vec![0xff, 0xff, 1, 10, 0, 0, 12, 1, 0, b'a'];
        data.extend_from_slice(&0x4000_0000u32.to_le_bytes());
        assert!(parse_item_restrictions(&data).is_err());

        // Deep nesting > 32
        let mut deep = vec![0xff, 0xff, 1, 10, 0, 0];
        for _ in 0..40 {
            deep.extend_from_slice(&[10, 0, 0]);
        }
        assert!(parse_item_restrictions(&deep).is_err());
    }

    #[test]
    fn parses_clean_restrictions() {
        let mut data = vec![0, 0];
        data.extend_from_slice(&1u32.to_le_bytes());
        data.extend_from_slice(&5u16.to_le_bytes());
        data.extend_from_slice(b"stone");
        data.extend_from_slice(&0u32.to_le_bytes());
        let (place, destroy) = parse_item_restrictions(&data).unwrap();
        assert_eq!(place, vec![b"stone".to_vec()]);
        assert!(destroy.is_empty());
    }
}
