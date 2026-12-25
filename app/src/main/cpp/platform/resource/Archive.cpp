#include "Archive.h"
#include "core/Json.h"
#include "infinite_rust.h"
#include "platform/crypto/Crypto.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <zlib.h>

namespace infinite::resource {
namespace {

constexpr size_t bufferSize = 65536;

std::string lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return std::tolower(c); });
    return value;
}

class Reader {
public:
    explicit Reader(const std::filesystem::path& path)
        : file(path, std::ios::binary), size(std::filesystem::file_size(path)) {
        file.exceptions(std::ios::badbit | std::ios::failbit);
    }

    std::string at(uint64_t offset, size_t length) {
        if (offset > size || length > size - offset) throw Error("zip_truncated", "ZIP 文件不完整");
        file.seekg(static_cast<std::streamoff>(offset));
        std::string bytes(length, '\0');
        file.read(bytes.data(), static_cast<std::streamsize>(length));
        return bytes;
    }

    static bool readCallback(void* ctx, uint64_t offset, uint8_t* dst, size_t len) {
        Reader* self = static_cast<Reader*>(ctx);
        if (offset > self->size || len > self->size - offset) return false;
        self->file.seekg(static_cast<std::streamoff>(offset));
        self->file.read(reinterpret_cast<char*>(dst), static_cast<std::streamsize>(len));
        return static_cast<bool>(self->file);
    }

    std::ifstream file;
    uint64_t size;
};

struct Entry {
    std::string name;
    uint64_t offset;
    uint64_t compressed;
    uint64_t size;
    uint32_t crc;
    uint16_t method;
    bool directory;
};

bool conflictEntry(const Entry& entry) {
    const std::string name = lower(entry.name);
    return !entry.directory && !name.ends_with(".png") && !name.ends_with(".jpg") &&
        !name.ends_with(".jpeg") && !name.ends_with("manifest.json");
}

bool hasZipEocd(Reader& reader) {
    uint64_t offset = 0;
    IrError err{};
    return ir_zip_find_eocd(reader.size, &Reader::readCallback, &reader, &offset, &err);
}

std::vector<Entry> directory(Reader& reader) {
    struct Guard {
        IrZipDirectory raw{};
        ~Guard() { ir_zip_directory_free(&raw); }
    } guard;
    IrError err{};
    if (!ir_zip_parse_directory(reader.size, &Reader::readCallback, &reader, &guard.raw, &err))
        throw Error(err.code, err.message);
    std::vector<Entry> entries;
    entries.reserve(guard.raw.entries_len);
    for (size_t i = 0; i < guard.raw.entries_len; ++i) {
        const IrZipEntry& item = guard.raw.entries_ptr[i];
        std::string name(reinterpret_cast<const char*>(item.name.ptr), item.name.len);
        entries.push_back({std::move(name), item.offset, item.compressed, item.size, item.crc, item.method, item.is_directory});
    }
    return entries;
}

void inflateChunk(z_stream& stream, std::string& packed, int& result,
                  std::array<unsigned char, bufferSize>& decoded,
                  const std::function<void()>& checkpoint,
                  const std::function<void(const unsigned char*, size_t)>& write) {
    if (result == Z_STREAM_END) throw Error("zip_size", "ZIP 压缩数据含多余字节");
    stream.next_in = reinterpret_cast<Bytef*>(packed.data());
    stream.avail_in = static_cast<uInt>(packed.size());
    do {
        checkpoint();
        stream.next_out = decoded.data();
        stream.avail_out = static_cast<uInt>(decoded.size());
        result = inflate(&stream, Z_NO_FLUSH);
        if (result == Z_BUF_ERROR && !stream.avail_in) break;
        if (result != Z_OK && result != Z_STREAM_END) throw Error("zip_inflate", "ZIP 压缩数据损坏");
        write(decoded.data(), decoded.size() - stream.avail_out);
    } while (result != Z_STREAM_END && (stream.avail_in || !stream.avail_out));
    if (stream.avail_in) throw Error("zip_size", "ZIP 压缩数据含多余字节");
}

