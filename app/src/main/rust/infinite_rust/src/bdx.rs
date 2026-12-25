use std::collections::BTreeMap;
use std::ffi::c_void;

use crate::bdx_write::normalize_identifier;
use crate::{slice_from_raw, vec_into_raw_parts, write_error, IrBytes, IrError, ParseError};

pub(crate) const MAX_BYTES: usize = 1024 * 1024 * 1024;
pub(crate) const MAX_BLOCKS: usize = 16 * 1024 * 1024;
pub(crate) const MAX_STRINGS: usize = 65_536;
pub(crate) const MAX_PALETTE_TEXT: usize = 16 * 1024;
pub(crate) const MAX_TEXT: usize = 1024 * 1024;
const MAX_NBT: usize = 64 * 1024 * 1024;
pub(crate) const END_OPCODE: u8 = 88;

pub type IrBdxRuntimeCallback = unsafe extern "C" fn(
    *mut c_void,
    u8,
    u32,
    *mut u8,
    usize,
    *mut usize,
    *mut u16,
) -> bool;

#[repr(C)]
pub struct IrBdxCommand {
    pub mode: u16,
    pub tick_delay: i32,
    pub text: IrBytes,
    pub name: IrBytes,
    pub last_output: IrBytes,
    pub execute_first: bool,
    pub track_output: bool,
    pub conditional: bool,
    pub need_redstone: bool,
}

#[repr(C)]
pub struct IrBdxItem {
    pub identifier: IrBytes,
    pub count: u8,
    pub slot: u8,
    pub aux: u16,
}

#[repr(C)]
pub struct IrBdxBlock {
    pub position: [i32; 3],
    pub identifier: IrBytes,
    pub states: IrBytes,
    pub aux: u16,
    pub has_command: bool,
    pub command: IrBdxCommand,
    pub items_ptr: *mut IrBdxItem,
    pub items_len: usize,
    pub items_cap: usize,
    pub entity_nbt: IrBytes,
}

#[repr(C)]
pub struct IrBdxDoc {
    pub author: IrBytes,
    pub blocks_ptr: *mut IrBdxBlock,
    pub blocks_len: usize,
    pub blocks_cap: usize,
}

pub(crate) fn err(msg: &'static str) -> ParseError {
    ParseError::new("bdx_file", msg)
}

struct Input<'a> {
    bytes: &'a [u8],
}

impl<'a> Input<'a> {
    fn new(bytes: &'a [u8]) -> Self {
        Self { bytes }
    }

