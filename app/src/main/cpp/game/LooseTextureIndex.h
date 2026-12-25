#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace infinite::game {

// Negative-evidence directory index for owned resource packs so stale native pack
// caches do not shadow vanilla assets when a file is removed during hot reload.
class LooseTextureIndex {
public:
    static std::optional<LooseTextureIndex> scan(const std::filesystem::path& pack) {
        namespace fs = std::filesystem;
        std::error_code ec;
        const auto status = [&](const fs::path& path) {
            fs::file_status value = fs::symlink_status(path, ec);
            if (ec == std::errc::no_such_file_or_directory) ec.clear();
            return value;
        };
        if (!fs::is_directory(status(pack)) || ec) return std::nullopt;
        LooseTextureIndex result;
        size_t count = 0;
        size_t bytes = 0;
        const auto collect = [&](const fs::path& base) {
            if (status(base / "contents.json").type() != fs::file_type::not_found || ec) return false;
            for (const char* directory : {"textures", "materials", "shaders"}) {
                const fs::path root = base / directory;
                const fs::file_status rootStatus = status(root);
                if (ec) return false;
                if (rootStatus.type() == fs::file_type::not_found) continue;
                if (!fs::is_directory(rootStatus) || !result.collectFiles(root, directory, count, bytes))
                    return false;
            }
            return true;
        };
        if (!collect(pack)) return std::nullopt;
        const fs::path subs = pack / "subpacks";
        const fs::file_status subStatus = status(subs);
        if (ec) return std::nullopt;
        if (subStatus.type() != fs::file_type::not_found) {
            if (!fs::is_directory(subStatus)) return std::nullopt;
            for (fs::directory_iterator it(subs, ec), end; !ec && it != end; it.increment(ec)) {
                const fs::file_status type = it->symlink_status(ec);
                if (ec || ++count > 65536) return std::nullopt;
                if (fs::is_directory(type) && !collect(it->path())) return std::nullopt;
                if (!fs::is_directory(type) && !fs::is_regular_file(type)) return std::nullopt;
            }
            if (ec) return std::nullopt;
        }
        size_t capacity = 1;
        while (capacity < result.names.size() * 2) capacity *= 2;
        result.slots.resize(capacity);
        for (size_t i = 0; i < result.names.size(); ++i) {
            uint32_t& slot = result.slots[result.position(result.names[i])];
            if (!slot) slot = static_cast<uint32_t>(i + 1);
        }
        return result;
    }

    bool missing(std::string_view name) const {
        if (!validAssetPath(name)) return false;
        return !slots[position(name)];
    }

    bool contains(std::string_view name) const {
        if (!validAssetPath(name)) return false;
        return slots[position(name)] != 0;
    }

private:
    static bool validAssetPath(std::string_view name) {
        if ((!name.starts_with("textures/") && !name.starts_with("materials/") && !name.starts_with("shaders/")) ||
            name.find('\\') != name.npos || name.find('\0') != name.npos ||
            name.find("//") != name.npos || name.find("/./") != name.npos || name.find("/../") != name.npos)
            return false;
        const size_t dot = name.rfind('.');
        return dot != name.npos && dot > name.rfind('/') + 1 && dot + 1 != name.size();
    }
    size_t position(std::string_view name) const {
        const size_t mask = slots.size() - 1;
        size_t pos = std::hash<std::string_view>{}(name) & mask;
        while (slots[pos] && names[slots[pos] - 1] != name) pos = (pos + 1) & mask;
        return pos;
    }

    bool collectFiles(const std::filesystem::path& root, std::string_view directory, size_t& count, size_t& bytes) {
        namespace fs = std::filesystem;
        std::error_code ec;
        const size_t prefix = root.native().size() - directory.size();
        for (fs::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
            if (++count > 65536 || it.depth() >= 64) return false;
            const fs::file_status type = it->symlink_status(ec);
            if (ec) return false;
            if (fs::is_regular_file(type)) {
                const auto& full = it->path().native();
                std::string name(full.begin() + static_cast<ptrdiff_t>(prefix), full.end());
                bytes += name.size();
                if (bytes > 16 * 1024 * 1024) return false;
                names.push_back(std::move(name));
            } else if (!fs::is_directory(type)) {
                return false;
            }
        }
        return !ec;
    }

    std::vector<std::string> names;
    std::vector<uint32_t> slots;
};

}