void extractEntry(Reader& reader, const Entry& entry, const std::filesystem::path& target,
    bool skip, const std::function<void()>& checkpoint) {
    const std::string header = reader.at(entry.offset, 30);
    const size_t nameSize = static_cast<size_t>(static_cast<unsigned char>(header[26])) |
        (static_cast<size_t>(static_cast<unsigned char>(header[27])) << 8);
    const std::string rawName = reader.at(entry.offset + 30, nameSize);
    uint64_t dataOffset = 0;
    IrError err{};
    if (!ir_zip_validate_local_header(reinterpret_cast<const uint8_t*>(header.data()),
            reinterpret_cast<const uint8_t*>(rawName.data()), rawName.size(),
            reinterpret_cast<const uint8_t*>(entry.name.data()), entry.name.size(),
            entry.method, entry.offset, entry.compressed, reader.size, &dataOffset, &err))
        throw Error(err.code, err.message);

    std::ofstream output;
    if (!skip) {
        std::filesystem::create_directories(entry.directory ? target : target.parent_path());
        if (!entry.directory) {
            output.exceptions(std::ios::badbit | std::ios::failbit);
            output.open(target, std::ios::binary | std::ios::trunc);
        }
    }
    std::array<unsigned char, bufferSize> decoded{};
    z_stream stream{};
    if (entry.method == 8 && inflateInit2(&stream, -MAX_WBITS) != Z_OK)
        throw Error("zip_inflate", "ZIP 解压初始化失败");
    struct StreamGuard {
        z_stream* value;
        bool deflate;
        ~StreamGuard() { if (deflate) inflateEnd(value); }
    } streamGuard{&stream, entry.method == 8};

    uint64_t unpacked = 0;
    uint64_t consumed = 0;
    uint32_t crc = crc32(0, nullptr, 0);
    const auto write = [&](const unsigned char* data, size_t count) {
        unpacked += count;
        if (unpacked > entry.size) throw Error("zip_size", "ZIP 条目解压尺寸不匹配");
        crc = crc32(crc, data, static_cast<uInt>(count));
        if (output.is_open()) output.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(count));
    };
    int result = Z_OK;
    while (consumed < entry.compressed) {
        checkpoint();
        std::string packed = reader.at(dataOffset + consumed,
            static_cast<size_t>(std::min<uint64_t>(bufferSize, entry.compressed - consumed)));
        consumed += packed.size();
        if (entry.method == 0) write(reinterpret_cast<const unsigned char*>(packed.data()), packed.size());
        else inflateChunk(stream, packed, result, decoded, checkpoint, write);
    }
    if ((entry.method == 8 && result != Z_STREAM_END) || unpacked != entry.size || crc != entry.crc)
        throw Error("zip_crc", "ZIP 条目尺寸或 CRC 校验失败 " + entry.name);
    if (output.is_open()) output.close();
}

}

void decodeArchive(const std::filesystem::path& source, const std::filesystem::path& destination,
    const std::string& key, const std::function<void()>& checkpoint) {
    Reader reader(source);
    const bool plain = hasZipEocd(reader);
    if (plain) {
        std::ofstream output(destination, std::ios::binary | std::ios::trunc);
        output.exceptions(std::ios::badbit | std::ios::failbit);
        for (uint64_t offset = 0; offset < reader.size;) {
            checkpoint();
            const std::string bytes = reader.at(offset, static_cast<size_t>(std::min<uint64_t>(bufferSize, reader.size - offset)));
            output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            offset += bytes.size();
        }
        output.close();
        return;
    }
    decodeEditionArchive(source, destination, key, checkpoint);
}

std::vector<std::string> extractArchive(const std::filesystem::path& source,
    const std::filesystem::path& destination, const std::function<void(size_t, size_t)>& progress) {
    Reader reader(source);
    const std::vector<Entry> entries = directory(reader);
    std::vector<std::string> conflicts;
    for (size_t index = 0; index < entries.size(); ++index) {
        const Entry& entry = entries[index];
        const std::string name = lower(entry.name);
        extractEntry(reader, entry, destination / entry.name, name == "manifest.json" || name == "pack_manifest.json",
            [&] { progress(index, entries.size()); });
        if (conflictEntry(entry)) conflicts.push_back(std::filesystem::path(entry.name).filename().string());
        progress(index + 1, entries.size());
    }
    return conflicts;
}

std::vector<std::string> archiveConflictNames(const std::filesystem::path& source) {
    Reader reader(source);
    std::vector<std::string> names;
    for (const Entry& entry : directory(reader)) {
        if (conflictEntry(entry)) names.push_back(std::filesystem::path(entry.name).filename().string());
    }
    return names;
}

