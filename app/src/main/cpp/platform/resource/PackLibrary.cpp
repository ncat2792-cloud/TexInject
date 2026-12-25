#include "PackLibrary.h"
#include "Archive.h"
#include "platform/crypto/Crypto.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <set>
#include <sys/file.h>
#include <fcntl.h>
#include <unistd.h>

namespace infinite::resource {
namespace {

namespace fs = std::filesystem;
constexpr char stateName[] = ".pack-library.json";
constexpr char receiptName[] = ".infinitecz-library-content";

LibraryPack mainPack() {
    return {"main", "主资源包", "pack_eea6797995f72d296d5c6f280b77921c", mainPackUuid, "", {1, 0, 0}};
}

std::string readText(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    input.exceptions(std::ios::badbit);
    if (!input) throw Error("library_io", "无法读取资源包文件 " + path.string());
    return {std::istreambuf_iterator<char>(input), {}};
}

void writeText(const fs::path& path, const std::string& text) {
    std::ofstream output;
    output.exceptions(std::ios::badbit | std::ios::failbit);
    output.open(path, std::ios::binary | std::ios::trunc);
    output.write(text.data(), text.size());
    output.close();
}

std::string uuid(std::string bytes, bool named = false) {
    bytes[6] = static_cast<char>((static_cast<unsigned char>(bytes[6]) & 15) | (named ? 0x30 : 0x40));
    bytes[8] = static_cast<char>((static_cast<unsigned char>(bytes[8]) & 63) | 0x80);
    auto hex = crypto::hex(bytes);
    return hex.substr(0, 8) + "-" + hex.substr(8, 4) + "-" + hex.substr(12, 4) + "-" + hex.substr(16, 4) + "-" + hex.substr(20);
}

std::string namedUuid(const std::string& text) {
    std::string bytes;
    try {
        bytes = crypto::digest(crypto::Digest::Md5, text);
    } catch (const Error&) {
        throw Error("library_digest", "资源包目录标识计算失败");
    }
    return uuid(std::move(bytes), true);
}

std::string directoryName(const std::string& digest) {
    return "pack_" + namedUuid("Infinitecz library directory " + digest);
}

std::string canonicalUuid(std::string value) {
    if (value.size() != 36) throw Error("library_format", "资源包 UUID 无效");
    for (size_t index = 0; index < value.size(); ++index) {
        if (index == 8 || index == 13 || index == 18 || index == 23) {
            if (value[index] != '-') throw Error("library_format", "资源包 UUID 无效");
        } else {
            auto& character = value[index];
            if (character >= 'A' && character <= 'F') character += 'a' - 'A';
            if (!((character >= '0' && character <= '9') || (character >= 'a' && character <= 'f')))
                throw Error("library_format", "资源包 UUID 无效");
        }
    }
    return value;
}

std::array<int, 3> version(const cJSON* value) {
    if (!cJSON_IsArray(value) || cJSON_GetArraySize(value) != 3) throw Error("library_format", "资源包版本必须是三个整数");
    std::array<int, 3> result{};
    for (int index = 0; index < 3; ++index) {
        const auto* item = cJSON_GetArrayItem(value, index);
        if (!cJSON_IsNumber(item) || item->valuedouble < 0 || item->valuedouble > std::numeric_limits<int>::max() ||
            item->valuedouble != item->valueint) throw Error("library_format", "资源包版本无效");
        result[index] = item->valueint;
    }
    return result;
}

void extraIdentity(const std::string& identity) {
    if (identity == mainPackUuid || identity == mainPackModuleUuid)
        throw Error("library_identity", "此资源包的 UUID 与主资源包冲突");
}

LibraryPack manifest(const fs::path& file) {
    if (!fs::is_regular_file(fs::symlink_status(file)) || fs::file_size(file) > 256 * 1024)
        throw Error("library_manifest", "资源包 manifest 无效");
    auto json = parse(readText(file));
    const auto format = integerField(json.get(), "format_version");
    if (format != 1 && format != 2) throw Error("library_manifest", "资源包 manifest 格式版本无效");
    const auto* header = cJSON_GetObjectItemCaseSensitive(json.get(), "header");
    LibraryPack result;
    result.uuid = canonicalUuid(stringField(header, "uuid"));
    result.name = stringField(header, "name");
    result.version = version(cJSON_GetObjectItemCaseSensitive(header, "version"));
    extraIdentity(result.uuid);
    const auto* modules = cJSON_GetObjectItemCaseSensitive(json.get(), "modules");
    if (!cJSON_IsArray(modules) || !modules->child) throw Error("library_manifest", "资源包 manifest 缺少模块");
    std::set<std::string> identities{result.uuid};
    for (const auto* module = modules->child; module; module = module->next) {
        if (stringField(module, "type") != "resources") throw Error("library_manifest", "资源包包含非资源模块");
        auto identity = canonicalUuid(stringField(module, "uuid"));
        extraIdentity(identity);
        if (!identities.insert(identity).second) throw Error("library_manifest", "资源包模块 UUID 重复");
        version(cJSON_GetObjectItemCaseSensitive(module, "version"));
    }
    return result;
}

Json packJson(const LibraryPack& pack) {
    auto json = object();
    setString(json.get(), "id", pack.id);
    if (pack.id != "main") {
        setString(json.get(), "name", pack.name);
        setString(json.get(), "directory", pack.directory);
        setString(json.get(), "uuid", pack.uuid);
        setString(json.get(), "sha256", pack.sha256);
        cJSON_AddItemToObject(json.get(), "version", cJSON_CreateIntArray(pack.version.data(), 3));
    }
    return json;
}

LibraryPack readPack(const cJSON* json) {
    const auto id = stringField(json, "id");
    if (id == "main") return mainPack();
    LibraryPack pack;
    pack.id = canonicalUuid(id);
    pack.uuid = canonicalUuid(stringField(json, "uuid"));
    extraIdentity(pack.uuid);
    pack.name = stringField(json, "name");
    pack.sha256 = stringField(json, "sha256");
    if (pack.sha256.size() != 64 || pack.sha256.find_first_not_of("0123456789abcdef") != std::string::npos)
        throw Error("library_format", "资源包内容指纹无效");
    pack.directory = stringField(json, "directory");
    if (pack.directory != directoryName(pack.sha256)) throw Error("library_format", "资源包目录标识无效");
    pack.version = version(cJSON_GetObjectItemCaseSensitive(json, "version"));
    return pack;
}

std::vector<LibraryPack> readPacks(const cJSON* json) {
    if (!cJSON_IsArray(json)) throw Error("library_format", "资源包列表必须为数组");
    std::vector<LibraryPack> packs;
    std::set<std::string> ids, uuids, directories;
    for (const auto* row = json->child; row; row = row->next) {
        auto pack = readPack(row);
        if (!ids.insert(pack.id).second || !uuids.insert(pack.uuid).second || !directories.insert(pack.directory).second)
            throw Error("library_format", "资源包列表包含重复项");
        packs.push_back(std::move(pack));
    }
    return packs;
}

std::string fileDigest(const fs::path& path, const std::function<void()>& checkpoint) {
    std::ifstream input(path, std::ios::binary);
    input.exceptions(std::ios::badbit);
    if (!input) throw Error("library_io", "无法读取资源包内容");
    crypto::DigestStream digest;
    if (!digest.start(crypto::Digest::Sha256)) throw Error("library_digest", "SHA-256 初始化失败");
    std::array<char, 65536> buffer{};
    while (input) {
        checkpoint();
        input.read(buffer.data(), buffer.size());
        if (!digest.update({buffer.data(), static_cast<size_t>(input.gcount())})) throw Error("library_digest", "SHA-256 计算失败");
    }
    std::string result;
    if (!digest.finish(result)) throw Error("library_digest", "SHA-256 计算失败");
    return result;
}

std::string treeDigest(const fs::path& root, const std::function<void()>& checkpoint) {
    // Java's sortedMap compares UTF-16 code units, including supplementary filename characters.
    std::map<std::u16string, std::pair<std::string, std::string>> files;
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
        if (!entry.is_regular_file()) continue;
        const auto relative = entry.path().lexically_relative(root);
        files.emplace(relative.generic_u16string(), std::pair(relative.generic_string(), fileDigest(entry.path(), checkpoint)));
    }
    std::string fingerprints;
    for (const auto& [key, value] : files) {
        fingerprints += value.first;
        fingerprints += '\0';
        fingerprints += value.second;
    }
    return crypto::hex(crypto::sha256(fingerprints));
}

void generatedManifest(const fs::path& target, const std::string& digest) {
    auto json = object();
    cJSON_AddNumberToObject(json.get(), "format_version", 2);
    auto* header = cJSON_AddObjectToObject(json.get(), "header");
    setString(header, "name", "Infinitecz " + digest.substr(0, 8));
    setString(header, "description", "Infinitecz resource pack");
    setString(header, "uuid", namedUuid("Infinitecz resource pack " + digest));
    const int parts[] = {1, 0, 0}, engine[] = {1, 18, 0};
    cJSON_AddItemToObject(header, "version", cJSON_CreateIntArray(parts, 3));
    cJSON_AddItemToObject(header, "min_engine_version", cJSON_CreateIntArray(engine, 3));
    auto* modules = cJSON_AddArrayToObject(json.get(), "modules");
    auto module = object();
    setString(module.get(), "type", "resources");
    setString(module.get(), "uuid", namedUuid("Infinitecz resource module " + digest));
    cJSON_AddItemToObject(module.get(), "version", cJSON_CreateIntArray(parts, 3));
    cJSON_AddItemToArray(modules, module.release());
    writeText(target, encode(json.get()));
}

class UpdateLock {
public:
    explicit UpdateLock(const fs::path& path) : descriptor(open(path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600)) {
        if (descriptor < 0) throw Error("library_io", "无法打开资源包库更新锁");
        if (flock(descriptor, LOCK_EX | LOCK_NB) != 0) {
            close(descriptor);
            throw Error("library_busy", "另一进程正在更新资源包库");
        }
    }
    ~UpdateLock() { close(descriptor); }
private:
    int descriptor;
};

class TemporaryDirectory {
public:
    explicit TemporaryDirectory(fs::path path) : path(std::move(path)) { fs::create_directories(this->path); }
    ~TemporaryDirectory() { std::error_code error; fs::remove_all(path, error); }
    fs::path path;
};

}