    fn take(&mut self, count: usize) -> Result<&'a [u8], ParseError> {
        let Some((head, tail)) = self.bytes.split_at_checked(count) else {
            return Err(err("BDX field is truncated"));
        };
        self.bytes = tail;
        Ok(head)
    }

    fn byte(&mut self) -> Result<u8, ParseError> {
        Ok(self.take(1)?[0])
    }

    fn peek(&self, offset: usize) -> Result<u8, ParseError> {
        self.bytes.get(offset).copied().ok_or_else(|| err("BDX field is truncated"))
    }

    fn uint(&mut self, width: usize, little: bool) -> Result<u32, ParseError> {
        let raw = self.take(width)?;
        let mut out = 0u32;
        for (i, &b) in raw.iter().enumerate() {
            let shift = if little { i * 8 } else { (width - 1 - i) * 8 };
            out |= (b as u32) << shift;
        }
        Ok(out)
    }

    fn word(&mut self) -> Result<u16, ParseError> {
        Ok(self.uint(2, false)? as u16)
    }

    fn signed(&mut self, width: usize) -> Result<i32, ParseError> {
        let raw = self.uint(width, false)?;
        Ok(match width {
            1 => (raw as u8) as i8 as i32,
            2 => (raw as u16) as i16 as i32,
            _ => raw as i32,
        })
    }

    fn text(&mut self, limit: usize) -> Result<Vec<u8>, ParseError> {
        let Some(end) = self.bytes.iter().position(|&b| b == 0) else {
            return Err(err("BDX string is invalid"));
        };
        if end > limit {
            return Err(err("BDX string is invalid"));
        }
        let raw = self.take(end + 1)?;
        Ok(raw[..end].to_vec())
    }

    fn skip_le_nbt(&mut self, tag_type: u8, depth: u32) -> Result<(), ParseError> {
        if depth > 64 {
            return Err(err("BDX NBT nesting exceeds its limit"));
        }
        match tag_type {
            1..=6 => {
                const WIDTHS: [usize; 6] = [1, 2, 4, 8, 4, 8];
                self.take(WIDTHS[(tag_type - 1) as usize])?;
                Ok(())
            }
            8 => {
                let len = self.uint(2, true)? as usize;
                self.take(len)?;
                Ok(())
            }
            7 | 11 | 12 => {
                let width = match tag_type {
                    11 => 4usize,
                    12 => 8usize,
                    _ => 1usize,
                };
                let count = self.uint(4, true)? as usize;
                let total = count.checked_mul(width).ok_or_else(|| err("BDX NBT array is truncated"))?;
                self.take(total)?;
                Ok(())
            }
            9 => {
                let child = self.byte()?;
                let count = self.uint(4, true)? as usize;
                if count > self.bytes.len() || (count > 0 && (child == 0 || child > 12)) {
                    return Err(err("BDX NBT list is invalid"));
                }
                for _ in 0..count {
                    self.skip_le_nbt(child, depth + 1)?;
                }
                Ok(())
            }
            10 => {
                loop {
                    let child = self.byte()?;
                    if child == 0 {
                        return Ok(());
                    }
                    let name_len = self.uint(2, true)? as usize;
                    self.take(name_len)?;
                    self.skip_le_nbt(child, depth + 1)?;
                }
            }
            _ => Err(err("BDX NBT type is invalid")),
        }
    }

    fn entity(&mut self) -> Result<Vec<u8>, ParseError> {
        let start = self.bytes;
        if self.byte()? != 10 {
            return Err(err("BDX block entity requires a compound NBT root"));
        }
        let root_name = self.uint(2, true)? as usize;
        self.take(root_name)?;
        self.skip_le_nbt(10, 0)?;
        let len = start.len() - self.bytes.len();
        if len > MAX_NBT {
            return Err(err("BDX block entity exceeds its size limit"));
        }
        Ok(start[..len].to_vec())
    }
}

pub(crate) fn validate_entity_nbt(entity: &[u8]) -> Result<(), ParseError> {
    let mut probe = Input::new(entity);
    if probe.entity()?.len() != entity.len() {
        return Err(err("BDX block entity has trailing bytes"));
    }
    Ok(())
}

#[derive(Clone, Copy, PartialEq, Eq)]
enum FlagLayout {
    Unknown,
    Standard,
    Omitted,
    Placeholder,
}

fn is_opcode(v: u8) -> bool {
    (1..=9).contains(&v) || (12..=41).contains(&v) || v == END_OPCODE
}

fn is_step(v: u8) -> bool {
    (14..=19).contains(&v)
}

struct Cmd {
    mode: u16,
    tick_delay: i32,
    text: Vec<u8>,
    name: Vec<u8>,
    last_output: Vec<u8>,
    execute_first: bool,
    track_output: bool,
    conditional: bool,
    need_redstone: bool,
}

struct Item {
    identifier: Vec<u8>,
    count: u8,
    slot: u8,
    aux: u16,
}

struct Block {
    position: [i32; 3],
    identifier: Vec<u8>,
    states: Vec<u8>,
    aux: u16,
    command: Option<Cmd>,
    items: Vec<Item>,
    entity_nbt: Vec<u8>,
}

