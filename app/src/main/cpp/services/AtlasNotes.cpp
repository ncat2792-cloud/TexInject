#include "Atlas.h"
#include "infinite_rust_storage.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <fstream>

namespace infinite::atlas {
namespace {

constexpr std::string_view magic = "MATM";
constexpr std::string_view clueMagic = "MACL";
constexpr std::string_view iconMagic = "MATI";
constexpr uint64_t revisionLimit = (1ULL << 53) - 1;
constexpr size_t uuidBytes = 36;
constexpr size_t nameLimit = 40;
constexpr size_t iconBytes = 24;
constexpr size_t checksumBytes = 4;
constexpr size_t versionBytes = 8;
constexpr size_t wordBytes = 4;
constexpr size_t headerBytes = 20;
constexpr size_t markerBytes = uuidBytes + versionBytes + 4 * wordBytes + 3 + 4 * nameLimit + iconBytes;
constexpr size_t maximumBytes = headerBytes + markerBytes * markerLimit + checksumBytes;
constexpr size_t clueHeader = clueMagic.size() + 2 * wordBytes;
constexpr size_t clueRecordBytes = 5 * wordBytes;
constexpr size_t clueFileLimit = clueHeader + clueLimit * clueRecordBytes + checksumBytes;
constexpr size_t iconLimit = 128;
constexpr size_t iconSide = 16;
constexpr uint32_t alphaMask = 0xff000000;
using Pixels = std::array<uint32_t, iconSide * iconSide>;
constexpr size_t iconFileLimit = headerBytes + iconLimit * sizeof(Pixels) + checksumBytes;

constexpr std::string_view icons[] = {
    "flag", "home", "camp", "mine", "danger", "star", "castle", "watchtower", "windmill",
    "workshop", "warehouse", "town_hall", "farm", "greenhouse", "stable", "livestock_barn",
    "mob_farm", "villager_trading", "bridge", "dock", "lighthouse", "nether_portal", "nether_hub",
    "minecart_station", "spawn", "player_shop", "post_office", "library", "inn", "event_hall",
    "enchanting", "brewing", "arena", "treehouse", "mushroom_house", "underwater_base"
};

[[noreturn]] void invalid(std::string_view format = magic) {
    if (format == clueMagic) throw Error("atlas_clue_invalid", "探险图志地图线索格式错误");
    if (format == iconMagic) throw Error("atlas_icon_invalid", "探险图志图徽格式错误");
    throw Error("atlas_marker_invalid", "探险图志标记格式错误");
}

IrSlice sliceOf(std::string_view text) {
    return {reinterpret_cast<const uint8_t*>(text.data()), text.size()};
}

std::string copyBytes(const IrBytes& value) {
    if (!value.ptr || value.len == 0) return {};
    return std::string(reinterpret_cast<const char*>(value.ptr), value.len);
}

bool validId(std::string_view id) {
    constexpr std::string_view variants = "89ab";
    constexpr std::string_view hex = "0123456789abcdef";
    if (id.size() != uuidBytes || id[14] != '4' || variants.find(id[19]) == variants.npos) return false;
    for (size_t i = 0; i < id.size(); ++i) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (id[i] != '-') return false;
        } else if (hex.find(id[i]) == hex.npos) return false;
    }
    return true;
}

bool validIcon(std::string_view key) {
    constexpr std::string_view prefix = "custom-";
    if (!key.starts_with(prefix)) return std::find(std::begin(icons), std::end(icons), key) != std::end(icons);
    key.remove_prefix(prefix.size());
    if (key.empty() || key.front() == '0') return false;
    int index;
    const char* end = key.data() + key.size();
    const std::from_chars_result result = std::from_chars(key.data(), end, index);
    return result.ec == std::errc{} && result.ptr == end && index > 0 && index <= static_cast<int>(iconLimit);
}

bool validName(std::string_view text) {
    if (!validUtf8(text)) return false;
    size_t count = 0;
    bool ink = false;
    for (size_t i = 0; i < text.size();) {
        const unsigned char byte = text[i];
        if (byte < 0x20 || byte == 0x7f) return false;
        size_t length = 1;
        if (byte >= 0xf0) length = 4;
        else if (byte >= 0xe0) length = 3;
        else if (byte >= 0xc0) length = 2;
        const std::string_view ch = text.substr(i, length);
        if (byte == 0xc2 && static_cast<unsigned char>(ch[1]) < 0xa0) return false;
        if (ch == "\u2028" || ch == "\u2029") return false;
        const bool space = ch == " " || ch == "\u00a0" || ch == "\u1680" || (ch >= "\u2000" && ch <= "\u200a") ||
            ch == "\u202f" || ch == "\u205f" || ch == "\u3000";
        if (!space) ink = true;
        i += length;
        ++count;
    }
    return ink && count <= nameLimit;
}

