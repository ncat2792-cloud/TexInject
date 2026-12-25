#pragma once

#include "core/Json.h"
#include "formats/Bdx.h"
#include "formats/Midi.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace infinite::building {

struct CommandMusicPoint {
    uint64_t tick;
    uint64_t startMicroseconds;
    uint8_t channel;
    uint8_t midiNote;
    uint8_t velocity;
    uint8_t program;
    bool percussion;
    std::string sound;
    double volume;
    double pitch;
    std::string command;
};

struct CommandMusicPlan {
    std::array<int32_t, 3> origin;
    uint64_t durationTicks;
    std::vector<CommandMusicPoint> points;
};

CommandMusicPlan compileCommandMusic(const formats::Midi& midi,
    std::array<int32_t, 3> origin);
Json commandMusicJson(const formats::Midi& midi, const CommandMusicPlan& plan,
    bool includeCommands);
formats::Bdx compileCommandMusicLayout(const CommandMusicPlan& plan);
size_t commandMusicMaximumBytes();

}
