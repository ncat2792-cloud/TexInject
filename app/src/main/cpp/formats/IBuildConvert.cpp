#include "IBuildConvert.h"
#include "RawNbt.h"
#include "core/Json.h"
#include "platform/crypto/Crypto.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <map>
#include <string>

namespace infinite::formats {
namespace {
struct State {
    std::string name, canonical, bdxStates;
    std::vector<std::pair<std::string, std::string>> properties;
};

std::string bdxState(const std::vector<std::pair<std::string, std::string>>& properties) {
    if (properties.empty()) return {};
    std::string result = "[";
    for (size_t index = 0; index < properties.size(); ++index) {
        if (index) result.push_back(',');
        result += "\"" + properties[index].first + "\"=" + properties[index].second;
    }
    result.push_back(']');
    return result;
}

[[noreturn]] void invalid(const char* message) {
    throw Error("ibuild_convert", message);
}

State parseState(std::string_view value) {
    if (value.empty()) invalid("IBuild 方块状态为空");
    State result;
    const size_t bracket = value.find('[');
    if (bracket == std::string_view::npos) {
        result.name = value;
        result.canonical = value;
        return result;
    }
    if (!value.ends_with(']')) invalid("IBuild 方块状态缺少右括号");
    result.name = value.substr(0, bracket);
    std::string_view fields = value.substr(bracket + 1, value.size() - bracket - 2);
    size_t begin = 0;
    while (begin < fields.size()) {
        const size_t end = fields.find(',', begin);
        const std::string_view field = fields.substr(begin, end == fields.npos ? end : end - begin);
        const size_t equals = field.find('=');
        if (equals == field.npos || equals == 0 || equals + 1 == field.size()) invalid("IBuild 方块属性格式错误");
        result.properties.emplace_back(std::string(field.substr(0, equals)), std::string(field.substr(equals + 1)));
        if (end == fields.npos) break;
        begin = end + 1;
    }
    result.canonical = std::string(value);
    result.bdxStates = bdxState(result.properties);
    return result;
}

State rawState(const IBuild::RawBlock& block) {
    State result;
    result.name = block.identifier;
    result.properties = {};
    if (block.identifier.empty()) invalid("IBuild 原始方块缺少标识");
    if (!block.stateJson.empty()) {
        const Json states = parse(block.stateJson);
        if (!cJSON_IsObject(states.get())) invalid("IBuild 原始方块状态必须为对象");
        std::map<std::string, std::string> ordered;
        for (const cJSON* item = states->child; item; item = item->next) {
            if (cJSON_IsNull(item)) continue;
            if (cJSON_IsBool(item)) ordered[item->string] = cJSON_IsTrue(item) ? "true" : "false";
            else if (cJSON_IsNumber(item)) {
                const int64_t integer = static_cast<int64_t>(item->valuedouble);
                if (std::floor(item->valuedouble) != item->valuedouble) invalid("IBuild 方块属性必须为整数");
                ordered[item->string] = std::to_string(integer);
            } else if (cJSON_IsString(item)) ordered[item->string] = item->valuestring;
            else invalid("IBuild 方块属性类型无效");
        }
        result.properties.assign(ordered.begin(), ordered.end());
    }
    result.canonical = result.name;
    result.bdxStates = bdxState(result.properties);
    if (!result.properties.empty()) {
        result.canonical.push_back('[');
        for (size_t index = 0; index < result.properties.size(); ++index) {
            if (index) result.canonical.push_back(',');
            result.canonical += result.properties[index].first;
            result.canonical.push_back('=');
            result.canonical += result.properties[index].second;
        }
        result.canonical.push_back(']');
    }
    return result;
}

class Voxels {
public:
    explicit Voxels(const IBuild& document, bool allowEntities = false) : document(document) {
        uint64_t count = 1;
        for (int32_t extent : document.dimensions) {
            if (extent <= 0) invalid("IBuild 维度必须为正数");
            count *= static_cast<uint64_t>(extent);
            if (count > 65536ULL * 65536ULL) invalid("IBuild 体素数量超出限制");
        }
        if (document.indices.size() != count || document.palette.empty()) invalid("IBuild 索引与维度不匹配");
        if (document.palette.front() != "minecraft:air") invalid("IBuild 调色板首项必须为空气");
        palette.emplace("minecraft:air", 0);
        states.push_back(parseState("minecraft:air"));
        for (const IBuild::RawBlock& block : document.rawBlocks) {
            if (!allowEntities && !block.entityJson.empty())
                throw Error("world_export_entities", "该格式无法保留方块实体，请选择 IBuild、Infinity 或 BDX");
            for (size_t axis = 0; axis < 3; ++axis)
                if (block.position[axis] < 0 || block.position[axis] >= document.dimensions[axis]) invalid("IBuild 原始方块坐标越界");
        }
    }