PackLibrary::PackLibrary(fs::path data)
    : data(std::move(data)), root(this->data / "infinitecz_resources"), work(this->data / ".infinitecz-pack-library") {
    const fs::path legacyRoot = this->data / "netease_client_packs";
    std::error_code ec;
    if (!fs::exists(root / stateName, ec) && fs::is_regular_file(legacyRoot / stateName, ec)) {
        fs::create_directories(root, ec);
        for (const fs::directory_entry& entry : fs::directory_iterator(legacyRoot, ec)) {
            const std::string name = entry.path().filename().string();
            if (name != stateName && !name.starts_with("pack_")) continue;
            const fs::path target = root / name;
            if (!fs::exists(target, ec)) fs::rename(entry.path(), target, ec);
        }
    }
}

Json PackLibrary::beginImport() {
    std::lock_guard lock(importState);
    auto result = object();
    const auto ticket = std::to_string(++nextImport);
    imports.insert(ticket);
    setString(result.get(), "ticket", ticket);
    return result;
}

void PackLibrary::checkImport(const std::string& ticket) const {
    publishImport(ticket, [] {});
}

void PackLibrary::publishImport(const std::string& ticket, const std::function<void()>& publish) const {
    std::lock_guard lock(importState);
    if (!imports.contains(ticket)) throw Error("library_cancelled", "资源包导入已取消");
    publish();
}