fn read_command(input: &mut Input<'_>, layout: &mut FlagLayout) -> Result<Cmd, ParseError> {
    let mode = input.uint(4, false)?;
    if mode > 2 {
        return Err(err("BDX command mode is invalid"));
    }
    let text = input.text(MAX_TEXT)?;
    let name = input.text(MAX_TEXT)?;
    let last_output = input.text(MAX_TEXT)?;
    let tick_delay = input.signed(4)?;
    let execute_first = input.byte()? != 0;
    let track_output = input.byte()? != 0;
    let conditional = input.byte()? != 0;
    if *layout == FlagLayout::Unknown {
        let next = input.peek(0)?;
        if next == 0 || (next == 1 && input.peek(1)? != 0 && is_opcode(input.peek(1)?)) {
            *layout = FlagLayout::Standard;
        } else if is_step(next) && input.peek(1)? == next {
            *layout = FlagLayout::Placeholder;
        } else if is_opcode(next) {
            *layout = FlagLayout::Omitted;
        } else {
            *layout = FlagLayout::Placeholder;
        }
    }
    let mut need_redstone = mode == 0;
    if *layout == FlagLayout::Standard {
        let flag = input.byte()?;
        if flag > 1 {
            return Err(err("BDX needRedstone flag is invalid"));
        }
        need_redstone = flag != 0;
    }
    if *layout == FlagLayout::Placeholder {
        let p0 = input.peek(0)?;
        if !is_opcode(p0) || (is_step(p0) && input.peek(1)? == p0) {
            input.byte()?;
        }
    }
    Ok(Cmd {
        mode: mode as u16,
        tick_delay,
        text,
        name,
        last_output,
        execute_first,
        track_output,
        conditional,
        need_redstone,
    })
}

fn read_items(input: &mut Input<'_>) -> Result<Vec<Item>, ParseError> {
    let count = input.byte()? as usize;
    let mut out = Vec::with_capacity(count);
    for _ in 0..count {
        let identifier = input.text(MAX_PALETTE_TEXT)?;
        let item_count = input.byte()?;
        let aux = input.word()?;
        let slot = input.byte()?;
        out.push(Item { identifier, count: item_count, slot, aux });
    }
    Ok(out)
}

struct Parser<'a> {
    input: Input<'a>,
    runtime_cb: Option<IrBdxRuntimeCallback>,
    runtime_ctx: *mut c_void,
    position: [i32; 3],
    strings: Vec<Vec<u8>>,
    blocks: BTreeMap<[i32; 3], Block>,
    layout: FlagLayout,
    pool: Option<u8>,
}

impl<'a> Parser<'a> {
    fn pool_text(&mut self) -> Result<Vec<u8>, ParseError> {
        let idx = self.input.word()? as usize;
        self.strings.get(idx).cloned().ok_or_else(|| err("BDX string pool index is invalid"))
    }

    fn move_pos(&mut self, axis: usize, amount: i64, reset: bool) -> Result<(), ParseError> {
        let next = (self.position[axis] as i64) + amount;
        if !(i32::MIN as i64..=i32::MAX as i64).contains(&next) {
            return Err(err("BDX coordinates overflow"));
        }
        if reset {
            self.position = [0; 3];
        }
        self.position[axis] = next as i32;
        Ok(())
    }

    fn place(&mut self, name: &[u8], states: Vec<u8>, aux: u16) -> Result<&mut Block, ParseError> {
        if self.blocks.len() == MAX_BLOCKS && !self.blocks.contains_key(&self.position) {
            return Err(err("BDX block count exceeds its limit"));
        }
        let block = Block {
            position: self.position,
            identifier: normalize_identifier(name)?,
            states,
            aux,
            command: None,
            items: Vec::new(),
            entity_nbt: Vec::new(),
        };
        self.blocks.insert(self.position, block);
        Ok(self.blocks.get_mut(&self.position).unwrap())
    }

    fn legacy(&mut self) -> Result<&mut Block, ParseError> {
        let name = self.pool_text()?;
        let aux = self.input.word()?;
        self.place(&name, Vec::new(), aux)
    }