    void build() {
        raw.clear();
        for (const IBuild::RawBlock& block : document.rawBlocks) {
            if (!raw.emplace(index(block.position), &block).second) invalid("IBuild 原始方块坐标重复");
        }
        voxels.reserve(document.indices.size());
        for (size_t cell = 0; cell < document.indices.size(); ++cell) {
            const auto found = raw.find(cell);
            if (found != raw.end()) {
                voxels.push_back(add(rawState(*found->second)));
                continue;
            }
            const uint16_t source = document.indices[cell];
            if (source >= document.palette.size()) invalid("IBuild 调色板索引越界");
            voxels.push_back(add(parseState(document.palette[source])));
        }
    }

    const IBuild::RawBlock* rawBlock(size_t cell) const {
        const auto found = raw.find(cell);
        return found == raw.end() ? nullptr : found->second;
    }

    size_t index(const std::array<int32_t, 3>& point) const {
        for (size_t axis = 0; axis < point.size(); ++axis)
            if (point[axis] < 0 || point[axis] >= document.dimensions[axis]) invalid("IBuild 方块坐标越界");
        const size_t width = static_cast<size_t>(document.dimensions[0]);
        const size_t depth = static_cast<size_t>(document.dimensions[2]);
        return static_cast<size_t>(point[0]) + width *
            (static_cast<size_t>(point[2]) + depth * static_cast<size_t>(point[1]));
    }

    std::vector<State> states;
    std::vector<uint16_t> voxels;

private:
    uint16_t add(State state) {
        const auto found = palette.find(state.canonical);
        if (found != palette.end()) return found->second;
        if (states.size() == 65536) invalid("IBuild 转换后的调色板超过 65536 项");
        const uint16_t id = static_cast<uint16_t>(states.size());
        palette.emplace(state.canonical, id);
        states.push_back(std::move(state));
        return id;
    }

