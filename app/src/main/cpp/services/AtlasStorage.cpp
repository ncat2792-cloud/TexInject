#include "Atlas.h"
#include "infinite_rust_storage.h"

#include <array>
#include <cstdint>
#include <vector>
#include <zlib.h>

namespace infinite::atlas {
namespace {

namespace fs = std::filesystem;
constexpr size_t maximumDecompressedBytes = 256U * 1024U * 1024U;
constexpr size_t chunkSize = 65536;

[[noreturn]] void corrupt() {
    throw Error("atlas_history_invalid", "探险图志地形文件损坏");
}

std::vector<uint8_t> decompressGzip(const fs::path& path) {
    gzFile file = gzopen(path.c_str(), "rb");
    if (!file) throw Error("atlas_read", "无法读取探险图志");
    struct Guard {
        gzFile handle;
        ~Guard() { gzclose(handle); }
    } guard{file};
    std::vector<uint8_t> bytes;
    std::array<uint8_t, chunkSize> buffer{};
    for (;;) {
        const int read = gzread(file, buffer.data(), static_cast<unsigned>(buffer.size()));
        if (read < 0) corrupt();
        if (read == 0) break;
        const size_t count = static_cast<size_t>(read);
        if (count > maximumDecompressedBytes - bytes.size()) corrupt();
        bytes.insert(bytes.end(), buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(count));
    }
    int code = Z_OK;
    gzerror(file, &code);
    if (code != Z_OK || !gzeof(file) || gzdirect(file)) corrupt();
    return bytes;
}

void writeGzip(const fs::path& path, const uint8_t* data, size_t len) {
    gzFile file = gzopen(path.c_str(), "wb");
    if (!file) throw Error("atlas_write", "无法写入探险图志临时文件");
    struct Guard {
        gzFile handle;
        ~Guard() { if (handle) gzclose(handle); }
    } guard{file};
    size_t offset = 0;
    while (offset < len) {
        const unsigned piece = static_cast<unsigned>(std::min<size_t>(chunkSize, len - offset));
        if (gzwrite(file, data + offset, piece) != static_cast<int>(piece))
            throw Error("atlas_write", "写入探险图志失败");
        offset += piece;
    }
    const int status = gzclose(file);
    guard.handle = nullptr;
    if (status != Z_OK) throw Error("atlas_write", "保存探险图志失败");
}

}

History readHistory(const fs::path& path) {
    History history;
    if (!fs::exists(path)) return history;
    const std::vector<uint8_t> raw = decompressGzip(path);
    struct Guard {
        IrAtlasHistory parsed{};
        ~Guard() { ir_atlas_history_free(&parsed); }
    } guard;
    IrError err{};
    if (!ir_atlas_parse_history(raw.data(), raw.size(), &guard.parsed, &err))
        throw Error(err.code, err.message);
    for (size_t i = 0; i < guard.parsed.layers_len; ++i) {
        const IrAtlasLayer& src = guard.parsed.layers_ptr[i];
        Layer& layer = history[src.id];
        layer.ticks = src.ticks;
        for (size_t t = 0; t < src.tiles_len; ++t) {
            const IrAtlasTile& tile = src.tiles_ptr[t];
            const Point key{tile.x, tile.z};
            layer.tiles.emplace(key, Tile{tile.y, tile.object, tile.flags, static_cast<Terrain>(tile.material), tile.seen});
            layer.order.push_back(key);
        }
        for (size_t s = 0; s < src.steps_len; ++s) {
            const IrAtlasStep& step = src.steps_ptr[s];
            const Point key{step.x, step.z};
            layer.steps.emplace(key, step.y);
            layer.walk.push_back(key);
        }
        for (size_t d = 0; d < src.details_len; ++d) {
            const IrAtlasDetail& detail = src.details_ptr[d];
            const Point key{detail.x, detail.z};
            Quarters quarters;
            for (size_t q = 0; q < 4; ++q) {
                quarters[q] = Detail{detail.ys[q], static_cast<Terrain>(detail.materials[q])};
            }
            layer.details.emplace(key, quarters);
            layer.detailOrder.push_back(key);
        }
    }
    return history;
}

void writeHistory(const fs::path& path, const History& history) {
    std::vector<std::vector<IrAtlasTile>> tileStorage;
    std::vector<std::vector<IrAtlasStep>> stepStorage;
    std::vector<std::vector<IrAtlasDetail>> detailStorage;
    std::vector<IrAtlasLayerView> layers;
    tileStorage.reserve(history.size());
    stepStorage.reserve(history.size());
    detailStorage.reserve(history.size());
    layers.reserve(history.size());
    for (const auto& [id, layer] : history) {
        auto& tiles = tileStorage.emplace_back();
        tiles.reserve(layer.order.size());
        for (Point key : layer.order) {
            const Tile& t = layer.tiles.at(key);
            tiles.push_back({key.x, key.z, t.y, t.object, t.flags, static_cast<uint8_t>(t.material), t.seen});
        }
        auto& steps = stepStorage.emplace_back();
        steps.reserve(layer.walk.size());
        for (Point key : layer.walk) steps.push_back({key.x, key.z, layer.steps.at(key)});
        auto& details = detailStorage.emplace_back();
        details.reserve(layer.detailOrder.size());
        for (Point key : layer.detailOrder) {
            const Quarters& quarters = layer.details.at(key);
            IrAtlasDetail item{key.x, key.z, {}, {}};
            for (size_t q = 0; q < 4; ++q) {
                item.ys[q] = quarters[q].y;
                item.materials[q] = static_cast<uint8_t>(quarters[q].material);
            }
            details.push_back(item);
        }
        layers.push_back({id, layer.ticks, tiles.data(), tiles.size(),
            steps.data(), steps.size(), details.data(), details.size()});
    }
    const IrAtlasHistoryView view{layers.data(), layers.size()};
    IrBytes encoded{};
    IrError err{};
    if (!ir_atlas_write_history(&view, &encoded, &err)) throw Error(err.code, err.message);
    struct BytesGuard {
        IrBytes bytes;
        ~BytesGuard() { ir_bytes_free(bytes); }
    } bytesGuard{encoded};

    fs::create_directories(path.parent_path());
    fs::path temporary = path;
    temporary += ".tmp";
    writeGzip(temporary, encoded.ptr, encoded.len);
    fs::rename(temporary, path);
}

}
