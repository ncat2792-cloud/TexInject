#include "Litematic.h"
#include "BigEndianNbt.h"
#include "infinite_rust_formats.h"

namespace infinite::formats {
namespace {

constexpr const char* errorCode = "litematic_file";

std::string copyString(const IrBytes& value) {
    if (!value.ptr || value.len == 0) return {};
    return std::string(reinterpret_cast<const char*>(value.ptr), value.len);
}

Litematic::Tags copyTags(const IrBytes* ptr, size_t len) {
    Litematic::Tags result;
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

IrSlice sliceOf(const std::vector<uint8_t>& bytes) {
    return {bytes.data(), bytes.size()};
}

}

Litematic readLitematic(std::span<const uint8_t> source, LitematicLimits limits) {
    std::vector<uint8_t> expanded;
    if (nbt::isGzip(source)) {
        expanded = nbt::gzipTransform(source, limits.nbtBytes, false, errorCode);
        source = expanded;
    }
    struct Guard {
        IrLitematicDoc raw{};
        ~Guard() { ir_litematic_free(&raw); }
    } guard;
    IrError err{};
    if (!ir_litematic_parse(source.data(), source.size(), limits.voxels, limits.nbtBytes, &guard.raw, &err))
        throw Error(err.code, err.message);

    Litematic doc;
    doc.rootName = copyString(guard.raw.root_name);
    doc.tags = copyTags(guard.raw.tags_ptr, guard.raw.tags_len);
    doc.regions.reserve(guard.raw.regions_len);
    for (size_t i = 0; i < guard.raw.regions_len; ++i) {
        const IrLitematicRegion& src = guard.raw.regions_ptr[i];
        Litematic::Region region;
        region.name = copyString(src.name);
        region.position = {src.position[0], src.position[1], src.position[2]};
        region.signedSize = {src.signed_size[0], src.signed_size[1], src.signed_size[2]};
        region.palette.reserve(src.palette_len);
        for (size_t j = 0; j < src.palette_len; ++j) {
            const IrLitematicState& st = src.palette_ptr[j];
            Litematic::BlockState state{copyString(st.name), {}};
            state.properties.reserve(st.props_len);
            for (size_t k = 0; k < st.props_len; ++k)
                state.properties.emplace_back(copyString(st.props_ptr[k].key), copyString(st.props_ptr[k].value));
            region.palette.push_back(std::move(state));
        }
        region.voxels.assign(src.voxels_ptr, src.voxels_ptr + src.voxels_len);
        region.tags = copyTags(src.tags_ptr, src.tags_len);
        doc.regions.push_back(std::move(region));
    }
    return doc;
}

std::vector<uint8_t> writeLitematic(const Litematic& document, LitematicLimits limits) {
    std::vector<IrSlice> rootTags;
    rootTags.reserve(document.tags.size());
    for (const std::vector<uint8_t>& tag : document.tags) rootTags.push_back(sliceOf(tag));

    size_t totalProps = 0;
    size_t totalStates = 0;
    size_t totalRegTags = 0;
    for (const Litematic::Region& reg : document.regions) {
        totalStates += reg.palette.size();
        totalRegTags += reg.tags.size();
        for (const Litematic::BlockState& st : reg.palette) totalProps += st.properties.size();
    }
    std::vector<IrLitematicPropView> allProps;
    allProps.reserve(totalProps);
    std::vector<IrLitematicStateView> allStates;
    allStates.reserve(totalStates);
    std::vector<IrSlice> allRegTags;
    allRegTags.reserve(totalRegTags);
    std::vector<IrLitematicRegionView> regions;
    regions.reserve(document.regions.size());

    for (const Litematic::Region& reg : document.regions) {
        const size_t stateOffset = allStates.size();
        for (const Litematic::BlockState& st : reg.palette) {
            const size_t propOffset = allProps.size();
            for (const std::pair<std::string, std::string>& kv : st.properties)
                allProps.push_back({sliceOf(kv.first), sliceOf(kv.second)});
            allStates.push_back({
                sliceOf(st.name),
                st.properties.empty() ? nullptr : allProps.data() + propOffset,
                st.properties.size(),
            });
        }
        const size_t tagOffset = allRegTags.size();
        for (const std::vector<uint8_t>& tag : reg.tags) allRegTags.push_back(sliceOf(tag));
        regions.push_back({
            sliceOf(reg.name),
            {reg.position[0], reg.position[1], reg.position[2]},
            {reg.signedSize[0], reg.signedSize[1], reg.signedSize[2]},
            reg.palette.empty() ? nullptr : allStates.data() + stateOffset,
            reg.palette.size(),
            reg.voxels.data(),
            reg.voxels.size(),
            reg.tags.empty() ? nullptr : allRegTags.data() + tagOffset,
            reg.tags.size(),
        });
    }

    const IrLitematicDocView view{
        sliceOf(document.rootName),
        rootTags.data(), rootTags.size(),
        regions.data(), regions.size(),
    };
    IrBytes nbt{};
    IrError err{};
    if (!ir_litematic_write(&view, limits.voxels, limits.nbtBytes, &nbt, &err))
        throw Error(err.code, err.message);
    struct Guard {
        IrBytes bytes;
        ~Guard() { ir_bytes_free(bytes); }
    } guard{nbt};
    return nbt::gzipTransform(std::span<const uint8_t>(nbt.ptr, nbt.len),
                              std::vector<uint8_t>().max_size(), true, errorCode);
}

}
