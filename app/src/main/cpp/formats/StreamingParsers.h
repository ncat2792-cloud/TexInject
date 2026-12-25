#pragma once

#include "building/ChunkedBlueprint.h"
#include "formats/Bdx.h"
#include "formats/StreamIo.h"
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace infinite::formats {

inline constexpr uint64_t streamingMaxVoxels = 1000000000ULL;

std::shared_ptr<const building::ChunkedBlueprint> streamReadBuildingFile(
    const std::filesystem::path& filePath,
    std::string_view extension,
    std::string displayName,
    const std::filesystem::path& spoolPath,
    const building::BlockMapper& mapper,
    const Bdx::RuntimeLookup& runtime = {});

std::shared_ptr<const building::ChunkedBlueprint> streamReadBuildingBytes(
    std::span<const uint8_t> bytes,
    std::string_view extension,
    std::string displayName,
    const std::filesystem::path& spoolPath,
    const building::BlockMapper& mapper,
    const Bdx::RuntimeLookup& runtime = {});

namespace detail {

std::shared_ptr<const building::ChunkedBlueprint> parseSchematicStream(
    ByteReader& rawSource,
    bool isGzipped,
    std::string extension,
    std::string displayName,
    const std::filesystem::path& spoolPath,
    const building::BlockMapper& mapper);

std::shared_ptr<const building::ChunkedBlueprint> parseLitematicStream(
    ByteReader& rawSource,
    bool isGzipped,
    std::string displayName,
    const std::filesystem::path& spoolPath,
    const building::BlockMapper& mapper);

std::shared_ptr<const building::ChunkedBlueprint> parseBdxStream(
    ByteReader& rawSource,
    std::string displayName,
    const std::filesystem::path& spoolPath,
    const building::BlockMapper& mapper,
    const Bdx::RuntimeLookup& runtime);

std::shared_ptr<const building::ChunkedBlueprint> parseIBuildStream(
    ByteReader& source,
    std::string format,
    std::string displayName,
    const std::filesystem::path& spoolPath,
    const building::BlockMapper& mapper);

std::shared_ptr<const building::ChunkedBlueprint> parseInfinityStream(
    ByteReader& rawSource,
    uint64_t totalFileBytes,
    std::string displayName,
    const std::filesystem::path& spoolPath,
    const building::BlockMapper& mapper);

} // namespace detail
}
