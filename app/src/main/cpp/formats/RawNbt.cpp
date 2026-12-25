#include "RawNbt.h"
#include "infinite_rust_formats.h"

#include <cassert>
#include <cstdlib>
#include <vector>

namespace infinite::formats {
namespace {

IrSlice toSlice(std::string_view text) {
    return {reinterpret_cast<const uint8_t*>(text.data()), text.size()};
}

std::string takeBytes(IrBytes bytes) {
    std::string out;
    if (bytes.ptr != nullptr && bytes.len > 0) {
        out.assign(reinterpret_cast<const char*>(bytes.ptr), bytes.len);
    }
    ir_bytes_free(bytes);
    return out;
}

std::vector<IrBlockEntityNbtView> toEntityViews(std::span<const BlockEntityNbt> entities) {
    std::vector<IrBlockEntityNbtView> views;
    views.reserve(entities.size());
    for (const BlockEntityNbt& entity : entities) {
        IrBlockEntityNbtView view{};
        view.position[0] = entity.position[0];
        view.position[1] = entity.position[1];
        view.position[2] = entity.position[2];
        view.identifier = toSlice(entity.identifier);
        view.entity_json = toSlice(entity.entityJson);
        view.has_command = entity.command.has_value();
        if (entity.command) {
            view.command.mode = entity.command->mode;
            view.command.flags = entity.command->flags;
            view.command.tick_delay = entity.command->tickDelay;
            view.command.command = toSlice(entity.command->command);
            view.command.last_output = toSlice(entity.command->lastOutput);
            view.command.name = toSlice(entity.command->name);
            view.command.filtered_name = toSlice(entity.command->filteredName);
        }
        views.push_back(view);
    }
    return views;
}

} // namespace

std::string encodeBedrockBlockEntityNbt(const cJSON& entityJson) {
    char* printed = cJSON_PrintUnformatted(&entityJson);
    if (printed == nullptr) throw Error("world_export_nbt", "序列化方块实体 JSON 失败");
    const std::string text(printed);
    std::free(printed);
    IrBytes out{};
    IrError err{};
    if (!ir_raw_nbt_encode_bedrock(reinterpret_cast<const uint8_t*>(text.data()), text.size(), &out, &err)) {
        throw Error(err.code, err.message);
    }
    return takeBytes(out);
}

std::string encodeSpongeBlockEntities(std::span<const BlockEntityNbt> entities) {
    assert(!entities.empty());
    const std::vector<IrBlockEntityNbtView> views = toEntityViews(entities);
    IrBytes out{};
    IrError err{};
    if (!ir_raw_nbt_encode_sponge(views.data(), views.size(), &out, &err)) {
        throw Error(err.code, err.message);
    }
    return takeBytes(out);
}

std::string encodeLitematicTileEntities(std::span<const BlockEntityNbt> entities) {
    assert(!entities.empty());
    const std::vector<IrBlockEntityNbtView> views = toEntityViews(entities);
    IrBytes out{};
    IrError err{};
    if (!ir_raw_nbt_encode_litematic(views.data(), views.size(), &out, &err)) {
        throw Error(err.code, err.message);
    }
    return takeBytes(out);
}

} // namespace infinite::formats
