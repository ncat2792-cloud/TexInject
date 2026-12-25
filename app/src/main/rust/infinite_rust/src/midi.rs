use crate::midi_timeline::assemble_timeline;
use crate::{drop_raw_vec, slice_from_raw, vec_into_raw_parts, write_error, IrError, ParseError};

const SMPTE_DIVISION_MASK: u16 = 0x8000;
const MIDI_HEADER_MIN_LEN: usize = 6;
const MAX_VLQ_BYTES: usize = 4;

#[repr(C)]
#[derive(Clone, Copy)]
pub struct IrMidiLimits {
    pub bytes: usize,
    pub tracks: u32,
    pub events: u64,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct IrMidiTempo {
    pub tick: u64,
    pub microseconds_per_quarter: u32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct IrMidiProgramChange {
    pub tick: u64,
    pub channel: u8,
    pub program: u8,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct IrMidiControlChange {
    pub tick: u64,
    pub channel: u8,
    pub controller: u8,
    pub value: u8,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct IrMidiPitchBend {
    pub tick: u64,
    pub channel: u8,
    pub value: i16,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct IrMidiNote {
    pub start_tick: u64,
    pub key_release_tick: u64,
    pub end_tick: u64,
    pub start_microseconds: u64,
    pub end_microseconds: u64,
    pub channel: u8,
    pub note: u8,
    pub velocity: u8,
    pub release_velocity: u8,
    pub program: u8,
    pub pitch_bend: i16,
    pub pitch_bend_range_cents: u16,
    pub percussion: bool,
    pub has_key_release: bool,
    pub sustain_extended: bool,
    pub ended_by_sustain_release: bool,
    pub ended_by_end_of_file: bool,
}

#[repr(C)]
pub struct IrMidiResult {
    pub format: u16,
    pub track_count: u16,
    pub division: u16,
    pub uses_smpte: bool,
    pub ticks_per_quarter: u16,
    pub frames_per_second_code: i8,
    pub ticks_per_frame: u8,
    pub end_tick: u64,
    pub duration_microseconds: u64,
    pub tempos_ptr: *mut IrMidiTempo,
    pub tempos_len: usize,
    pub tempos_cap: usize,
    pub programs_ptr: *mut IrMidiProgramChange,
    pub programs_len: usize,
    pub programs_cap: usize,
    pub controls_ptr: *mut IrMidiControlChange,
    pub controls_len: usize,
    pub controls_cap: usize,
    pub pitch_bends_ptr: *mut IrMidiPitchBend,
    pub pitch_bends_len: usize,
    pub pitch_bends_cap: usize,
    pub notes_ptr: *mut IrMidiNote,
    pub notes_len: usize,
    pub notes_cap: usize,
}

pub(crate) fn midi_err(msg: &'static str) -> ParseError {
    ParseError::new("midi_file", msg)
}

struct Reader<'a> {
    input: &'a [u8],
}

impl<'a> Reader<'a> {
    fn new(input: &'a [u8]) -> Self {
        Self { input }
    }

    fn remaining(&self) -> usize {
        self.input.len()
    }

    fn take(&mut self, count: usize) -> Result<&'a [u8], ParseError> {
        let Some((head, tail)) = self.input.split_at_checked(count) else {
            return Err(midi_err("MIDI 分块长度超出文件边界"));
        };
        self.input = tail;
        Ok(head)
    }

    fn byte(&mut self) -> Result<u8, ParseError> {
        let Some((&first, tail)) = self.input.split_first() else {
            return Err(midi_err("MIDI 数据意外结束"));
        };
        self.input = tail;
        Ok(first)
    }

    fn be16(&mut self) -> Result<u16, ParseError> {
        let b0 = self.byte()?;
        let b1 = self.byte()?;
        Ok(u16::from_be_bytes([b0, b1]))
    }

    fn be32(&mut self) -> Result<u32, ParseError> {
        let b0 = self.byte()?;
        let b1 = self.byte()?;
        let b2 = self.byte()?;
        let b3 = self.byte()?;
        Ok(u32::from_be_bytes([b0, b1, b2, b3]))
    }

    fn vlq(&mut self) -> Result<u32, ParseError> {
        let mut value = 0u32;
        for _ in 0..MAX_VLQ_BYTES {
            let current = self.byte()?;
            value = (value << 7) | ((current & 0x7f) as u32);
            if (current & 0x80) == 0 {
                return Ok(value);
            }
        }
        Err(midi_err("MIDI 可变长度数值超过四字节"))
    }

    fn signature(&mut self, expected: &[u8; 4]) -> Result<(), ParseError> {
        if self.take(4)? != expected {
            return Err(midi_err("MIDI 分块签名无效"));
        }
        Ok(())
    }
}

#[derive(Clone, Copy, PartialEq, Eq, PartialOrd, Ord)]
pub(crate) enum EventKind {
    NoteOff = 0,
    Control = 1,
    Program = 2,
    PitchBend = 3,
    NoteOn = 4,
    Tempo = 5,
}

#[derive(Clone, Copy)]
pub(crate) struct Event {
    pub tick: u64,
    pub sequence: u64,
    pub kind: EventKind,
    pub channel: u8,
    pub first: u8,
    pub second: u8,
    pub value: u32,
}

fn push_event(events: &mut Vec<Event>, sequence: &mut u64, mut event: Event) -> Result<(), ParseError> {
    if *sequence == u64::MAX {
        return Err(midi_err("MIDI 事件顺序计数溢出"));
    }
    event.sequence = *sequence;
    *sequence += 1;
    events.push(event);
    Ok(())
}

fn read_channel_data(reader: &mut Reader<'_>, has_first: bool, first: u8, count: u8) -> Result<(u8, u8), ParseError> {
    let data1 = if has_first { first } else { reader.byte()? };
    if (data1 & 0x80) != 0 {
        return Err(midi_err("MIDI 通道数据字节包含状态位"));
    }
    let data2 = if count == 2 {
        let v = reader.byte()?;
        if (v & 0x80) != 0 {
            return Err(midi_err("MIDI 通道数据字节包含状态位"));
        }
        v
    } else {
        0
    };
    Ok((data1, data2))
}

fn parse_track(
    bytes: &[u8],
    sequence: &mut u64,
    event_count: &mut u64,
    limits: IrMidiLimits,
    events: &mut Vec<Event>,
) -> Result<u64, ParseError> {
    let mut reader = Reader::new(bytes);
    let mut tick = 0u64;
    let mut running_status = 0u8;

    while reader.remaining() != 0 {
        let delta = reader.vlq()?;
        tick = tick.checked_add(delta as u64).ok_or_else(|| midi_err("MIDI 绝对节拍溢出"))?;
        if *event_count == limits.events {
            return Err(midi_err("MIDI 事件数超过限制"));
        }
        *event_count += 1;

        let first = reader.byte()?;
        let has_first = (first & 0x80) == 0;
        let status = if has_first {
            if !(0x80..0xf0).contains(&running_status) {
                return Err(midi_err("MIDI running status 缺少通道状态"));
            }
            running_status
        } else if first < 0xf0 {
            running_status = first;
            first
        } else {
            running_status = 0;
            first
        };

        if status == 0xff {
            let meta_type = reader.byte()?;
            let length = reader.vlq()? as usize;
            let payload = reader.take(length)?;
            if meta_type == 0x51 {
                if payload.len() != 3 {
                    return Err(midi_err("MIDI tempo 事件长度不是三字节"));
                }
                let tempo = ((payload[0] as u32) << 16) | ((payload[1] as u32) << 8) | (payload[2] as u32);
                if tempo == 0 {
                    return Err(midi_err("MIDI tempo 不得为零"));
                }
                push_event(events, sequence, Event {
                    tick, sequence: 0, kind: EventKind::Tempo, channel: 0, first: 0, second: 0, value: tempo,
                })?;
            }
            if meta_type == 0x2f {
                if !payload.is_empty() {
                    return Err(midi_err("MIDI End-of-Track 事件必须为空"));
                }
                return Ok(tick);
            }
            continue;
        }

        if status == 0xf0 || status == 0xf7 {
            let len = reader.vlq()? as usize;
            reader.take(len)?;
            continue;
        }

        if status >= 0xf0 {
            let skip_len = match status {
                0xf1 | 0xf3 => 1usize,
                0xf2 => 2usize,
                0xf6 | 0xf8 | 0xf9 | 0xfa | 0xfb | 0xfc | 0xfd | 0xfe => 0usize,
                _ => return Err(midi_err("MIDI system 状态不受支持")),
            };
            reader.take(skip_len)?;
            continue;
        }

        let message = status & 0xf0;
        let channel = status & 0x0f;
        let data_count = if message == 0xc0 || message == 0xd0 { 1u8 } else { 2u8 };
        let (data1, data2) = read_channel_data(&mut reader, has_first, first, data_count)?;
        let (kind, value) = match message {
            0x80 => (EventKind::NoteOff, 0u32),
            0x90 => (if data2 == 0 { EventKind::NoteOff } else { EventKind::NoteOn }, 0u32),
            0xb0 => (EventKind::Control, 0u32),
            0xc0 => (EventKind::Program, 0u32),
            0xe0 => (EventKind::PitchBend, ((data2 as u32) << 7) | (data1 as u32)),
            _ => continue,
        };
        push_event(events, sequence, Event {
            tick, sequence: 0, kind, channel, first: data1, second: data2, value,
        })?;
    }
    Ok(tick)
}

pub(crate) fn parse_midi(source: &[u8], limits: IrMidiLimits) -> Result<IrMidiResult, ParseError> {
    if source.is_empty() || source.len() > limits.bytes || limits.bytes == 0 || limits.tracks == 0 || limits.events == 0 {
        return Err(midi_err("MIDI 文件为空或超出解析限制"));
    }
    let mut reader = Reader::new(source);
    reader.signature(b"MThd")?;
    let header_len = reader.be32()? as usize;
    if header_len < MIDI_HEADER_MIN_LEN || header_len > reader.remaining() {
        return Err(midi_err("MIDI 文件头长度无效"));
    }
    let mut header = Reader::new(reader.take(header_len)?);
    let format = header.be16()?;
    let track_count = header.be16()?;
    let division = header.be16()?;
    if format > 1 {
        return Err(midi_err("MIDI format 2 不能合并为单一乐曲"));
    }
    if track_count == 0 || (track_count as u32) > limits.tracks {
        return Err(midi_err("MIDI 轨道数超出限制"));
    }
    if format == 0 && track_count != 1 {
        return Err(midi_err("MIDI format 0 必须只有一条轨道"));
    }

    let (uses_smpte, ticks_per_quarter, frames_per_second_code, ticks_per_frame) =
        if (division & SMPTE_DIVISION_MASK) == 0 {
            if division == 0 {
                return Err(midi_err("MIDI PPQ division 不得为零"));
            }
            (false, division, 0i8, 0u8)
        } else {
            let fps_code = ((division >> 8) as u8) as i8;
            let tpf = (division & 0xff) as u8;
            if tpf == 0 {
                return Err(midi_err("MIDI SMPTE 每帧节拍不得为零"));
            }
            (true, 0u16, fps_code, tpf)
        };

    let mut events = Vec::new();
    let mut sequence = 0u64;
    let mut event_count = 0u64;
    let mut end_tick = 0u64;
    for _ in 0..track_count {
        reader.signature(b"MTrk")?;
        let length = reader.be32()? as usize;
        let track_end = parse_track(reader.take(length)?, &mut sequence, &mut event_count, limits, &mut events)?;
        end_tick = end_tick.max(track_end);
    }

    let timeline = assemble_timeline(
        uses_smpte,
        frames_per_second_code,
        ticks_per_frame,
        ticks_per_quarter,
        end_tick,
        &mut events,
    )?;

    let (tempos_ptr, tempos_len, tempos_cap) = vec_into_raw_parts(timeline.tempos);
    let (programs_ptr, programs_len, programs_cap) = vec_into_raw_parts(timeline.programs);
    let (controls_ptr, controls_len, controls_cap) = vec_into_raw_parts(timeline.controls);
    let (pitch_bends_ptr, pitch_bends_len, pitch_bends_cap) = vec_into_raw_parts(timeline.pitch_bends);
    let (notes_ptr, notes_len, notes_cap) = vec_into_raw_parts(timeline.notes);

    Ok(IrMidiResult {
        format,
        track_count,
        division,
        uses_smpte,
        ticks_per_quarter,
        frames_per_second_code,
        ticks_per_frame,
        end_tick,
        duration_microseconds: timeline.duration_microseconds,
        tempos_ptr, tempos_len, tempos_cap,
        programs_ptr, programs_len, programs_cap,
        controls_ptr, controls_len, controls_cap,
        pitch_bends_ptr, pitch_bends_len, pitch_bends_cap,
        notes_ptr, notes_len, notes_cap,
    })
}

#[no_mangle]
pub unsafe extern "C" fn ir_midi_parse(
    data: *const u8,
    len: usize,
    limits: IrMidiLimits,
    out: *mut IrMidiResult,
    err: *mut IrError,
) -> bool {
    let slice = slice_from_raw(data, len);
    match parse_midi(slice, limits) {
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
pub unsafe extern "C" fn ir_midi_free(result: *mut IrMidiResult) {
    if result.is_null() {
        return;
    }
    let r = &mut *result;
    drop_raw_vec(r.tempos_ptr, r.tempos_len, r.tempos_cap);
    drop_raw_vec(r.programs_ptr, r.programs_len, r.programs_cap);
    drop_raw_vec(r.controls_ptr, r.controls_len, r.controls_cap);
    drop_raw_vec(r.pitch_bends_ptr, r.pitch_bends_len, r.pitch_bends_cap);
    drop_raw_vec(r.notes_ptr, r.notes_len, r.notes_cap);
    r.tempos_ptr = std::ptr::null_mut();
    r.programs_ptr = std::ptr::null_mut();
    r.controls_ptr = std::ptr::null_mut();
    r.pitch_bends_ptr = std::ptr::null_mut();
    r.notes_ptr = std::ptr::null_mut();
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_minimal_smf_and_rejects_malformed() {
        let mut smf = Vec::new();
        smf.extend_from_slice(b"MThd");
        smf.extend_from_slice(&6u32.to_be_bytes());
        smf.extend_from_slice(&0u16.to_be_bytes());
        smf.extend_from_slice(&1u16.to_be_bytes());
        smf.extend_from_slice(&480u16.to_be_bytes());
        let track = [0x00, 0x90, 60, 100, 0x83, 0x60, 0x80, 60, 0, 0x00, 0xff, 0x2f, 0x00];
        smf.extend_from_slice(b"MTrk");
        smf.extend_from_slice(&(track.len() as u32).to_be_bytes());
        smf.extend_from_slice(&track);

        let limits = IrMidiLimits { bytes: 1024 * 1024, tracks: 16, events: 1000 };
        let mut parsed = parse_midi(&smf, limits).unwrap();
        assert_eq!(parsed.notes_len, 1);
        assert_eq!(parsed.duration_microseconds, 500_000);
        unsafe { ir_midi_free(&mut parsed); }

        assert!(parse_midi(b"MThd\x00\x00\x00\x06\x00\x02\x00\x01\x01\xe0", limits).is_err());
        assert!(parse_midi(b"", limits).is_err());
    }
}
