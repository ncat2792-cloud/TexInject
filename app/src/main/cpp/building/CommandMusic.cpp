#include "CommandMusic.h"

#include "core/Json.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

namespace infinite::building {
namespace {
constexpr int32_t horizontalLimit = 30000000;
constexpr int32_t verticalLimit = 4096;
constexpr uint64_t ticksPerSecond = 20;
constexpr uint64_t microsecondsPerSecond = 1000000;
constexpr uint64_t roundedTickHalf = 500000;
constexpr int lowestPlayableNote = 48;
constexpr int highestPlayableNote = 84;
constexpr int referencePlayableNote = 66;

const char* instrument(bool percussion, uint8_t program, uint8_t note) {
    if (percussion) {
        if (note <= 36) return "note.bd";
        if (note == 38 || note == 40) return "note.snare";
        if (note >= 47 && note <= 50) return "note.bassattack";
        if (note >= 49 && note <= 59) return "note.anvil";
        return "note.hat";
    }
    if (program <= 7) return "note.harp";
    if (program <= 23) return "note.bell";
    if (program <= 31) return "note.guitar";
    if (program <= 39) return "note.bassattack";
    if (program <= 55) return "note.harp";
    if (program <= 79) return "note.flute";
    if (program <= 87) return "note.pling";
    if (program <= 95) return "note.bell";
    if (program <= 103) return "note.bit";
    if (program <= 111) return "note.iron_xylophone";
    if (program <= 119) return "note.xylobone";
    return "note.anvil";
}

uint64_t gameTick(uint64_t microseconds) {
    const uint64_t seconds = microseconds / microsecondsPerSecond;
    const uint64_t wholeTicks = seconds * ticksPerSecond;
    const uint64_t remainder = microseconds % microsecondsPerSecond;
    const uint64_t fractionNumerator = remainder * ticksPerSecond;
    const uint64_t rounded = (fractionNumerator + roundedTickHalf) / microsecondsPerSecond;
    return wholeTicks + rounded;
}

int foldedNote(uint8_t note) {
    int result = note;
    while (result < lowestPlayableNote) result += 12;
    while (result > highestPlayableNote) result -= 12;
    return result;
}

double notePitch(const formats::MidiNote& note) {
    if (note.percussion) return 1.0;
    const double semitones = static_cast<double>(foldedNote(note.note) - referencePlayableNote) / 12.0;
    return std::exp2(semitones);
}

std::string formatted(double value) {
    char buffer[32];
    const int size = std::snprintf(buffer, sizeof(buffer), "%.3f", value);
    assert(size > 0 && static_cast<size_t>(size) < sizeof(buffer));
    return {buffer, static_cast<size_t>(size)};
}

void validateOrigin(const std::array<int32_t, 3>& origin) {
    const std::array<int32_t, 3> limits{horizontalLimit, verticalLimit, horizontalLimit};
    for (size_t axis = 0; axis < origin.size(); ++axis) {
        if (origin[axis] < -limits[axis] || origin[axis] > limits[axis])
            throw Error("music_origin", "命令音乐坐标超出游戏范围");
    }
}

void appendPoint(cJSON* rows, const CommandMusicPoint& point, bool withCommand) {
    cJSON* row = cJSON_CreateObject();
    cJSON_AddItemToArray(rows, row);
    setString(row, "tick", std::to_string(point.tick));
    setString(row, "startMicroseconds", std::to_string(point.startMicroseconds));
    cJSON_AddNumberToObject(row, "channel", point.channel);
    cJSON_AddNumberToObject(row, "note", point.midiNote);
    cJSON_AddNumberToObject(row, "velocity", point.velocity);
    cJSON_AddNumberToObject(row, "program", point.program);
    cJSON_AddBoolToObject(row, "percussion", point.percussion);
    setString(row, "sound", point.sound);
    cJSON_AddNumberToObject(row, "volume", point.volume);
    cJSON_AddNumberToObject(row, "pitch", point.pitch);
    if (withCommand) setString(row, "command", point.command);
}
}

CommandMusicPlan compileCommandMusic(const formats::Midi& midi, std::array<int32_t, 3> origin) {
    validateOrigin(origin);
    if (midi.notes.empty()) throw Error("music_empty", "MIDI 不包含可播放的音符");
    CommandMusicPlan plan;
    plan.origin = origin;
    plan.durationTicks = gameTick(midi.durationMicroseconds);
    plan.points.reserve(midi.notes.size());
    for (const formats::MidiNote& note : midi.notes) {
        const double pitch = notePitch(note);
        const double volume = static_cast<double>(note.velocity) / 127.0;
        const std::string sound = instrument(note.percussion, note.program, note.note);
        const std::string command = "/playsound " + sound + " @a " +
            std::to_string(origin[0]) + ' ' + std::to_string(origin[1]) + ' ' +
            std::to_string(origin[2]) + ' ' + formatted(volume) + ' ' + formatted(pitch);
        plan.points.push_back({gameTick(note.startMicroseconds), note.startMicroseconds, note.channel, note.note,
            note.velocity, note.program, note.percussion, sound, volume, pitch, command});
    }
    std::stable_sort(plan.points.begin(), plan.points.end(), [](const CommandMusicPoint& left,
        const CommandMusicPoint& right) { return left.startMicroseconds < right.startMicroseconds; });
    return plan;
}

formats::Bdx compileCommandMusicLayout(const CommandMusicPlan& plan) {
    assert(!plan.points.empty());
    constexpr uint64_t chunkBlocks = 16;
    constexpr uint64_t layerMaxY = 200;
    uint64_t sideChunks = 1;
    while (sideChunks < 8 && plan.points.size() > sideChunks * sideChunks * chunkBlocks * chunkBlocks * layerMaxY) {
        ++sideChunks;
    }
    const uint64_t side = sideChunks * chunkBlocks;
    const uint64_t layerArea = side * side;
    const auto snakePos = [&](size_t idx) -> std::array<int32_t, 3> {
        const uint64_t layer = static_cast<uint64_t>(idx) / layerArea;
        const uint64_t inLayer = static_cast<uint64_t>(idx) % layerArea;
        const uint64_t row = inLayer / side;
        const uint64_t col = inLayer % side;
        const int32_t x = static_cast<int32_t>((row & 1U) == 0U ? col : side - 1 - col);
        const int32_t z = static_cast<int32_t>((layer & 1U) == 0U ? row : side - 1 - row);
        return {x, static_cast<int32_t>(layer), z};
    };
    const auto facingToward = [](std::array<int32_t, 3> from, std::array<int32_t, 3> to) -> int {
        const int32_t dx = to[0] - from[0], dy = to[1] - from[1], dz = to[2] - from[2];
        if (dy < 0) return 0;
        if (dy > 0) return 1;
        if (dz < 0) return 2;
        if (dz > 0) return 3;
        if (dx < 0) return 4;
        return 5;
    };

    formats::Bdx document;
    document.author = "Command Music";
    document.blocks.reserve(plan.points.size());
    uint64_t previousTick = 0;
    int lastFacing = 5;
    for (size_t index = 0; index < plan.points.size(); ++index) {
        const CommandMusicPoint& point = plan.points[index];
        assert(point.tick >= previousTick);
        const int64_t delay = index == 0 ? 0 : static_cast<int64_t>(point.tick - previousTick);
        if (delay > INT32_MAX) throw Error("music_layout", "命令音乐间隔超出 BDX 延迟范围");
        const bool first = index == 0;
        const std::array<int32_t, 3> pos = snakePos(index);
        const int facing = (index + 1 < plan.points.size())
            ? facingToward(pos, snakePos(index + 1)) : lastFacing;
        lastFacing = facing;
        formats::Bdx::Command command;
        command.mode = first ? 0 : 2;
        command.tickDelay = static_cast<int32_t>(delay);
        command.text = point.command;
        command.name = "Command Music " + std::to_string(index + 1);
        command.executeFirst = first;
        command.trackOutput = false;
        command.conditional = false;
        command.needRedstone = first;
        formats::Bdx::Block block;
        block.position = pos;
        block.identifier = first ? "minecraft:impulse_command_block" : "minecraft:chain_command_block";
        block.states = R"(["conditional_bit"=false,"facing_direction"=)" + std::to_string(facing) + "]";
        block.command = std::move(command);
        document.blocks.push_back(std::move(block));
        previousTick = point.tick;
    }
    return document;
}

size_t commandMusicMaximumBytes() {
    return formats::MidiLimits{}.bytes;
}

Json commandMusicJson(const formats::Midi& midi, const CommandMusicPlan& plan, bool includeCommands) {
    Json result = object();
    cJSON_AddNumberToObject(result.get(), "schema", 1);
    setString(result.get(), "format", "command-music-plan");
    cJSON* source = cJSON_AddObjectToObject(result.get(), "source");
    cJSON_AddNumberToObject(source, "format", midi.format);
    cJSON_AddNumberToObject(source, "trackCount", midi.trackCount);
    cJSON_AddNumberToObject(source, "division", midi.division);
    cJSON_AddBoolToObject(source, "usesSmpte", midi.usesSmpte);
    cJSON_AddNumberToObject(source, "ticksPerQuarter", midi.ticksPerQuarter);
    setString(source, "endTick", std::to_string(midi.endTick));
    setString(source, "durationMicroseconds", std::to_string(midi.durationMicroseconds));
    cJSON_AddNumberToObject(source, "notes", midi.notes.size());
    cJSON* generated = cJSON_AddObjectToObject(result.get(), "generated");
    cJSON* origin = cJSON_AddArrayToObject(generated, "origin");
    for (int32_t coordinate : plan.origin)
        cJSON_AddItemToArray(origin, cJSON_CreateNumber(coordinate));
    setString(generated, "durationTicks", std::to_string(plan.durationTicks));
    cJSON_AddNumberToObject(generated, "commandCount", plan.points.size());
    cJSON_AddNumberToObject(generated, "ticksPerSecond", ticksPerSecond);
    cJSON_AddBoolToObject(result.get(), "commandsIncluded", includeCommands);
    const size_t limit = includeCommands ? plan.points.size() : std::min<size_t>(8, plan.points.size());
    cJSON* rows = cJSON_AddArrayToObject(result.get(), includeCommands ? "commands" : "sample");
    for (size_t index = 0; index < limit; ++index) appendPoint(rows, plan.points[index], includeCommands);
    return result;
}

}