    fn runtime_block(&mut self, width: usize) -> Result<&mut Block, ParseError> {
        let id = self.input.uint(width, false)?;
        let (Some(pool), Some(cb)) = (self.pool, self.runtime_cb) else {
            return Err(err("BDX runtime pool resolver is unavailable"));
        };
        let mut buf = [0u8; 256];
        let mut name_len = 0usize;
        let mut aux = 0u16;
        let ok = unsafe { cb(self.runtime_ctx, pool, id, buf.as_mut_ptr(), buf.len(), &mut name_len, &mut aux) };
        if !ok || name_len > buf.len() {
            return Err(err("BDX runtime pool resolver failed"));
        }
        self.place(&buf[..name_len], Vec::new(), aux)
    }

    fn step_op(&mut self, op: u8) -> Result<(), ParseError> {
        if (14..=19).contains(&op) {
            let axis = ((op - 14) / 2) as usize;
            let amount = if op % 2 != 0 { -1 } else { 1 };
            return self.move_pos(axis, amount, false);
        }
        if (20..=25).contains(&op) {
            let axis = ((op - 20) / 2) as usize;
            let width = if op % 2 != 0 { 4 } else { 2 };
            let delta = self.input.signed(width)? as i64;
            return self.move_pos(axis, delta, false);
        }
        if (28..=30).contains(&op) {
            let delta = self.input.signed(1)? as i64;
            return self.move_pos((op - 28) as usize, delta, false);
        }
        match op {
            1 => {
                if self.strings.len() == MAX_STRINGS {
                    return Err(err("BDX string pool exceeds its limit"));
                }
                let s = self.input.text(MAX_PALETTE_TEXT)?;
                self.strings.push(s);
            }
            2 => { let d = self.input.word()? as i64; self.move_pos(0, d, true)?; }
            3 => self.move_pos(0, 1, true)?,
            4 => { let d = self.input.word()? as i64; self.move_pos(1, d, true)?; }
            6 => { let d = self.input.word()? as i64; self.move_pos(2, d, true)?; }
            8 => self.move_pos(2, 1, true)?,
            12 => { let d = self.input.uint(4, false)? as i64; self.move_pos(2, d, true)?; }
            9 => {}
            5 | 13 | 41 => {
                let name = self.pool_text()?;
                let states = if op == 13 { self.input.text(MAX_PALETTE_TEXT)? } else { self.pool_text()? };
                let entity = if op == 41 {
                    let _ = self.input.word()?;
                    self.input.entity()?
                } else {
                    Vec::new()
                };
                let blk = self.place(&name, states, 0)?;
                blk.entity_nbt = entity;
            }
            7 => { self.legacy()?; }
            26 => {
                let cmd = read_command(&mut self.input, &mut self.layout)?;
                let Some(blk) = self.blocks.get_mut(&self.position) else {
                    return Err(err("BDX command payload lacks its block"));
                };
                blk.command = Some(cmd);
            }
            27 => {
                let name = self.pool_text()?;
                let aux = self.input.word()?;
                let cmd = read_command(&mut self.input, &mut self.layout)?;
                self.place(&name, Vec::new(), aux)?.command = Some(cmd);
            }
            31 => self.pool = Some(self.input.byte()?),
            32 => { self.runtime_block(2)?; }
            33 => { self.runtime_block(4)?; }
            34 | 35 => {
                let w = if op == 35 { 4 } else { 2 };
                self.runtime_block(w)?;
                let cmd = read_command(&mut self.input, &mut self.layout)?;
                self.blocks.get_mut(&self.position).unwrap().command = Some(cmd);
            }
            36 => {
                let aux = self.input.word()?;
                let cmd = read_command(&mut self.input, &mut self.layout)?;
                const NAMES: [&[u8]; 3] = [b"command_block", b"repeating_command_block", b"chain_command_block"];
                let mode = cmd.mode as usize;
                self.place(NAMES[mode], Vec::new(), aux)?.command = Some(cmd);
            }
            37 | 38 => {
                let w = if op == 38 { 4 } else { 2 };
                self.runtime_block(w)?;
                let it = read_items(&mut self.input)?;
                self.blocks.get_mut(&self.position).unwrap().items = it;
            }
            39 => {
                let skip = self.input.uint(4, false)? as usize;
                self.input.take(skip)?;
            }
            40 => {
                let name = self.pool_text()?;
                let aux = self.input.word()?;
                let it = read_items(&mut self.input)?;
                self.place(&name, Vec::new(), aux)?.items = it;
            }
            _ => return Err(err("BDX opcode is unsupported")),
        }
        Ok(())
    }
}