void validate(const Marker& note, int dimension) {
    if (!validId(note.id) || !validName(note.name) || !validIcon(note.icon)) invalid();
    if (note.x < -worldLimit || note.x > worldLimit || note.z < -worldLimit || note.z > worldLimit) invalid();
    if (note.y < -heightLimit || note.y >= heightLimit) invalid();
    if (dimension == 0 && note.layer == surface) return;
    if (dimension == 2 && note.layer == endIslands) return;
    constexpr int32_t bands = heightLimit / bandHeight;
    if (dimension == 1 && (note.layer == netherRoof || (note.layer >= -bands && note.layer < bands))) return;
    invalid();
}

int32_t coordinate(const cJSON& request, const char* name) {
    const int64_t n = integerField(&request, name);
    if (n < INT32_MIN || n > INT32_MAX) invalid();
    return static_cast<int32_t>(n);
}

std::string readRawFile(const std::filesystem::path& path, size_t limit, std::string_view format) {
    const uintmax_t length = std::filesystem::file_size(path);
    if (length > limit) invalid(format);
    std::string bytes(static_cast<size_t>(length), '\0');
    std::ifstream file(path, std::ios::binary);
    if (!file.read(bytes.data(), static_cast<std::streamsize>(bytes.size())))
        throw Error("atlas_read", "读取图志文件失败");
    return bytes;
}

void saveAtomic(const std::filesystem::path& path, const uint8_t* data, size_t len) {
    std::filesystem::create_directories(path.parent_path());
    std::filesystem::path temporary = path;
    temporary += ".tmp";
    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    output.exceptions(std::ios::badbit | std::ios::failbit);
    output.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(len));
    output.close();
    std::filesystem::rename(temporary, path);
}

struct Gallery {
    uint64_t revision = 0;
    std::vector<Pixels> images;
};

void checkInk(const Pixels& image) {
    if (std::all_of(image.begin(), image.end(), [](uint32_t pixel) { return pixel == 0; }))
        throw Error("blank_icon", "图标不能为空");
}

uint32_t argb(uint32_t value) {
    return (value & alphaMask) == 0 ? 0 : value;
}

Gallery readGallery(const std::filesystem::path& path) {
    Gallery gallery;
    if (!std::filesystem::exists(path)) return gallery;
    const std::string bytes = readRawFile(path, iconFileLimit, iconMagic);
    struct Guard {
        IrAtlasIcons raw{};
        ~Guard() { ir_atlas_icons_free(&raw); }
    } guard;
    IrError err{};
    if (!ir_atlas_parse_icons(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size(), &guard.raw, &err))
        throw Error(err.code, err.message);
    gallery.revision = guard.raw.revision;
    gallery.images.resize(guard.raw.image_count);
    for (size_t i = 0; i < guard.raw.image_count; ++i) {
        const uint32_t* base = guard.raw.pixels_ptr + i * (iconSide * iconSide);
        std::copy_n(base, iconSide * iconSide, gallery.images[i].begin());
    }
    return gallery;
}

Json iconResult(size_t index, uint64_t revision) {
    Json result = object();
    setString(result.get(), "key", "custom-" + std::to_string(index + 1));
    cJSON_AddNumberToObject(result.get(), "revision", revision);
    return result;
}

}

std::vector<Clue> readClues(const std::filesystem::path& path) {
    if (!std::filesystem::exists(path)) return {};
    const std::string bytes = readRawFile(path, clueFileLimit, clueMagic);
    struct Guard {
        IrAtlasClues raw{};
        ~Guard() { ir_atlas_clues_free(&raw); }
    } guard;
    IrError err{};
    if (!ir_atlas_parse_clues(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size(), &guard.raw, &err))
        throw Error(err.code, err.message);
    std::vector<Clue> result;
    result.reserve(guard.raw.clues_len);
    for (size_t i = 0; i < guard.raw.clues_len; ++i) {
        const IrAtlasClue& c = guard.raw.clues_ptr[i];
        result.push_back({c.x, c.z, c.dimension, c.radius, c.kind});
    }
    return result;
}

void writeClues(const std::filesystem::path& path, const std::vector<Clue>& clues) {
    std::vector<IrAtlasClue> wire;
    wire.reserve(clues.size());
    for (const Clue& c : clues) wire.push_back({c.x, c.z, c.dimension, c.radius, c.kind});
    IrBytes encoded{};
    IrError err{};
    if (!ir_atlas_write_clues(wire.data(), wire.size(), &encoded, &err))
        throw Error(err.code, err.message);
    struct Guard {
        IrBytes bytes;
        ~Guard() { ir_bytes_free(bytes); }
    } guard{encoded};
    saveAtomic(path, encoded.ptr, encoded.len);
}

Json iconLibrary(const std::filesystem::path& path) {
    const Gallery gallery = readGallery(path);
    Json result = object();
    cJSON_AddNumberToObject(result.get(), "revision", gallery.revision);
    cJSON* builtins = cJSON_AddArrayToObject(result.get(), "builtins");
    for (std::string_view name : icons) cJSON_AddItemToArray(builtins, cJSON_CreateString(name.data()));
    cJSON* custom = cJSON_AddArrayToObject(result.get(), "custom");
    for (const Pixels& image : gallery.images) {
        cJSON* row = cJSON_CreateArray();
        cJSON_AddItemToArray(custom, row);
        for (uint32_t pixel : image) cJSON_AddItemToArray(row, cJSON_CreateNumber(static_cast<int32_t>(pixel)));
    }
    return result;
}

