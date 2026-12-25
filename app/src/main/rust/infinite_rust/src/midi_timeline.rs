use std::collections::VecDeque;

use crate::midi::{
    midi_err, Event, EventKind, IrMidiControlChange, IrMidiNote, IrMidiPitchBend,
    IrMidiProgramChange, IrMidiTempo,
};
use crate::ParseError;

const DEFAULT_TEMPO: u32 = 500_000;
const DEFAULT_PITCH_BEND_RANGE: u16 = 200;
const MICROSECONDS_PER_SECOND: f64 = 1_000_000.0;
const CENTS_PER_SEMITONE: u16 = 100;
const MAX_PITCH_BEND_CENTS: u8 = 99;
const DEFAULT_RPN_VALUE: u8 = 127;
const PERCUSSION_CHANNEL: u8 = 9;
const PITCH_BEND_CENTER: i32 = 8192;
const SUSTAIN_ON_THRESHOLD: u8 = 64;

struct TempoSegment {
    tick: u64,
    microseconds: f64,
    tempo: u32,
}

struct Timing {
    uses_smpte: bool,
    ticks_per_quarter: u16,
    us_per_tick: f64,
    segments: Vec<TempoSegment>,
    tempo_events: Vec<IrMidiTempo>,
}

impl Timing {
    fn new(
        uses_smpte: bool,
        frames_code: i8,
        ticks_per_frame: u8,
        ticks_per_quarter: u16,
        events: &[Event],
    ) -> Result<Self, ParseError> {
        if uses_smpte {
            let frames = match frames_code {
                -24 => 24.0f64,
                -25 => 25.0f64,
                -29 => 30_000.0f64 / 1001.0f64,
                -30 => 30.0f64,
                _ => return Err(midi_err("MIDI SMPTE 帧率不受支持")),
            };
            if ticks_per_frame == 0 {
                return Err(midi_err("MIDI SMPTE 每帧节拍为零"));
            }
            return Ok(Self {
                uses_smpte: true,
                ticks_per_quarter,
                us_per_tick: MICROSECONDS_PER_SECOND / (frames * ticks_per_frame as f64),
                segments: Vec::new(),
                tempo_events: Vec::new(),
            });
        }
        if ticks_per_quarter == 0 {
            return Err(midi_err("MIDI PPQ 每拍节拍为零"));
        }
        let mut tempos: Vec<&Event> = events.iter().filter(|e| e.kind == EventKind::Tempo).collect();
        tempos.sort_by_key(|e| (e.tick, e.sequence));
        let mut segments = vec![TempoSegment { tick: 0, microseconds: 0.0, tempo: DEFAULT_TEMPO }];
        let mut tempo_events = Vec::with_capacity(tempos.len());
        for ev in tempos {
            tempo_events.push(IrMidiTempo { tick: ev.tick, microseconds_per_quarter: ev.value });
            let prev = segments.last_mut().unwrap();
            let elapsed = (ev.tick - prev.tick) as f64 * prev.tempo as f64 / ticks_per_quarter as f64;
            let at_change = prev.microseconds + elapsed;
            if ev.tick == prev.tick {
                prev.tempo = ev.value;
            } else {
                segments.push(TempoSegment { tick: ev.tick, microseconds: at_change, tempo: ev.value });
            }
        }
        Ok(Self {
            uses_smpte: false,
            ticks_per_quarter,
            us_per_tick: 0.0,
            segments,
            tempo_events,
        })
    }

    fn at(&self, tick: u64) -> Result<u64, ParseError> {
        let value = if self.uses_smpte {
            tick as f64 * self.us_per_tick
        } else {
            let idx = self.segments.partition_point(|s| s.tick <= tick);
            let seg = &self.segments[idx.saturating_sub(1)];
            seg.microseconds + (tick - seg.tick) as f64 * seg.tempo as f64 / self.ticks_per_quarter as f64
        };
        if !value.is_finite() || value < 0.0 || value > u64::MAX as f64 {
            return Err(midi_err("MIDI 时长超出表示范围"));
        }
        Ok((value + 0.5).floor() as u64)
    }
}

