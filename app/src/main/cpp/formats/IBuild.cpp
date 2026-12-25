#include "IBuild.h"
#include "core/Json.h"
#include "infinite_rust_formats.h"

namespace infinite::formats {
namespace {

std::string copyBytes(const IrBytes& value) {
    if (!value.ptr || value.len == 0) return {};
    return std::string(reinterpret_cast<const char*>(value.ptr), value.len);
}

IrSlice sliceOf(const std::string& text) {
    return {reinterpret_cast<const uint8_t*>(text.data()), text.size()};
}

}

IBuild readIBuild(std::span<const uint8_t> source) {
    struct Guard {
        IrIBuild raw{};
        ~Guard() { ir_ibuild_free(&raw); }
    } guard;
    IrError err{};
    if (!ir_ibuild_parse(source.data(), source.size(), &guard.raw, &err))
        throw Error(err.code, err.message);

    IBuild doc;
    doc.dimensions = {guard.raw.dimensions[0], guard.raw.dimensions[1], guard.raw.dimensions[2]};
    doc.sourceOrigin = {guard.raw.source_origin[0], guard.raw.source_origin[1], guard.raw.source_origin[2]};
    doc.name = copyBytes(guard.raw.name);
    doc.palette.reserve(guard.raw.palette_len);
    for (size_t i = 0; i < guard.raw.palette_len; ++i)
        doc.palette.push_back(copyBytes(guard.raw.palette_ptr[i]));
    doc.rawBlocks.reserve(guard.raw.raw_len);
    for (size_t i = 0; i < guard.raw.raw_len; ++i) {
        const IrIBuildRawBlock& src = guard.raw.raw_ptr[i];
        doc.rawBlocks.push_back({
            {src.position[0], src.position[1], src.position[2]},
            src.aux,
            src.legacy_id,
            copyBytes(src.identifier),
            copyBytes(src.state_json),
            copyBytes(src.entity_json),
        });
    }
    doc.commandBlocks.reserve(guard.raw.commands_len);
    for (size_t i = 0; i < guard.raw.commands_len; ++i) {
        const IrIBuildCommandBlock& src = guard.raw.commands_ptr[i];
        doc.commandBlocks.push_back({
            {src.position[0], src.position[1], src.position[2]},
            src.mode,
            src.flags,
            src.tick_delay,
            copyBytes(src.command),
            copyBytes(src.last_output),
            copyBytes(src.name),
            copyBytes(src.filtered_name),
        });
    }
    doc.indices.assign(guard.raw.indices_ptr, guard.raw.indices_ptr + guard.raw.indices_len);
    return doc;
}

std::vector<uint8_t> writeIBuild(const IBuild& building) {
    std::vector<IrSlice> palette;
    palette.reserve(building.palette.size());
    for (const std::string& entry : building.palette) palette.push_back(sliceOf(entry));

    std::vector<IrIBuildRawBlockView> rawBlocks;
    rawBlocks.reserve(building.rawBlocks.size());
    for (const IBuild::RawBlock& block : building.rawBlocks) {
        rawBlocks.push_back({
            {block.position[0], block.position[1], block.position[2]},
            block.aux,
            block.legacyId,
            sliceOf(block.identifier),
            sliceOf(block.stateJson),
            sliceOf(block.entityJson),
        });
    }

    std::vector<IrIBuildCommandBlockView> commands;
    commands.reserve(building.commandBlocks.size());
    for (const IBuild::CommandBlock& cmd : building.commandBlocks) {
        commands.push_back({
            {cmd.position[0], cmd.position[1], cmd.position[2]},
            cmd.mode,
            cmd.flags,
            cmd.tickDelay,
            sliceOf(cmd.command),
            sliceOf(cmd.lastOutput),
            sliceOf(cmd.name),
            sliceOf(cmd.filteredName),
        });
    }

    const IrIBuildView view{
        {building.dimensions[0], building.dimensions[1], building.dimensions[2]},
        {building.sourceOrigin[0], building.sourceOrigin[1], building.sourceOrigin[2]},
        sliceOf(building.name),
        palette.data(), palette.size(),
        rawBlocks.data(), rawBlocks.size(),
        commands.data(), commands.size(),
        building.indices.data(), building.indices.size(),
    };
    IrBytes encoded{};
    IrError err{};
    if (!ir_ibuild_write(&view, &encoded, &err))
        throw Error(err.code, err.message);
    struct Guard {
        IrBytes bytes;
        ~Guard() { ir_bytes_free(bytes); }
    } guard{encoded};
    return std::vector<uint8_t>(encoded.ptr, encoded.ptr + encoded.len);
}

}
