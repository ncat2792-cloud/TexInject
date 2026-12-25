#include "PackOrder.h"
#include <algorithm>

namespace infinite::game {

std::string normalizePackPath(std::string_view path) {
    while (path.ends_with('/')) path.remove_suffix(1);
    if (path.starts_with("/data/data/")) return std::string("/data/user/0/") + std::string(path.substr(11));
    return std::string(path);
}

const char* packSource(std::string_view path, std::string_view dataRoot) {
    while (path.ends_with('/')) path.remove_suffix(1);
    if (path == "resource_packs/vanilla_netease" || path == "assets/resource_packs/vanilla_netease" ||
        path == "assets/assets/resource_packs/vanilla_netease") return "bundled";
    const auto root = normalizePackPath(dataRoot) + '/';
    const auto absolute = normalizePackPath(path);
    if (!absolute.starts_with(root)) return "other";
    const auto relative = std::string_view(absolute).substr(root.size());
    size_t begin = 0;
    while (begin < relative.size()) {
        const auto end = relative.find('/', begin);
        const auto part = relative.substr(begin, end == relative.npos ? end : end - begin);
        if (part.empty() || part == "." || part == ".." || part.find('\\') != part.npos || part.find('\0') != part.npos) return "other";
        if (end == relative.npos) break;
        begin = end + 1;
    }
    if (relative.starts_with("files/games/com.netease/packcache/")) return "networkUnknown";
    if (relative.starts_with("files/games/com.netease/resource_packs/")) return "updates";
    if (relative.starts_with("netease_client_packs/") || relative.starts_with("infinitecz_resources/")) return "client";
    return "other";
}

std::optional<PackOrder> arrangePacks(const std::vector<PackIdentity>& enabled,
    const std::vector<PackIdentity>& managed, const std::vector<PackEntry>& base,
    const std::vector<PackEntry>& global) {
    std::vector<const PackEntry*> selected(enabled.size());
    const auto collect = [&](const auto& entries, const auto& inherited) {
        for (const auto& entry : entries) {
            if (!entry.identity) continue;
            const auto found = std::find(enabled.begin(), enabled.end(), *entry.identity);
            if (found == enabled.end()) continue;
            const auto index = static_cast<size_t>(found - enabled.begin());
            if (inherited[index]) continue;
            const auto* previous = selected[index];
            if (previous && (previous->pack != entry.pack || previous->subpack != entry.subpack)) return false;
            if (!previous) selected[index] = &entry;
        }
        return true;
    };
    // Fresh global handles take precedence over superseded world handles.
    if (!collect(global, std::vector<const PackEntry*>(enabled.size()))) return {};
    const auto globalSelections = selected;
    if (!collect(base, globalSelections) || std::find(selected.begin(), selected.end(), nullptr) != selected.end()) return {};
    PackOrder result;
    for (const auto* entry : selected) result.base.push_back(entry->entry);
    const auto appendForeign = [&](const auto& entries, auto& output) {
        for (const auto& entry : entries) {
            if (entry.identity && std::find(managed.begin(), managed.end(), *entry.identity) != managed.end()) continue;
            output.push_back(entry.entry);
        }
    };
    appendForeign(base, result.base);
    appendForeign(global, result.global);
    return result;
}

}