struct Channel {
    program: u8,
    sustain: bool,
    pitch_bend: i16,
    pitch_bend_range: u16,
    rpn_msb: u8,
    rpn_lsb: u8,
    held: Vec<VecDeque<usize>>,
    sustained: Vec<usize>,
}

impl Channel {
    fn new() -> Self {
        Self {
            program: 0,
            sustain: false,
            pitch_bend: 0,
            pitch_bend_range: DEFAULT_PITCH_BEND_RANGE,
            rpn_msb: DEFAULT_RPN_VALUE,
            rpn_lsb: DEFAULT_RPN_VALUE,
            held: vec![VecDeque::new(); 128],
            sustained: Vec::new(),
        }
    }
}

fn finish_note(note: &mut IrMidiNote, tick: u64, timing: &Timing, sustain_rel: bool, eof: bool) -> Result<(), ParseError> {
    note.end_tick = note.start_tick.max(tick);
    note.ended_by_sustain_release = sustain_rel;
    note.ended_by_end_of_file = eof;
    note.end_microseconds = timing.at(note.end_tick)?;
    Ok(())
}

fn release_sustained(ch: &mut Channel, notes: &mut [IrMidiNote], tick: u64, timing: &Timing) -> Result<(), ParseError> {
    for idx in ch.sustained.drain(..) {
        finish_note(&mut notes[idx], tick, timing, true, false)?;
    }
    Ok(())
}

fn release_held(ch: &mut Channel, notes: &mut [IrMidiNote], tick: u64, timing: &Timing) -> Result<(), ParseError> {
    for queue in &mut ch.held {
        while let Some(idx) = queue.pop_front() {
            let note = &mut notes[idx];
            note.has_key_release = true;
            note.key_release_tick = tick;
            if ch.sustain {
                note.sustain_extended = true;
                ch.sustained.push(idx);
            } else {
                finish_note(note, tick, timing, false, false)?;
            }
        }
    }
    Ok(())
}

fn force_end(ch: &mut Channel, notes: &mut [IrMidiNote], tick: u64, timing: &Timing) -> Result<(), ParseError> {
    for queue in &mut ch.held {
        while let Some(idx) = queue.pop_front() {
            finish_note(&mut notes[idx], tick, timing, false, false)?;
        }
    }
    for idx in ch.sustained.drain(..) {
        finish_note(&mut notes[idx], tick, timing, false, false)?;
    }
    Ok(())
}

fn release_note(
    ch: &mut Channel,
    notes: &mut [IrMidiNote],
    num: u8,
    velocity: u8,
    tick: u64,
    timing: &Timing,
) -> Result<(), ParseError> {
    let Some(idx) = ch.held[num as usize].pop_front() else {
        return Ok(());
    };
    let note = &mut notes[idx];
    note.has_key_release = true;
    note.key_release_tick = tick;
    note.release_velocity = velocity;
    if ch.sustain {
        note.sustain_extended = true;
        ch.sustained.push(idx);
    } else {
        finish_note(note, tick, timing, false, false)?;
    }
    Ok(())
}

fn handle_control(
    ch: &mut Channel,
    notes: &mut [IrMidiNote],
    controller: u8,
    value: u8,
    tick: u64,
    timing: &Timing,
) -> Result<(), ParseError> {
    match controller {
        6 => {
            if ch.rpn_msb == 0 && ch.rpn_lsb == 0 {
                ch.pitch_bend_range = (value as u16) * CENTS_PER_SEMITONE + (ch.pitch_bend_range % CENTS_PER_SEMITONE);
            }
        }
        38 => {
            if ch.rpn_msb == 0 && ch.rpn_lsb == 0 {
                ch.pitch_bend_range = (ch.pitch_bend_range / CENTS_PER_SEMITONE) * CENTS_PER_SEMITONE
                    + value.min(MAX_PITCH_BEND_CENTS) as u16;
            }
        }
        64 => {
            let next = value >= SUSTAIN_ON_THRESHOLD;
            if ch.sustain && !next {
                release_sustained(ch, notes, tick, timing)?;
            }
            ch.sustain = next;
        }
        100 => ch.rpn_lsb = value,
        101 => ch.rpn_msb = value,
        120 => force_end(ch, notes, tick, timing)?,
        121 => {
            if ch.sustain {
                release_sustained(ch, notes, tick, timing)?;
            }
            ch.sustain = false;
            ch.pitch_bend = 0;
            ch.pitch_bend_range = DEFAULT_PITCH_BEND_RANGE;
            ch.rpn_msb = DEFAULT_RPN_VALUE;
            ch.rpn_lsb = DEFAULT_RPN_VALUE;
        }
        123 => release_held(ch, notes, tick, timing)?,
        _ => {}
    }
    Ok(())
}

