#include "BuildingExecutionStore.h"
#include "core/Json.h"
#include "infinite_rust_storage.h"
#include "platform/crypto/Crypto.h"

#include <cassert>
#include <cerrno>
#include <fcntl.h>
#include <string>
#include <unistd.h>

namespace infinite {
namespace {
constexpr size_t digestBytes = 32;
constexpr size_t minimumBytes = 20 + digestBytes;
constexpr uint64_t maximumCheckpointBytes = 2ULL * 1024ULL * 1024ULL * 1024ULL;
[[maybe_unused]] constexpr uint32_t maximumBlocksPerSecond = 200000;

class Descriptor {
public:
    explicit Descriptor(int value) : value(value) {}
    ~Descriptor() { if (value >= 0) close(value); }
    Descriptor(const Descriptor&) = delete;
    Descriptor& operator=(const Descriptor&) = delete;
    int get() const { return value; }
    void closeNow() {
        const int result = close(value);
        value = -1;
        if (result != 0) throw Error("building_checkpoint_io", "无法关闭建筑施工断点文件");
    }
private:
    int value;
};

class TemporaryFile {
public:
    explicit TemporaryFile(std::filesystem::path path) : path(std::move(path)) {}
    ~TemporaryFile() {
        if (committed) return;
        std::error_code ignored;
        std::filesystem::remove(path, ignored);
    }
    void commit() { committed = true; }
private:
    std::filesystem::path path;
    bool committed = false;
};

void writeAll(int descriptor, const uint8_t* data, size_t size) {
    size_t offset = 0;
    while (offset < size) {
        const ssize_t written = write(descriptor, data + offset, size - offset);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) throw Error("building_checkpoint_io", "无法写入建筑施工断点");
        offset += static_cast<size_t>(written);
    }
}

ssize_t readRaw(int descriptor, void* output, size_t size) {
    for (;;) {
        const ssize_t count = read(descriptor, output, size);
        if (count < 0 && errno == EINTR) continue;
        if (count < 0) throw Error("building_checkpoint_io", "无法读取建筑施工断点");
        return count;
    }
}

void readExact(int descriptor, uint8_t* output, size_t size) {
    size_t offset = 0;
    while (offset < size) {
        const ssize_t count = readRaw(descriptor, output + offset, size - offset);
        if (count == 0) throw Error("building_checkpoint_invalid", "建筑施工断点被截断");
        offset += static_cast<size_t>(count);
    }
}

std::optional<std::vector<uint8_t>> readAuthenticatedPayload(const std::filesystem::path& path) {
    std::error_code statusError;
    const std::filesystem::file_status status = std::filesystem::symlink_status(path, statusError);
    if (statusError) {
        if (statusError == std::errc::no_such_file_or_directory) return std::nullopt;
        throw Error("building_checkpoint_io", "无法检查建筑施工断点");
    }
    if (!std::filesystem::exists(status)) return std::nullopt;
    std::error_code sizeError;
    const uint64_t size = std::filesystem::file_size(path, sizeError);
    if (sizeError) throw Error("building_checkpoint_io", "无法读取建筑施工断点大小");
    if (size < minimumBytes || size > maximumCheckpointBytes)
        throw Error("building_checkpoint_invalid", "建筑施工断点文件大小无效");
    Descriptor descriptor(open(path.c_str(), O_RDONLY | O_CLOEXEC));
    if (descriptor.get() < 0) throw Error("building_checkpoint_io", "无法打开建筑施工断点");
    const size_t payloadLen = static_cast<size_t>(size - digestBytes);
    std::vector<uint8_t> payload(payloadLen);
    readExact(descriptor.get(), payload.data(), payload.size());
    std::string expected(digestBytes, '\0');
    readExact(descriptor.get(), reinterpret_cast<uint8_t*>(expected.data()), expected.size());
    char trailing = 0;
    if (readRaw(descriptor.get(), &trailing, 1) != 0)
        throw Error("building_checkpoint_invalid", "建筑施工断点包含尾随数据");
    const std::string actual = crypto::sha256(
        std::string_view(reinterpret_cast<const char*>(payload.data()), payload.size()));
    if (!crypto::constantTimeEqual(actual, expected))
        throw Error("building_checkpoint_invalid", "建筑施工断点校验失败");
    return payload;
}

void writeAuthenticatedPayload(const std::filesystem::path& path, const uint8_t* data, size_t len) {
    const std::filesystem::path parent = path.parent_path();
    assert(!parent.empty());
    std::error_code directoryError;
    std::filesystem::create_directories(parent, directoryError);
    if (directoryError) throw Error("building_checkpoint_io", "无法创建施工断点目录");
    std::filesystem::path temporary = path;
    temporary += ".tmp-" + crypto::hex(crypto::random(8));
    TemporaryFile cleanup(temporary);
    Descriptor descriptor(open(temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600));
    if (descriptor.get() < 0) throw Error("building_checkpoint_io", "无法创建建筑施工断点");
    writeAll(descriptor.get(), data, len);
    const std::string checksum = crypto::sha256(std::string_view(reinterpret_cast<const char*>(data), len));
    assert(checksum.size() == digestBytes);
    writeAll(descriptor.get(), reinterpret_cast<const uint8_t*>(checksum.data()), checksum.size());
    if (fsync(descriptor.get()) != 0) throw Error("building_checkpoint_io", "无法同步建筑施工断点");
    descriptor.closeNow();
    std::error_code renameError;
    std::filesystem::rename(temporary, path, renameError);
    if (renameError) throw Error("building_checkpoint_io", "无法发布建筑施工断点");
    cleanup.commit();
}

std::string copyBytes(const IrBytes& value) {
    if (!value.ptr || value.len == 0) return {};
    return std::string(reinterpret_cast<const char*>(value.ptr), value.len);
}

}

