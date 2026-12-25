#include "Schematic.h"
#include "BigEndianNbt.h"
#include "infinite_rust_formats.h"

namespace infinite::formats {
namespace {

constexpr const char* errorCode = "schematic_file";

std::string copyString(const IrBytes& value) {
    if (!value.ptr || value.len == 0) return {};
    return std::string(reinterpret_cast<const char*>(value.ptr), value.len);
}

SchematicTags copyTags(const IrBytes* ptr, size_t len) {
    SchematicTags result;
    result.reserve(len);
    for (size_t i = 0; i < len; ++i) {
        const IrBytes& item = ptr[i];
        result.emplace_back(item.ptr, item.ptr + item.len);
    }
    return result;
}

IrSlice sliceOf(const std::string& text) {
    return {reinterpret_cast<const uint8_t*>(text.data()), text.size()};
}

std::vector<IrSlice> sliceTags(const SchematicTags& tags) {
    std::vector<IrSlice> out;
    out.reserve(tags.size());
    for (const std::vector<uint8_t>& tag : tags) out.push_back({tag.data(), tag.size()});
    return out;
}

}

Schematic readSchematic(std::span<const uint8_t> source, SchematicLimits limits) {
    std::vector<uint8_t> expanded;
    if (nbt::isGzip(source)) {
        expanded = nbt::gzipTransform(source, limits.nbtBytes, false, errorCode);
        source = expanded;
    }
    struct Guard {
        IrSchematicDoc raw{};
        ~Guard() { ir_schematic_free(&raw); }
    } guard;
    IrError err{};
    if (!ir_schematic_parse(source.data(), source.size(), limits.voxels, limits.nbtBytes, &guard.raw, &err))
        throw Error(err.code, err.message);

    Schematic doc;
    doc.dimensions = {guard.raw.dimensions[0], guard.raw.dimensions[1], guard.raw.dimensions[2]};
    doc.offset = {guard.raw.offset[0], guard.raw.offset[1], guard.raw.offset[2]};
    doc.extraTags = copyTags(guard.raw.extra_tags_ptr, guard.raw.extra_tags_len);
    doc.envelopeTags = copyTags(guard.raw.envelope_tags_ptr, guard.raw.envelope_tags_len);

    if (guard.raw.layout == IR_SCHEM_MCEDIT) {
        MCEdit legacy;
        legacy.materials = copyString(guard.raw.materials);
        legacy.voxels.reserve(guard.raw.legacy_len);
        for (size_t i = 0; i < guard.raw.legacy_len; ++i)
            legacy.voxels.push_back({guard.raw.legacy_ptr[i].id, guard.raw.legacy_ptr[i].data});
        doc.blocks = std::move(legacy);
        return doc;
    }

    SpongeV2 sponge;
    if (guard.raw.layout == IR_SCHEM_SPONGE_V3) sponge.layout = SpongeV2::Layout::V3;
    else if (guard.raw.layout == IR_SCHEM_SPONGE_V3_ENVELOPE) sponge.layout = SpongeV2::Layout::V3Envelope;
    else if (guard.raw.layout == IR_SCHEM_SPONGE_INDEXED) sponge.layout = SpongeV2::Layout::IndexedBlocks;
    else sponge.layout = SpongeV2::Layout::V2;

    if (guard.raw.has_data_version) sponge.dataVersion = guard.raw.data_version;
    else sponge.dataVersion.reset();
    if (guard.raw.has_layout_version) sponge.layoutVersion = guard.raw.layout_version;
    else sponge.layoutVersion.reset();

    sponge.palette.reserve(guard.raw.palette_len);
    for (size_t i = 0; i < guard.raw.palette_len; ++i)
        sponge.palette.push_back(copyString(guard.raw.palette_ptr[i]));
    sponge.voxels.assign(guard.raw.voxels_ptr, guard.raw.voxels_ptr + guard.raw.voxels_len);
    sponge.blockTags = copyTags(guard.raw.block_tags_ptr, guard.raw.block_tags_len);
    if (guard.raw.indexed_block_data.ptr && guard.raw.indexed_block_data.len > 0) {
        sponge.indexedBlockData.assign(guard.raw.indexed_block_data.ptr,
            guard.raw.indexed_block_data.ptr + guard.raw.indexed_block_data.len);
    }
    if (guard.raw.has_indexed_sponge_offset) {
        sponge.indexedSpongeOffset = {guard.raw.indexed_sponge_offset[0],
            guard.raw.indexed_sponge_offset[1], guard.raw.indexed_sponge_offset[2]};
    }
    if (guard.raw.has_indexed_materials) sponge.indexedMaterials = copyString(guard.raw.indexed_materials);
    for (size_t axis = 0; axis < 3; ++axis) {
        if (guard.raw.has_we_offset[axis]) sponge.worldEditOffsets[axis] = guard.raw.we_offset[axis];
    }
    doc.blocks = std::move(sponge);
    return doc;
}

std::vector<uint8_t> writeSchematic(const Schematic& schematic, SchematicLimits limits) {
    IrSchematicDocView view{};
    for (size_t i = 0; i < 3; ++i) {
        view.dimensions[i] = schematic.dimensions[i];
        view.offset[i] = schematic.offset[i];
    }
    const std::vector<IrSlice> extraSlices = sliceTags(schematic.extraTags);
    const std::vector<IrSlice> envelopeSlices = sliceTags(schematic.envelopeTags);
    view.extra_tags_ptr = extraSlices.data();
    view.extra_tags_len = extraSlices.size();
    view.envelope_tags_ptr = envelopeSlices.data();
    view.envelope_tags_len = envelopeSlices.size();

    std::vector<IrLegacyVoxel> legacyVoxels;
    std::vector<IrSlice> paletteSlices;
    std::vector<IrSlice> blockTagSlices;

    if (const MCEdit* legacy = std::get_if<MCEdit>(&schematic.blocks)) {
        view.layout = IR_SCHEM_MCEDIT;
        view.materials = sliceOf(legacy->materials);
        legacyVoxels.reserve(legacy->voxels.size());
        for (const LegacyVoxel& v : legacy->voxels) legacyVoxels.push_back({v.id, v.data});
        view.legacy_ptr = legacyVoxels.data();
        view.legacy_len = legacyVoxels.size();
    } else {
        const SpongeV2& sponge = std::get<SpongeV2>(schematic.blocks);
        if (sponge.layout == SpongeV2::Layout::V3) view.layout = IR_SCHEM_SPONGE_V3;
        else if (sponge.layout == SpongeV2::Layout::V3Envelope) view.layout = IR_SCHEM_SPONGE_V3_ENVELOPE;
        else if (sponge.layout == SpongeV2::Layout::IndexedBlocks) view.layout = IR_SCHEM_SPONGE_INDEXED;
        else view.layout = IR_SCHEM_SPONGE_V2;
        view.has_data_version = sponge.dataVersion.has_value();
        if (sponge.dataVersion) view.data_version = *sponge.dataVersion;
        view.has_layout_version = sponge.layoutVersion.has_value();
        if (sponge.layoutVersion) view.layout_version = *sponge.layoutVersion;
        paletteSlices.reserve(sponge.palette.size());
        for (const std::string& p : sponge.palette) paletteSlices.push_back(sliceOf(p));
        view.palette_ptr = paletteSlices.data();
        view.palette_len = paletteSlices.size();
        view.voxels_ptr = sponge.voxels.data();
        view.voxels_len = sponge.voxels.size();
        blockTagSlices = sliceTags(sponge.blockTags);
        view.block_tags_ptr = blockTagSlices.data();
        view.block_tags_len = blockTagSlices.size();
        view.indexed_block_data = {sponge.indexedBlockData.data(), sponge.indexedBlockData.size()};
        view.has_indexed_sponge_offset = sponge.indexedSpongeOffset.has_value();
        if (sponge.indexedSpongeOffset) {
            for (size_t i = 0; i < 3; ++i) view.indexed_sponge_offset[i] = (*sponge.indexedSpongeOffset)[i];
        }
        view.has_indexed_materials = sponge.indexedMaterials.has_value();
        if (sponge.indexedMaterials) view.indexed_materials = sliceOf(*sponge.indexedMaterials);
        for (size_t i = 0; i < 3; ++i) {
            view.has_we_offset[i] = sponge.worldEditOffsets[i].has_value();
            if (sponge.worldEditOffsets[i]) view.we_offset[i] = *sponge.worldEditOffsets[i];
        }
    }

    IrBytes nbt{};
    IrError err{};
    if (!ir_schematic_write(&view, limits.voxels, limits.nbtBytes, &nbt, &err))
        throw Error(err.code, err.message);
    struct Guard {
        IrBytes bytes;
        ~Guard() { ir_bytes_free(bytes); }
    } guard{nbt};
    return nbt::gzipTransform(std::span<const uint8_t>(nbt.ptr, nbt.len),
                              std::vector<uint8_t>().max_size(), true, errorCode);
}

}