pub(crate) struct TimelineOutput {
    pub duration_microseconds: u64,
    pub tempos: Vec<IrMidiTempo>,
    pub programs: Vec<IrMidiProgramChange>,
    pub controls: Vec<IrMidiControlChange>,
    pub pitch_bends: Vec<IrMidiPitchBend>,
    pub notes: Vec<IrMidiNote>,
}

pub(crate) fn assemble_timeline(
    uses_smpte: bool,
    frames_code: i8,
    ticks_per_frame: u8,
    ticks_per_quarter: u16,
    end_tick: u64,
    events: &mut [Event],
) -> Result<TimelineOutput, ParseError> {
    let timing = Timing::new(uses_smpte, frames_code, ticks_per_frame, ticks_per_quarter, events)?;
    let duration_microseconds = timing.at(end_tick)?;
    events.sort_by_key(|e| (e.tick, e.kind, e.sequence));

    let mut channels: Vec<Channel> = (0..16).map(|_| Channel::new()).collect();
    let mut programs = Vec::new();
    let mut controls = Vec::new();
    let mut pitch_bends = Vec::new();
    let mut notes = Vec::new();

    for ev in events.iter() {
        if ev.kind == EventKind::Tempo {
            continue;
        }
        let ch = &mut channels[ev.channel as usize];
        match ev.kind {
            EventKind::NoteOff => release_note(ch, &mut notes, ev.first, ev.second, ev.tick, &timing)?,
            EventKind::Control => {
                controls.push(IrMidiControlChange {
                    tick: ev.tick, channel: ev.channel, controller: ev.first, value: ev.second,
                });
                handle_control(ch, &mut notes, ev.first, ev.second, ev.tick, &timing)?;
            }
            EventKind::Program => {
                ch.program = ev.first;
                programs.push(IrMidiProgramChange { tick: ev.tick, channel: ev.channel, program: ev.first });
            }
            EventKind::PitchBend => {
                ch.pitch_bend = (ev.value as i32 - PITCH_BEND_CENTER) as i16;
                pitch_bends.push(IrMidiPitchBend { tick: ev.tick, channel: ev.channel, value: ch.pitch_bend });
            }
            EventKind::NoteOn => {
                let start_us = timing.at(ev.tick)?;
                let idx = notes.len();
                notes.push(IrMidiNote {
                    start_tick: ev.tick,
                    key_release_tick: ev.tick,
                    end_tick: ev.tick,
                    start_microseconds: start_us,
                    end_microseconds: start_us,
                    channel: ev.channel,
                    note: ev.first,
                    velocity: ev.second,
                    release_velocity: 0,
                    program: ch.program,
                    pitch_bend: ch.pitch_bend,
                    pitch_bend_range_cents: ch.pitch_bend_range,
                    percussion: ev.channel == PERCUSSION_CHANNEL,
                    has_key_release: false,
                    sustain_extended: false,
                    ended_by_sustain_release: false,
                    ended_by_end_of_file: false,
                });
                ch.held[ev.first as usize].push_back(idx);
            }
            EventKind::Tempo => {}
        }
    }

    for ch in &mut channels {
        for queue in &mut ch.held {
            while let Some(idx) = queue.pop_front() {
                finish_note(&mut notes[idx], end_tick, &timing, false, true)?;
            }
        }
        for idx in ch.sustained.drain(..) {
            finish_note(&mut notes[idx], end_tick, &timing, false, true)?;
        }
    }

    Ok(TimelineOutput {
        duration_microseconds,
        tempos: timing.tempo_events,
        programs,
        controls,
        pitch_bends,
        notes,
    })
}