std::optional<BuildingCommands::Checkpoint> BuildingExecutionStore::load() const {
    const std::optional<std::vector<uint8_t>> payload = readAuthenticatedPayload(path);
    if (!payload) return std::nullopt;
    struct Guard {
        IrExecCheckpoint raw{};
        ~Guard() { ir_exec_checkpoint_free(&raw); }
    } guard;
    IrError err{};
    if (!ir_exec_parse_checkpoint(payload->data(), payload->size(), &guard.raw, &err))
        throw Error(err.code, err.message);
    auto commands = std::make_shared<std::vector<std::string>>();
    commands->reserve(guard.raw.commands_len);
    for (size_t i = 0; i < guard.raw.commands_len; ++i)
        commands->push_back(copyBytes(guard.raw.commands_ptr[i]));
    return BuildingCommands::Checkpoint{
        static_cast<size_t>(guard.raw.confirmed), guard.raw.blocks_per_second, std::move(commands)};
}

void BuildingExecutionStore::save(const BuildingCommands::Checkpoint& checkpoint) const {
    assert(checkpoint.commands && !checkpoint.commands->empty());
    assert(checkpoint.confirmed < checkpoint.commands->size());
    assert(checkpoint.blocksPerSecond >= 1 && checkpoint.blocksPerSecond <= maximumBlocksPerSecond);
    std::vector<IrSlice> slices;
    slices.reserve(checkpoint.commands->size());
    for (const std::string& cmd : *checkpoint.commands)
        slices.push_back({reinterpret_cast<const uint8_t*>(cmd.data()), cmd.size()});
    IrBytes encoded{};
    IrError err{};
    if (!ir_exec_write_checkpoint(
            checkpoint.blocksPerSecond, checkpoint.confirmed, slices.data(), slices.size(), &encoded, &err))
        throw Error(err.code, err.message);
    struct Guard {
        IrBytes bytes;
        ~Guard() { ir_bytes_free(bytes); }
    } guard{encoded};
    writeAuthenticatedPayload(path, encoded.ptr, encoded.len);
}

void BuildingExecutionStore::remove() const {
    std::error_code error;
    std::filesystem::remove(path, error);
    if (error) throw Error("building_checkpoint_io", "无法删除建筑施工断点");
}

std::optional<BuildingUndoRecord> BuildingUndoStore::load() const {
    const std::optional<std::vector<uint8_t>> payload = readAuthenticatedPayload(path);
    if (!payload) return std::nullopt;
    struct Guard {
        IrExecUndo raw{};
        ~Guard() { ir_exec_undo_free(&raw); }
    } guard;
    IrError err{};
    if (!ir_exec_parse_undo(payload->data(), payload->size(), &guard.raw, &err))
        throw Error(err.code, err.message);
    std::vector<std::string> commands;
    commands.reserve(guard.raw.commands_len);
    for (size_t i = 0; i < guard.raw.commands_len; ++i)
        commands.push_back(copyBytes(guard.raw.commands_ptr[i]));
    return BuildingUndoRecord{copyBytes(guard.raw.world_id), std::move(commands)};
}

void BuildingUndoStore::save(const BuildingUndoRecord& record) const {
    assert(!record.worldId.empty() && record.worldId.size() <= 1024 && !record.commands.empty());
    std::vector<IrSlice> slices;
    slices.reserve(record.commands.size());
    for (const std::string& cmd : record.commands)
        slices.push_back({reinterpret_cast<const uint8_t*>(cmd.data()), cmd.size()});
    const IrSlice world{reinterpret_cast<const uint8_t*>(record.worldId.data()), record.worldId.size()};
    IrBytes encoded{};
    IrError err{};
    if (!ir_exec_write_undo(world, slices.data(), slices.size(), &encoded, &err))
        throw Error(err.code, err.message);
    struct Guard {
        IrBytes bytes;
        ~Guard() { ir_bytes_free(bytes); }
    } guard{encoded};
    writeAuthenticatedPayload(path, encoded.ptr, encoded.len);
}

void BuildingUndoStore::remove() const {
    std::error_code error;
    std::filesystem::remove(path, error);
    if (error) throw Error("building_checkpoint_io", "无法删除建筑施工撤销");
}

}