    const IBuild& document;
    std::map<size_t, const IBuild::RawBlock*> raw;
    std::map<std::string, uint16_t> palette;
};

std::optional<uint16_t> commandMode(std::string_view identifier) {
    if (identifier == "minecraft:command_block" || identifier == "minecraft:impulse_command_block") return 0;
    if (identifier == "minecraft:repeating_command_block") return 1;
    if (identifier == "minecraft:chain_command_block") return 2;
    return std::nullopt;
}

std::string commandIdentifier(uint16_t mode) {
    switch (mode) {
    case 0: return "minecraft:impulse_command_block";
    case 1: return "minecraft:repeating_command_block";
    case 2: return "minecraft:chain_command_block";
    }
    invalid("IBuild 命令方块模式无效");
}

const cJSON* nbtEntry(const cJSON* root, std::string_view name) {
    const cJSON* entries = cJSON_GetObjectItemCaseSensitive(root, "value");
    if (!cJSON_IsArray(entries)) invalid("NBT Compound 值无效");
    for (const cJSON* entry = entries->child; entry; entry = entry->next) {
        if (!cJSON_IsObject(entry) || crypto::decode64(stringField(entry, "name")) != name) continue;
        const cJSON* tag = cJSON_GetObjectItemCaseSensitive(entry, "tag");
        if (!cJSON_IsObject(tag)) invalid("NBT Compound 成员缺少标签");
        return tag;
    }
    return nullptr;
}

std::string nbtString(const cJSON* root, const char* name) {
    const cJSON* tag = nbtEntry(root, name);
    if (!tag) return {};
    if (integerField(tag, "type") != 8) invalid("命令方块字符串字段类型无效");
    return crypto::decode64(stringField(tag, "value"));
}

std::optional<int64_t> nbtInteger(const cJSON* root, const char* name) {
    const cJSON* tag = nbtEntry(root, name);
    if (!tag) return std::nullopt;
    const int64_t type = integerField(tag, "type");
    if (type != 1 && type != 3) invalid("命令方块整数字段类型无效");
    return integerField(tag, "value");
}

bool nbtFlag(const cJSON* root, const char* name, bool defaulted) {
    const std::optional<int64_t> value = nbtInteger(root, name);
    return value ? *value != 0 : defaulted;
}

std::optional<IBuild::CommandBlock> commandFromRaw(const IBuild::RawBlock& block) {
    const std::optional<uint16_t> mode = commandMode(block.identifier);
    if (!mode || block.entityJson.empty()) return std::nullopt;
    const Json json = parse(block.entityJson);
    const cJSON* root = cJSON_GetObjectItemCaseSensitive(json.get(), "rawNbt");
    if (!root) return std::nullopt;
    if (!cJSON_IsObject(root) || integerField(root, "type") != 10) invalid("命令方块 rawNbt 根类型无效");
    const std::optional<int64_t> tick = nbtInteger(root, "TickDelay");
    if (tick && (*tick < 0 || *tick > INT32_MAX)) invalid("命令方块 TickDelay 越界");
    const bool trackOutput = nbtFlag(root, "TrackOutput", false);
    const bool conditional = nbtFlag(root, "conditionMet", nbtFlag(root, "LPCondionalMode", false));
    const bool autoMode = nbtFlag(root, "auto", false);
    uint8_t flags = 0;
    if (nbtFlag(root, "ExecuteOnFirstTick", false)) flags |= 1;
    if (trackOutput) flags |= 2;
    if (conditional) flags |= 4;
    if (!autoMode) flags |= 8;
    IBuild::CommandBlock command;
    command.position = block.position;
    command.mode = *mode;
    command.flags = flags;
    command.tickDelay = tick ? static_cast<int32_t>(*tick) : 0;
    command.command = nbtString(root, "Command");
    command.lastOutput = nbtString(root, "LastOutput");
    command.name = nbtString(root, "CustomName");
    command.filteredName = nbtString(root, "FilteredName");
    return command;
}

CommandBlockNbt commandNbt(const IBuild::CommandBlock& source) {
    if (source.mode > 2 || (source.flags & ~uint8_t{15}) != 0 || source.tickDelay < 0)
        invalid("IBuild 命令方块字段无效");
    return {source.mode, source.flags, source.tickDelay, source.command,
        source.lastOutput, source.name, source.filteredName};
}

std::vector<BlockEntityNbt> blockEntities(const IBuild& document, Voxels& values) {
    using Position = std::array<int32_t, 3>;
    std::map<Position, const IBuild::CommandBlock*> commands;
    for (const IBuild::CommandBlock& command : document.commandBlocks) {
        const size_t cell = values.index(command.position);
        const uint16_t palette = values.voxels[cell];
        if (palette == 0 || values.states[palette].name != commandIdentifier(command.mode))
            invalid("IBuild 命令方块坐标与方块类型不一致");
        if (!commands.emplace(command.position, &command).second) invalid("IBuild 命令方块坐标重复");
    }
    std::vector<BlockEntityNbt> entities;
    std::map<Position, bool> emitted;
    for (const IBuild::RawBlock& block : document.rawBlocks) {
        const auto explicitCommand = commands.find(block.position);
        std::optional<IBuild::CommandBlock> derived;
        if (explicitCommand == commands.end()) derived = commandFromRaw(block);
        const IBuild::CommandBlock* command = explicitCommand != commands.end() ? explicitCommand->second : nullptr;
        if (derived) command = &*derived;
        if (block.entityJson.empty() && !command) continue;
        BlockEntityNbt entity{block.position, block.identifier, block.entityJson, {}};
        if (command) {
            entity.identifier = commandIdentifier(command->mode);
            entity.command = commandNbt(*command);
            emitted.emplace(block.position, true);
        }
        entities.push_back(std::move(entity));
    }
    for (const IBuild::CommandBlock& command : document.commandBlocks) {
        if (emitted.contains(command.position)) continue;
        entities.push_back({command.position, commandIdentifier(command.mode), {}, commandNbt(command)});
    }
    return entities;
}
}

Schematic schematicFromIBuild(const IBuild& document) {
    Voxels values(document, true);
    values.build();
    Schematic result;
    result.dimensions = document.dimensions;
    result.offset = {-document.sourceOrigin[0], -document.sourceOrigin[1], -document.sourceOrigin[2]};
    SpongeV2 sponge;
    sponge.layout = SpongeV2::Layout::V3;
    sponge.layoutVersion = 3;
    for (const State& state : values.states) sponge.palette.push_back(state.canonical);
    std::vector<BlockEntityNbt> entities = blockEntities(document, values);
    sponge.voxels = std::move(values.voxels);
    if (!entities.empty()) {
        const std::string tag = encodeSpongeBlockEntities(entities);
        sponge.blockTags.emplace_back(tag.begin(), tag.end());
    }
    result.blocks = std::move(sponge);
    return result;
}

Bdx bdxFromIBuild(const IBuild& document) {
    Voxels values(document, true);
    values.build();
    Bdx result;
    result.author = document.name;
    const size_t width = static_cast<size_t>(document.dimensions[0]);
    const size_t depth = static_cast<size_t>(document.dimensions[2]);
    std::map<Bdx::Position, size_t> positions;
    std::map<std::array<int32_t, 3>, IBuild::CommandBlock> commandRecords;
    for (const IBuild::CommandBlock& source : document.commandBlocks) {
        if (source.mode > 2 || source.tickDelay < 0 || (source.flags & ~uint8_t{15}) != 0)
            invalid("IBuild 命令方块字段无效");
        if (!commandRecords.emplace(source.position, source).second) invalid("IBuild 命令方块坐标重复");
    }
    for (const IBuild::RawBlock& raw : document.rawBlocks) {
        if (commandRecords.contains(raw.position)) continue;
        const std::optional<IBuild::CommandBlock> derived = commandFromRaw(raw);
        if (derived) commandRecords.emplace(raw.position, *derived);
    }
    for (size_t cell = 0; cell < values.voxels.size(); ++cell) {
        const uint16_t id = values.voxels[cell];
        if (id == 0) continue;
        const State& state = values.states[id];
        const int32_t x = static_cast<int32_t>(cell % width);
        const int32_t y = static_cast<int32_t>(cell / (width * depth));
        const int32_t z = static_cast<int32_t>((cell / width) % depth);
        const Bdx::Position position{x, y, z};
        Bdx::Block block{position, state.name, state.bdxStates, 0, {}, {}, {}};
        if (const IBuild::RawBlock* raw = values.rawBlock(cell); raw && !raw->entityJson.empty()) {
            const Json entity = parse(raw->entityJson);
            if (!cJSON_IsObject(entity.get())) invalid("IBuild 方块实体摘要必须为对象");
            const std::string encoded = encodeBedrockBlockEntityNbt(*entity.get());
            block.entityNbt.assign(encoded.begin(), encoded.end());
        }
        const auto command = commandRecords.find({x, y, z});
        if (command != commandRecords.end()) {
            const IBuild::CommandBlock& source = command->second;
            if (state.name != commandIdentifier(source.mode)) invalid("BDX 命令方块坐标与方块类型不一致");
            constexpr uint8_t executeFirst = 1, trackOutput = 2, conditional = 4, needRedstone = 8;
            block.command = Bdx::Command{
                static_cast<uint16_t>(source.mode), source.tickDelay, source.command, source.name, source.lastOutput,
                (source.flags & executeFirst) != 0, (source.flags & trackOutput) != 0,
                (source.flags & conditional) != 0, (source.flags & needRedstone) != 0};
        }
        positions.emplace(position, result.blocks.size());
        result.blocks.push_back(std::move(block));
    }
    for (const auto& [position, source] : commandRecords) {
        if (!positions.contains(Bdx::Position{position[0], position[1], position[2]}))
            invalid("BDX 命令方块位置缺少对应方块");
    }
    if (result.blocks.empty()) invalid("BDX 导出至少需要一个非空气方块");
    return result;
}

Litematic litematicFromIBuild(const IBuild& document) {
    Voxels values(document, true);
    values.build();
    Litematic result;
    result.rootName = "";
    Litematic::Region region;
    region.name = "Main";
    region.position = {0, 0, 0};
    region.signedSize = document.dimensions;
    for (const State& state : values.states) {
        Litematic::BlockState entry;
        entry.name = state.name;
        entry.properties = state.properties;
        region.palette.push_back(std::move(entry));
    }
    std::vector<BlockEntityNbt> entities = blockEntities(document, values);
    region.voxels = std::move(values.voxels);
    if (!entities.empty()) {
        const std::string tag = encodeLitematicTileEntities(entities);
        region.tags.emplace_back(tag.begin(), tag.end());
    }
    result.regions.push_back(std::move(region));
    return result;
}

}
