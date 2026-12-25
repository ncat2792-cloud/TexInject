#pragma once

#include "core/Json.h"
#include <array>
#include <filesystem>
#include <functional>
#include <mutex>
#include <set>
#include <vector>

namespace infinite::resource {

inline constexpr char mainPackUuid[] = "8d9b4f12-7c3a-4e21-9b6d-3f8a1c5e7d01";
inline constexpr char mainPackModuleUuid[] = "8d9b4f12-7c3a-4e21-9b6d-3f8a1c5e7d02";

struct LibraryPack {
    std::string id, name, directory, uuid, sha256;
    std::array<int, 3> version{1, 0, 0};
};

struct LibrarySelection {
    std::vector<LibraryPack> enabled;
    std::vector<LibraryPack> managed;
    Json merge(const cJSON* global) const;
};

class PackLibrary {
public:
    using Publish = std::function<void(const std::function<void()>&)>;
    explicit PackLibrary(std::filesystem::path data);
    Json list() const;
    Json scriptSnapshot() const;
    LibrarySelection selection() const;
    std::filesystem::path path(const LibraryPack& pack) const;
    Json importArchive(const std::filesystem::path& source, const cJSON* arguments,
        const Publish& publish, const std::function<void()>& checkpoint);
    Json save(const cJSON* arguments, const Publish& publish);
    Json beginImport();
    void cancelImport(const std::string& ticket);
    void checkImport(const std::string& ticket) const;
    void publishImport(const std::string& ticket, const std::function<void()>& publish) const;

private:
    struct Catalog {
        std::string revision;
        std::vector<LibraryPack> packs, enabled;
    };
    Catalog read() const;
    std::string write(const Catalog& catalog) const;
    void requireCurrent(const Catalog& catalog, const cJSON* arguments) const;
    void requireSnapshot(const LibraryPack& pack) const;
    std::filesystem::path data, root, work;
    std::mutex operation;
    mutable std::mutex importState;
    uint64_t nextImport = 0;
    std::set<std::string> imports;
};

}
