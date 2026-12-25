#include "Midi.h"
#include "core/Json.h"
#include "infinite_rust.h"

namespace infinite::formats {
namespace {

struct MidiGuard {
    IrMidiResult raw{};
    ~MidiGuard() { ir_midi_free(&raw); }
};

}

Midi readMidi(std::span<const uint8_t> source, MidiLimits limits) {
    const IrMidiLimits rawLimits{limits.bytes, limits.tracks, limits.events};
    MidiGuard guard;
    IrError err{};
    if (!ir_midi_parse(source.data(), source.size(), rawLimits, &guard.raw, &err))
        throw Error(err.code, err.message);

    const IrMidiResult& src = guard.raw;
    Midi midi{};
    midi.format = src.format;
    midi.trackCount = src.track_count;
    midi.division = src.division;
    midi.usesSmpte = src.uses_smpte;
    midi.ticksPerQuarter = src.ticks_per_quarter;
    midi.framesPerSecondCode = src.frames_per_second_code;
    midi.ticksPerFrame = src.ticks_per_frame;
    midi.endTick = src.end_tick;
    midi.durationMicroseconds = src.duration_microseconds;

    midi.tempos.reserve(src.tempos_len);
    for (size_t i = 0; i < src.tempos_len; ++i)
        midi.tempos.push_back({src.tempos_ptr[i].tick, src.tempos_ptr[i].microseconds_per_quarter});

    midi.programs.reserve(src.programs_len);
    for (size_t i = 0; i < src.programs_len; ++i)
        midi.programs.push_back({src.programs_ptr[i].tick, src.programs_ptr[i].channel, src.programs_ptr[i].program});

    midi.controls.reserve(src.controls_len);
    for (size_t i = 0; i < src.controls_len; ++i) {
        const IrMidiControlChange& item = src.controls_ptr[i];
        midi.controls.push_back({item.tick, item.channel, item.controller, item.value});
    }

    midi.pitchBends.reserve(src.pitch_bends_len);
    for (size_t i = 0; i < src.pitch_bends_len; ++i)
        midi.pitchBends.push_back({src.pitch_bends_ptr[i].tick, src.pitch_bends_ptr[i].channel, src.pitch_bends_ptr[i].value});

    midi.notes.reserve(src.notes_len);
    for (size_t i = 0; i < src.notes_len; ++i) {
        const IrMidiNote& n = src.notes_ptr[i];
        midi.notes.push_back({
            n.start_tick, n.key_release_tick, n.end_tick, n.start_microseconds, n.end_microseconds,
            n.channel, n.note, n.velocity, n.release_velocity, n.program, n.pitch_bend,
            n.pitch_bend_range_cents, n.percussion, n.has_key_release, n.sustain_extended,
            n.ended_by_sustain_release, n.ended_by_end_of_file
        });
    }
    return midi;
}

}
