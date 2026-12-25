#include "ResourceStack.h"
#include "generated/Layout.h"
#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>

namespace infinite::game {
namespace {
constexpr std::string_view vanillaPackUuidText = "0575c61f-a5da-4b7f-9961-ffda2908861e";
constexpr std::string_view pathKeyPrefix = "path:";
constexpr std::string_view uuidKeyPrefix = "uuid:";
constexpr std::string_view networkCacheMarker = "/files/games/com.netease/packcache/";

std::string lowercase(std::string_view value) {
    std::string out(value);
    std::transform(out.begin(), out.end(), out.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::string formatEngineUuid(const EngineUuid& id) {
    constexpr char hex[] = "0123456789abcdef";
    std::string out;
    out.reserve(36);
    for (uint64_t half : {id.first, id.second}) {
        for (int shift = 60; shift >= 0; shift -= 4) {
            if (out.size() == 8 || out.size() == 13 || out.size() == 18 || out.size() == 23) out.push_back('-');
            out.push_back(hex[(half >> shift) & 0x0fU]);
        }
    }
    return out;
}

bool isNetworkPath(std::string_view path) {
    const std::string normalized = lowercase(normalizePackPath(path));
    return normalized.find(networkCacheMarker) != std::string::npos ||
        normalized.find("/packcache/") != std::string::npos ||
        normalized.starts_with("packcache/") ||
        normalized.find("/pack_cache/") != std::string::npos ||
        normalized.find("/server_packs/") != std::string::npos ||
        normalized.find("/netease_network_packs/") != std::string::npos;
}

std::string readManifestName(std::string_view packPath) {
    if (packPath.empty() || packPath.front() != '/') return {};
    const std::filesystem::path file = std::filesystem::path(packPath) / "manifest.json";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(file, ec) || ec ||
        std::filesystem::file_size(file, ec) > 256 * 1024 || ec) return {};
    std::ifstream input(file, std::ios::binary);
    if (!input) return {};
    const std::string raw{std::istreambuf_iterator<char>(input), {}};
    try {
        const Json doc = parse(raw);
        const cJSON* header = cJSON_GetObjectItemCaseSensitive(doc.get(), "header");
        const cJSON* name = cJSON_GetObjectItemCaseSensitive(header, "name");
        return cJSON_IsString(name) && name->valuestring != nullptr
            ? std::string(name->valuestring) : std::string{};
    } catch (const Error&) {
        return {};
    }
}
} // namespace

bool ResourceStack::isVanillaEntry(void*, std::string_view path, const std::optional<EngineUuid>& uuid) const {
    if (uuid && formatEngineUuid(*uuid) == vanillaPackUuidText) return true;
    return path == "resource_packs/vanilla" || path == "assets/resource_packs/vanilla" ||
        path == "assets/assets/resource_packs/vanilla";
}

bool ResourceStack::isTextureStack(void* stack) const {
    if (!stack || field<uintptr_t>(stack, 0) != stackTable) return false;
    const uintptr_t begin = field<uintptr_t>(stack, abi::ResourceSource_selectionBeginOffset);
    const uintptr_t end = field<uintptr_t>(stack, abi::ResourceSource_selectionEndOffset);
    const size_t stride = abi::ResourceSource_selectionEntryBytes;
    if (!begin || end <= begin || (end - begin) % stride != 0) return false;
    for (uintptr_t entry = begin; entry < end; entry += stride) {
        void* pack = field<void*>(reinterpret_cast<const void*>(entry), abi::ResourceSource_lookupEntryPackOffset);
        const std::optional<PackIdentity> id = identity(pack);
        const std::string path = id ? id->path : packPathText(pack);
        const std::optional<EngineUuid> uuid = id ? std::optional<EngineUuid>(id->uuid) : manifestUuid(pack);
        if (isVanillaEntry(pack, path, uuid)) return true;
    }
    return false;
}

bool ResourceStack::hasNetworkPacks(const std::vector<PackEntry>& active) const {
    const std::string dataRoot = std::filesystem::path(source.root).parent_path().generic_string();
    const std::shared_ptr<const ResourceSelection> selection = source.snapshot();
    for (const PackEntry& entry : active) {
        if (entry.identity && selection &&
            std::find(selection->managed.begin(), selection->managed.end(), *entry.identity) != selection->managed.end())
            continue;
        const std::string path = entry.identity ? entry.identity->path : packPathText(entry.pack);
        if (path.empty()) continue;
        if (isNetworkPath(path) || std::string_view(packSource(path, dataRoot)) == "networkUnknown") return true;
    }
    return false;
}

bool ResourceStack::entryExcluded(void* pack, const std::optional<PackIdentity>& id,
    const ResourceSelection& selection, const Exclusions& rules, std::string_view) const {
    if (rules.paths.empty() && rules.uuids.empty() && !rules.blockNetworkPacks) return false;
    if (id && std::find(selection.managed.begin(), selection.managed.end(), *id) != selection.managed.end()) {
        return false;
    }
    const std::string path = id ? id->path : packPathText(pack);
    const std::optional<EngineUuid> uuid = id ? std::optional<EngineUuid>(id->uuid) : manifestUuid(pack);
    if (isVanillaEntry(pack, path, uuid)) return false;
    if (rules.blockNetworkPacks && !path.empty() && isNetworkPath(path)) return true;
    if (!path.empty() && std::binary_search(rules.paths.begin(), rules.paths.end(), path)) return true;
    if (uuid) {
        const std::string uuidText = formatEngineUuid(*uuid);
        if (std::binary_search(rules.uuids.begin(), rules.uuids.end(), uuidText)) return true;
    }
    return false;
}

void ResourceStack::setExclusions(std::vector<std::string> keys, bool blockNetworkPacks) {
    auto next = std::make_shared<Exclusions>();
    next->blockNetworkPacks = blockNetworkPacks;
    for (const std::string& raw : keys) {
        const std::string_view view(raw);
        if (view.starts_with(pathKeyPrefix)) {
            const std::string normalized = normalizePackPath(view.substr(pathKeyPrefix.size()));
            if (!normalized.empty()) next->paths.push_back(normalized);
        } else if (view.starts_with(uuidKeyPrefix)) {
            const std::string uuidText = lowercase(view.substr(uuidKeyPrefix.size()));
            if (uuidText.size() == 36) next->uuids.push_back(uuidText);
        }
    }
    std::sort(next->paths.begin(), next->paths.end());
    next->paths.erase(std::unique(next->paths.begin(), next->paths.end()), next->paths.end());
    std::sort(next->uuids.begin(), next->uuids.end());
    next->uuids.erase(std::unique(next->uuids.begin(), next->uuids.end()), next->uuids.end());
    std::atomic_store(&exclusions, std::shared_ptr<const Exclusions>(std::move(next)));
    exclusionsVersion.fetch_add(1, std::memory_order_release);
}

Json ResourceStack::exclusionsStatus() const {
    const std::shared_ptr<const Exclusions> rules = std::atomic_load(&exclusions);
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "blockNetworkPacks", rules->blockNetworkPacks);
    cJSON* keys = cJSON_AddArrayToObject(result.get(), "keys");
    for (const std::string& path : rules->paths) {
        cJSON_AddItemToArray(keys, cJSON_CreateString((std::string(pathKeyPrefix) + path).c_str()));
    }
    for (const std::string& uuid : rules->uuids) {
        cJSON_AddItemToArray(keys, cJSON_CreateString((std::string(uuidKeyPrefix) + uuid).c_str()));
    }
    return result;
}

bool ResourceStack::isExcludedGlobalUuid(std::string_view uuid) const {
    const std::shared_ptr<const Exclusions> rules = std::atomic_load(&exclusions);
    if (rules->uuids.empty()) return false;
    const std::string lowered = lowercase(uuid);
    return lowered != vanillaPackUuidText &&
        std::binary_search(rules->uuids.begin(), rules->uuids.end(), lowered);
}

Json ResourceStack::loadedPacks(void* game) const {
    if (!installed.load(std::memory_order_acquire)) throw Error("resource_stack", "资源栈入口尚未安装");
    const std::vector<PackEntry> active = entries(field<void*>(manager(game), abi::ResourceSource_lookupActiveStackOffset));
    const std::shared_ptr<const ResourceSelection> selection = source.snapshot();
    const std::shared_ptr<const Exclusions> rules = std::atomic_load(&exclusions);
    const std::string dataRoot = std::filesystem::path(source.root).parent_path().generic_string();
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "ready", true);
    cJSON_AddBoolToObject(result.get(), "blockNetworkPacks", rules->blockNetworkPacks);
    cJSON* list = cJSON_AddArrayToObject(result.get(), "entries");
    for (size_t index = 0; index < active.size(); ++index) {
        const PackEntry& entry = active[index];
        const std::string path = entry.identity ? entry.identity->path : packPathText(entry.pack);
        const std::optional<EngineUuid> uuid = entry.identity ? std::optional<EngineUuid>(entry.identity->uuid) : manifestUuid(entry.pack);
        const std::string uuidText = uuid ? formatEngineUuid(*uuid) : std::string{};
        const bool vanilla = isVanillaEntry(entry.pack, path, uuid);
        const bool managed = entry.identity && selection &&
            std::find(selection->managed.begin(), selection->managed.end(), *entry.identity) != selection->managed.end();
        const std::string rawCategory = managed ? "managed" : (vanilla ? "vanilla" :
            (!path.empty() ? packSource(path, dataRoot) : "other"));
        const bool network = rawCategory == "networkUnknown" || (!path.empty() && isNetworkPath(path));
        const std::string category = network ? "network" : rawCategory;
        std::string key;
        if (!vanilla && !managed) {
            if (!path.empty()) key = std::string(pathKeyPrefix) + path;
            else if (!uuidText.empty()) key = std::string(uuidKeyPrefix) + uuidText;
        }
        std::string name = readManifestName(path);
        if (name.empty() && !path.empty()) name = std::filesystem::path(path).filename().string();
        if (name.empty()) name = packNameText(entry.pack);
        if (name.empty()) name = vanilla ? "Minecraft 原版资源" : ("资源包 #" + std::to_string(index + 1));
        const bool excluded = !key.empty() && (
            (rules->blockNetworkPacks && network) ||
            (!path.empty() && std::binary_search(rules->paths.begin(), rules->paths.end(), path)) ||
            (!uuidText.empty() && std::binary_search(rules->uuids.begin(), rules->uuids.end(), uuidText)));
        Json item = object();
        cJSON_AddNumberToObject(item.get(), "index", static_cast<double>(index));
        setString(item.get(), "name", name);
        setString(item.get(), "path", path);
        setString(item.get(), "uuid", uuidText);
        setString(item.get(), "key", key);
        setString(item.get(), "category", category);
        cJSON_AddBoolToObject(item.get(), "vanilla", vanilla);
        cJSON_AddBoolToObject(item.get(), "managed", managed);
        cJSON_AddBoolToObject(item.get(), "network", network);
        cJSON_AddBoolToObject(item.get(), "excluded", excluded);
        cJSON_AddItemToArray(list, item.release());
    }
    return result;
}

} // namespace infinite::game