void PackLibrary::cancelImport(const std::string& ticket) {
    std::lock_guard lock(importState);
    imports.erase(ticket);
}

Json LibrarySelection::merge(const cJSON* global) const {
    if (!cJSON_IsArray(global)) throw Error("resource_selection", "游戏全局资源列表必须为数组");
    auto merged = Json(cJSON_CreateArray(), cJSON_Delete);
    for (const auto& pack : enabled) {
        auto row = object();
        setString(row.get(), "pack_id", pack.uuid);
        cJSON_AddItemToObject(row.get(), "version", cJSON_CreateIntArray(pack.version.data(), 3));
        cJSON_AddItemToArray(merged.get(), row.release());
    }
    for (const auto* item = global->child; item; item = item->next) {
        const auto* id = cJSON_GetObjectItemCaseSensitive(item, "pack_id");
        if (cJSON_IsString(id) && std::any_of(managed.begin(), managed.end(),
            [&](const auto& pack) { return pack.uuid == id->valuestring; })) continue;
        cJSON_AddItemToArray(merged.get(), cJSON_Duplicate(item, true));
    }
    return merged;
}

fs::path PackLibrary::path(const LibraryPack& pack) const {
    return pack.id == "main" ? data / "infinitecz_resources/active" : root / pack.directory;
}

