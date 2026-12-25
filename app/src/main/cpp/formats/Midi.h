#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace infinite::formats {

struct MidiLimits {
    std::size_t bytes = 64U * 1024U * 1024U;
    uint32_t tracks = 256;
    uint64_t events = 1'000'000;
};

struct MidiTempo {
    uint64_t tick;
    uint32_t microsecondsPerQuarter;
};

struct MidiProgramChange {
    uint64_t tick;
    uint8_t channel;
    uint8_t program;
};

struct MidiControlChange {
    uint64_t tick;
    uint8_t channel;
    uint8_t controller;
    uint8_t value;
};

struct MidiPitchBend {
    uint64_t tick;
    uint8_t channel;
    int16_t value;
};

struct MidiNote {
    uint64_t startTick;
    uint64_t keyReleaseTick;
    uint64_t endTick;
    uint64_t startMicroseconds;
    uint64_t endMicroseconds;
    uint8_t channel;
    uint8_t note;
    uint8_t velocity;
    uint8_t releaseVelocity;
    uint8_t program;
    int16_t pitchBend;
    uint16_t pitchBendRangeCents;
    bool percussion;
    bool hasKeyRelease;
    bool sustainExtended;
    bool endedBySustainRelease;
    bool endedByEndOfFile;
};

struct Midi {
    uint16_t format;
    uint16_t trackCount;
    uint16_t division;
    bool usesSmpte;
    uint16_t ticksPerQuarter;
    int8_t framesPerSecondCode;
    uint8_t ticksPerFrame;
    uint64_t endTick;
    uint64_t durationMicroseconds;
    std::vector<MidiTempo> tempos;
    std::vector<MidiProgramChange> programs;
    std::vector<MidiControlChange> controls;
    std::vector<MidiPitchBend> pitchBends;
    std::vector<MidiNote> notes;
};

Midi readMidi(std::span<const uint8_t> source, MidiLimits limits = {});

}