Json saveIcon(const std::filesystem::path& path, const cJSON& input) {
    const cJSON* array = cJSON_GetObjectItemCaseSensitive(&input, "pixels");
    Pixels pixels;
    if (!cJSON_IsArray(array) || cJSON_GetArraySize(array) != static_cast<int>(pixels.size())) invalid();
    size_t i = 0;
    for (const cJSON* item = array->child; item; item = item->next) {
        if (!cJSON_IsNumber(item)) invalid();
        const double value = item->valuedouble;
        if (value < INT32_MIN || value > INT32_MAX || std::trunc(value) != value) invalid();
        pixels[i++] = argb(static_cast<int32_t>(value));
    }
    checkInk(pixels);
    const Gallery gallery = readGallery(path);
    const auto found = std::find(gallery.images.begin(), gallery.images.end(), pixels);
    if (found != gallery.images.end()) return iconResult(found - gallery.images.begin(), gallery.revision);
    if (gallery.images.size() == iconLimit) throw Error("icon_full", "自定义图标已满");
    if (gallery.revision == revisionLimit) throw Error("icon_revision", "图标版本号已用尽");
    std::vector<uint32_t> flat;
    flat.reserve((gallery.images.size() + 1) * pixels.size());
    for (const Pixels& image : gallery.images) flat.insert(flat.end(), image.begin(), image.end());
    flat.insert(flat.end(), pixels.begin(), pixels.end());
    IrBytes encoded{};
    IrError err{};
    if (!ir_atlas_write_icons(gallery.revision + 1, flat.data(), gallery.images.size() + 1, &encoded, &err))
        throw Error(err.code, err.message);
    struct Guard {
        IrBytes bytes;
        ~Guard() { ir_bytes_free(bytes); }
    } guard{encoded};
    saveAtomic(path, encoded.ptr, encoded.len);
    return iconResult(gallery.images.size(), gallery.revision + 1);
}

Notes readNotes(const std::filesystem::path& path, int dimension) {
    Notes result;
    if (!std::filesystem::exists(path)) return result;
    const std::string bytes = readRawFile(path, maximumBytes, magic);
    struct Guard {
        IrAtlasNotes raw{};
        ~Guard() { ir_atlas_notes_free(&raw); }
    } guard;
    IrError err{};
    if (!ir_atlas_parse_notes(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size(), dimension, &guard.raw, &err))
        throw Error(err.code, err.message);
    result.revision = guard.raw.revision;
    result.markers.reserve(guard.raw.markers_len);
    for (size_t i = 0; i < guard.raw.markers_len; ++i) {
        const IrAtlasMarker& m = guard.raw.markers_ptr[i];
        result.markers.push_back({copyBytes(m.id), copyBytes(m.name), copyBytes(m.icon), m.version, m.x, m.y, m.z, m.layer});
    }
    return result;
}

void writeNotes(const std::filesystem::path& path, const Notes& notes) {
    std::vector<IrAtlasMarkerView> wire;
    wire.reserve(notes.markers.size());
    for (const Marker& m : notes.markers) {
        wire.push_back({sliceOf(m.id), sliceOf(m.name), sliceOf(m.icon), m.version, m.x, m.y, m.z, m.layer});
    }
    const IrAtlasNotesView view{notes.revision, wire.data(), wire.size()};
    IrBytes encoded{};
    IrError err{};
    if (!ir_atlas_write_notes(&view, &encoded, &err)) throw Error(err.code, err.message);
    struct Guard {
        IrBytes bytes;
        ~Guard() { ir_bytes_free(bytes); }
    } guard{encoded};
    saveAtomic(path, encoded.ptr, encoded.len);
}

void editNote(Notes& notes, const std::string& action, const cJSON& input, int dimension, int32_t layer) {
    const std::string id = stringField(&input, "id");
    const uint64_t version = integerField(&input, "version");
    const auto found = std::find_if(notes.markers.begin(), notes.markers.end(),
        [&id](const Marker& note) { return note.id == id; });
    const bool create = action == "add";
    if (create && notes.markers.size() == markerLimit) throw Error("marker_full", "图志标记已满");
    if (notes.revision == revisionLimit) throw Error("marker_revision", "标记版本号已用尽");
    if (create && (found != notes.markers.end() || version != 0)) throw Error("marker_conflict", "标记已存在");
    if (!create && (found == notes.markers.end() || found->version != version)) throw Error("marker_conflict", "标记已变更");
    if ((!create && found->layer != layer) || coordinate(input, "layer") != layer)
        throw Error("atlas_read_only", "仅可编辑所在图层的标记");
    if (action == "delete") {
        notes.markers.erase(found);
    } else {
        Marker next{id, stringField(&input, "name"), stringField(&input, "icon"), notes.revision + 1,
            coordinate(input, "x"), coordinate(input, "y"), coordinate(input, "z"), layer};
        validate(next, dimension);
        if (create) notes.markers.push_back(std::move(next));
        else *found = std::move(next);
    }
    ++notes.revision;
}

}