PackLibrary::Catalog PackLibrary::read() const {
    if (!fs::exists(root / stateName)) return {"", {mainPack()}, {mainPack()}};
    auto json = parse(readText(root / stateName));
    if (integerField(json.get(), "format") != 1) throw Error("library_format", "资源包库格式版本无效");
    Catalog catalog{canonicalUuid(stringField(json.get(), "revision")),
        readPacks(cJSON_GetObjectItemCaseSensitive(json.get(), "packs")),
        readPacks(cJSON_GetObjectItemCaseSensitive(json.get(), "enabled"))};
    if (catalog.packs.size() > 32 || std::none_of(catalog.packs.begin(), catalog.packs.end(),
        [](const auto& pack) { return pack.id == "main"; })) throw Error("library_format", "资源包库缺少主包或数量无效");
    for (const auto& saved : catalog.enabled) {
        if (std::none_of(catalog.packs.begin(), catalog.packs.end(),
            [&](const auto& pack) { return pack.id == saved.id && pack.uuid == saved.uuid; }))
            throw Error("library_format", "已应用资源包缺少库记录");
    }
    return catalog;
}

void PackLibrary::requireSnapshot(const LibraryPack& pack) const {
    if (pack.id == "main") return;
    const auto directory = path(pack);
    if (!fs::is_directory(fs::symlink_status(directory)) ||
        !fs::is_regular_file(fs::symlink_status(directory / receiptName)) ||
        readText(directory / receiptName) != pack.sha256) throw Error("library_snapshot", "资源包内容记录无效 " + pack.name);
    const auto identity = manifest(directory / "manifest.json");
    if (identity.uuid != pack.uuid || identity.version != pack.version)
        throw Error("library_snapshot", "资源包身份已改变 " + pack.name);
}

Json PackLibrary::list() const {
    const auto catalog = read();
    auto result = object();
    setString(result.get(), "revision", catalog.revision);
    auto* rows = cJSON_AddArrayToObject(result.get(), "rows");
    auto append = [&](const LibraryPack& pack, bool enabled, bool pending) {
        auto row = packJson(pack);
        if (pack.id == "main") {
            setString(row.get(), "name", pack.name);
            setString(row.get(), "uuid", pack.uuid);
            cJSON_AddItemToObject(row.get(), "version", cJSON_CreateIntArray(pack.version.data(), 3));
        }
        cJSON_AddBoolToObject(row.get(), "enabled", enabled);
        cJSON_AddBoolToObject(row.get(), "main", pack.id == "main");
        cJSON_AddBoolToObject(row.get(), "pendingUpdate", pending);
        cJSON_AddItemToArray(rows, row.release());
    };
    for (const auto& saved : catalog.enabled) {
        const auto current = std::find_if(catalog.packs.begin(), catalog.packs.end(), [&](const auto& pack) { return pack.id == saved.id; });
        append(*current, true, current->directory != saved.directory);
    }
    for (const auto& pack : catalog.packs) {
        if (std::none_of(catalog.enabled.begin(), catalog.enabled.end(), [&](const auto& saved) { return pack.id == saved.id; }))
            append(pack, false, false);
    }
    return result;
}