void extractLibraryArchive(const std::filesystem::path& source, const std::filesystem::path& destination,
    const std::function<void()>& checkpoint) {
    Reader reader(source);
    std::vector<Entry> entries = directory(reader);
    static const std::set<std::string> assets{
        "animation_controllers", "animations", "attachables", "blocks", "blocks.json", "cameras",
        "client_biomes.json", "colormaps", "contents.json", "entity", "fogs", "font", "materials",
        "models", "music", "pack_icon.png", "particles", "render_controllers", "renderer", "shaders",
        "sounds", "sounds.json", "subpacks", "texts", "textures", "textures_list.json", "ui"
    };
    const auto isManifest = [](const std::string& name) { return lower(name) == "manifest.json" || lower(name) == "pack_manifest.json"; };
    const auto isAsset = [&](const std::string& name) { return assets.contains(lower(name.substr(0, name.find('/')))); };
    std::erase_if(entries, [](const Entry& entry) {
        return entry.name == ".DS_Store" || entry.name == "__MACOSX" || entry.name.starts_with("__MACOSX/");
    });
    std::string wrapper;
    const auto first = std::find_if(entries.begin(), entries.end(), [](const Entry& entry) { return !entry.directory; });
    if (first == entries.end()) throw Error("zip_format", "资源 ZIP 没有文件");
    const size_t slash = first->name.find('/');
    if (slash != std::string::npos) {
        const std::string prefix = first->name.substr(0, slash + 1);
        const bool wrapped = std::all_of(entries.begin(), entries.end(), [&](const Entry& entry) {
            return entry.directory || entry.name.starts_with(prefix);
        });
        const bool manifest = std::any_of(entries.begin(), entries.end(), [&](const Entry& entry) {
            return entry.name.starts_with(prefix) && isManifest(entry.name.substr(prefix.size()));
        });
        const bool resource = std::any_of(entries.begin(), entries.end(), [&](const Entry& entry) {
            return entry.name.starts_with(prefix) && isAsset(entry.name.substr(prefix.size()));
        });
        if (wrapped && (manifest || (!isAsset(first->name) && resource))) wrapper = prefix;
    }
    std::map<std::string, std::pair<std::string, bool>> paths;
    std::map<std::string, std::string> parents;
    std::vector<std::pair<const Entry*, std::string>> plan;
    bool recognized = false;
    for (const Entry& entry : entries) {
        if (!entry.name.starts_with(wrapper)) continue;
        std::string relative = entry.name.substr(wrapper.size());
        if (isManifest(relative)) relative = "manifest.json";
        const std::string top = relative.substr(0, relative.find('/'));
        if (lower(top) == ".infinitecz-library-content") throw Error("zip_path", "资源 ZIP 含有保留路径");
        if (!paths.emplace(lower(relative), std::pair(relative, entry.directory)).second)
            throw Error("zip_path", "资源 ZIP 含有重复路径");
        std::filesystem::path parent = std::filesystem::path(relative).parent_path();
        while (!parent.empty()) {
            const std::string name = parent.generic_string();
            const auto [found, inserted] = parents.emplace(lower(name), name);
            if (!inserted && found->second != name) throw Error("zip_path", "资源 ZIP 目录大小写冲突");
            parent = parent.parent_path();
        }
        recognized |= !entry.directory && (relative == "manifest.json" || isAsset(relative));
        if (entry.directory && relative == "manifest.json") throw Error("zip_path", "资源包 manifest 必须是文件");
        plan.emplace_back(&entry, std::move(relative));
    }
    for (const auto& [key, name] : parents) {
        const auto found = paths.find(key);
        if (found != paths.end() && (!found->second.second || found->second.first != name))
            throw Error("zip_path", "资源 ZIP 文件与目录路径冲突");
    }
    if (!recognized) throw Error("zip_format", "ZIP 内没有可识别的资源包文件");
    for (const auto& [entry, relative] : plan) {
        checkpoint();
        extractEntry(reader, *entry, destination / relative, false, checkpoint);
    }
}

std::string fileMd5(const std::filesystem::path& file) {
    Reader reader(file);
    crypto::DigestStream digest;
    if (!digest.start(crypto::Digest::Md5)) throw Error("md5_failed", "MD5 初始化失败");
    for (uint64_t offset = 0; offset < reader.size;) {
        const std::string bytes = reader.at(offset, static_cast<size_t>(std::min<uint64_t>(bufferSize, reader.size - offset)));
        if (!digest.update(bytes)) throw Error("md5_failed", "MD5 计算失败");
        offset += bytes.size();
    }
    std::string result;
    if (!digest.finish(result)) throw Error("md5_failed", "MD5 计算失败");
    return crypto::hex(result);
}

}