fn parse_bdx_stream(
    stream: &[u8],
    runtime_cb: Option<IrBdxRuntimeCallback>,
    runtime_ctx: *mut c_void,
) -> Result<IrBdxDoc, ParseError> {
    let mut parser = Parser {
        input: Input::new(stream),
        runtime_cb,
        runtime_ctx,
        position: [0; 3],
        strings: Vec::new(),
        blocks: BTreeMap::new(),
        layout: FlagLayout::Unknown,
        pool: None,
    };
    if parser.input.take(4)? != b"BDX\0" {
        return Err(err("BDX decoded header is invalid"));
    }
    let author = parser.input.text(MAX_TEXT)?;
    loop {
        let op = parser.input.byte()?;
        if op == END_OPCODE {
            break;
        }
        parser.step_op(op)?;
    }
    if parser.blocks.is_empty() {
        return Err(err("BDX contains no block placements"));
    }
    let blocks: Vec<IrBdxBlock> = parser
        .blocks
        .into_values()
        .map(|b| {
            let (has_command, command) = match b.command {
                Some(c) => (true, IrBdxCommand {
                    mode: c.mode,
                    tick_delay: c.tick_delay,
                    text: IrBytes::from_vec(c.text),
                    name: IrBytes::from_vec(c.name),
                    last_output: IrBytes::from_vec(c.last_output),
                    execute_first: c.execute_first,
                    track_output: c.track_output,
                    conditional: c.conditional,
                    need_redstone: c.need_redstone,
                }),
                None => (false, IrBdxCommand {
                    mode: 0, tick_delay: 0, text: IrBytes::empty(), name: IrBytes::empty(),
                    last_output: IrBytes::empty(), execute_first: false, track_output: true,
                    conditional: false, need_redstone: true,
                }),
            };
            let raw_items: Vec<IrBdxItem> = b.items.into_iter().map(|i| IrBdxItem {
                identifier: IrBytes::from_vec(i.identifier),
                count: i.count,
                slot: i.slot,
                aux: i.aux,
            }).collect();
            let (items_ptr, items_len, items_cap) = vec_into_raw_parts(raw_items);
            IrBdxBlock {
                position: b.position,
                identifier: IrBytes::from_vec(b.identifier),
                states: IrBytes::from_vec(b.states),
                aux: b.aux,
                has_command,
                command,
                items_ptr, items_len, items_cap,
                entity_nbt: IrBytes::from_vec(b.entity_nbt),
            }
        })
        .collect();
    let (blocks_ptr, blocks_len, blocks_cap) = vec_into_raw_parts(blocks);
    Ok(IrBdxDoc {
        author: IrBytes::from_vec(author),
        blocks_ptr, blocks_len, blocks_cap,
    })
}

#[no_mangle]
pub unsafe extern "C" fn ir_bdx_parse(
    stream: *const u8,
    len: usize,
    runtime_cb: Option<IrBdxRuntimeCallback>,
    runtime_ctx: *mut c_void,
    out: *mut IrBdxDoc,
    err_out: *mut IrError,
) -> bool {
    match parse_bdx_stream(slice_from_raw(stream, len), runtime_cb, runtime_ctx) {
        Ok(doc) => {
            *out = doc;
            true
        }
        Err(f) => {
            write_error(err_out, &f);
            false
        }
    }
}