Json PackLibrary::scriptSnapshot() const {
    auto catalog = list();
    auto result = object();
    cJSON_AddBoolToObject(result.get(), "ready", true);
    auto* packs = cJSON_AddArrayToObject(result.get(), "packs");
    const auto* rows = cJSON_GetObjectItemCaseSensitive(catalog.get(), "rows");
    for (const auto* pack = rows->child; pack; pack = pack->next) {
        auto row = object();
        for (const auto* field : {"name", "uuid", "enabled", "main", "version"})
            cJSON_AddItemToObject(row.get(), field, cJSON_Duplicate(cJSON_GetObjectItemCaseSensitive(pack, field), true));
        cJSON_AddItemToArray(packs, row.release());
    }
    return result;
}

LibrarySelection PackLibrary::selection() const {
    const auto catalog = read();
    LibrarySelection result{catalog.enabled, catalog.packs};
    for (const auto& pack : result.enabled) requireSnapshot(pack);
    return result;
}

void PackLibrary::requireCurrent(const Catalog& catalog, const cJSON* arguments) const {
    if (stringField(arguments, "revision") != catalog.revision) throw Error("library_changed", "资源包库已更改，请重新打开管理页");
}

std::string PackLibrary::write(const Catalog& catalog) const {
    fs::create_directories(root);
    auto json = object();
    cJSON_AddNumberToObject(json.get(), "format", 1);
    const auto revision = uuid(crypto::random(16));
    setString(json.get(), "revision", revision);
    auto append = [&](const char* key, const std::vector<LibraryPack>& packs) {
        auto* rows = cJSON_AddArrayToObject(json.get(), key);
        for (const auto& pack : packs) cJSON_AddItemToArray(rows, packJson(pack).release());
    };
    append("packs", catalog.packs);
    append("enabled", catalog.enabled);
    const fs::path temporary = root / (".pack-library-" + revision + ".tmp");
    struct TempFileGuard {
        fs::path path;
        bool armed = true;
        ~TempFileGuard() {
            if (!armed) return;
            std::error_code ignored;
            fs::remove(path, ignored);
        }
    } guard{temporary};
    writeText(temporary, encode(json.get()));
    const int descriptor = open(temporary.c_str(), O_RDONLY | O_CLOEXEC);
    if (descriptor < 0) throw Error("library_io", "无法同步资源包库配置");
    const int synced = fsync(descriptor);
    close(descriptor);
    if (synced != 0) throw Error("library_io", "资源包库配置同步失败");
    fs::rename(temporary, root / stateName);
    guard.armed = false;
    return revision;
}

Json PackLibrary::importArchive(const fs::path& source, const cJSON* arguments,
    const Publish& publish, const std::function<void()>& checkpoint) {
    std::lock_guard lock(operation);
    fs::create_directories(work);
    UpdateLock update(work / "update.lock");
    auto catalog = read();
    requireCurrent(catalog, arguments);
    const auto updateId = optionalString(arguments, "updateId");
    const auto explicitPack = std::find_if(catalog.packs.begin(), catalog.packs.end(), [&](const auto& pack) { return pack.id == updateId; });
    if (!updateId.empty() && (explicitPack == catalog.packs.end() || explicitPack->id == "main"))
        throw Error("library_identity", "请选择要更新的附加资源包");
    TemporaryDirectory scratch(work / ("incoming-" + uuid(crypto::random(16))));
    const auto packed = scratch.path / "source.zip";
    {
        std::ifstream input(source, std::ios::binary);
        input.exceptions(std::ios::badbit);
        if (!input) throw Error("library_io", "无法打开所选资源包");
        std::ofstream output;
        output.exceptions(std::ios::badbit | std::ios::failbit);
        output.open(packed, std::ios::binary | std::ios::trunc);
        std::array<char, 128 * 1024> buffer{};
        while (input) {
            checkpoint();
            input.read(buffer.data(), buffer.size());
            output.write(buffer.data(), input.gcount());
        }
        output.close();
    }
    const auto extracted = scratch.path / "pack";
    fs::create_directory(extracted);
    extractLibraryArchive(packed, extracted, checkpoint);
    const auto manifestPath = extracted / "manifest.json";
    const bool supplied = fs::exists(manifestPath);
    if (!supplied) {
        if (!updateId.empty()) {
            requireSnapshot(*explicitPack);
            fs::copy_file(path(*explicitPack) / "manifest.json", manifestPath);
        } else generatedManifest(manifestPath, treeDigest(extracted, checkpoint));
    }
    auto imported = manifest(manifestPath);
    imported.sha256 = treeDigest(extracted, checkpoint);
    imported.directory = directoryName(imported.sha256);
    if (!updateId.empty() && imported.uuid != explicitPack->uuid) throw Error("library_identity", "更新包的 UUID 与所选资源包不同");
    const auto duplicate = std::find_if(catalog.packs.begin(), catalog.packs.end(), [&](const auto& pack) { return pack.sha256 == imported.sha256; });
    auto result = object();
    if (duplicate != catalog.packs.end()) {
        setString(result.get(), "status", "duplicate");
        setString(result.get(), "name", duplicate->name);
        return result;
    }
    const auto previous = std::find_if(catalog.packs.begin(), catalog.packs.end(), [&](const auto& pack) { return pack.uuid == imported.uuid; });
    imported.id = previous == catalog.packs.end() ? uuid(crypto::random(16)) : previous->id;
    if (!supplied && previous != catalog.packs.end()) imported.name = previous->name;
    else if (!supplied || imported.name.empty()) {
        auto displayName = optionalString(arguments, "displayName");
        if (displayName.empty()) displayName = source.filename().string();
        imported.name = fs::path(displayName).stem().string();
        if (imported.name.empty()) imported.name = "资源包";
    }
    setString(result.get(), "name", imported.name);
    setString(result.get(), "sha256", imported.sha256);
    const auto confirmation = optionalString(arguments, "confirmSha256");
    if (previous != catalog.packs.end() && confirmation.empty()) {
        setString(result.get(), "status", "confirmUpdate");
        setString(result.get(), "updateId", previous->id);
        return result;
    }
    if (!confirmation.empty() && confirmation != imported.sha256) throw Error("library_changed", "待确认资源包内容已更改，请重新选择文件");
    if (previous == catalog.packs.end() && catalog.packs.size() == 32) throw Error("library_full", "最多可管理 32 个资源包");
    writeText(extracted / receiptName, imported.sha256);
    const bool added = previous == catalog.packs.end();
    if (added) catalog.packs.push_back(imported);
    else *previous = imported;
    checkpoint();
    publish([&] {
        const auto target = path(imported);
        fs::create_directories(root);
        if (!fs::exists(target)) fs::rename(extracted, target);
        else requireSnapshot(imported);
        write(catalog);
    });
    setString(result.get(), "status", added ? "added" : "updated");
    return result;
}

Json PackLibrary::save(const cJSON* arguments, const Publish& publish) {
    std::lock_guard lock(operation);
    fs::create_directories(work);
    UpdateLock update(work / "update.lock");
    auto catalog = read();
    requireCurrent(catalog, arguments);
    const auto* requested = cJSON_GetObjectItemCaseSensitive(arguments, "enabled");
    if (!cJSON_IsArray(requested)) throw Error("invalid_argument", "已启用资源包必须为数组");
    catalog.enabled.clear();
    std::set<std::string> ids;
    for (const auto* item = requested->child; item; item = item->next) {
        if (!cJSON_IsString(item) || !ids.insert(item->valuestring).second) throw Error("invalid_argument", "启用列表含有重复或无效项");
        const auto pack = std::find_if(catalog.packs.begin(), catalog.packs.end(), [&](const auto& entry) { return entry.id == item->valuestring; });
        if (pack == catalog.packs.end()) throw Error("library_changed", "所选资源包已不可用");
        requireSnapshot(*pack);
        catalog.enabled.push_back(*pack);
    }
    publish([&] { write(catalog); });
    return list();
}

}
