#pragma once

#include "ResourceSource.h"
#include "LooseTextureIndex.h"
#include <mutex>
#include <shared_mutex>
#include <string>
#include <vector>

namespace infinite::game {

class ResourceStack {
public:
    explicit ResourceStack(ResourceSource& source) : source(source) {}
    void install(Signatures& signatures, HookManager& hooks);
    int compose(void* manager, void* output, void* global, void* base, uintptr_t caller);
    void* lookup(void* manager, const void* path) const;
    bool read(void* manager, const void* location, void* output) const;
    bool contains(void* pack, const void* path, int32_t subpack, uintptr_t caller) const;
    bool readIndexed(void* manager, const void* location, void* output, size_t count, const void* extensions) const;
    void prepareLooseTextures(const std::shared_ptr<const ResourceSelection>& selection);
    void bindLooseTextures(const std::vector<void*>& packs);
    void endLooseTextureReload();
    bool hasNetworkPacks(const std::vector<PackEntry>& active) const;
    void setExclusions(std::vector<std::string> keys, bool blockNetworkPacks);
    Json exclusionsStatus() const;
    bool isExcludedGlobalUuid(std::string_view uuid) const;
    Json loadedPacks(void* game) const;
    Json capture(void* game) const;
    Json scriptCapture(void* game, uint64_t worldRevision) const;
    Json status() const;
    void* manager(void* game) const;
    std::vector<PackEntry> entries(void* stack) const;
    bool matches(const std::vector<PackEntry>& entries, const ResourceSelection& selection) const;
    uint64_t exclusionsRevision() const { return exclusionsVersion.load(std::memory_order_acquire); }

private:
    class Stack;
    struct Exclusions {
        std::vector<std::string> paths;
        std::vector<std::string> uuids;
        bool blockNetworkPacks = false;
    };
    struct IndexedBorrow {
        void* stack = nullptr;
        uintptr_t begin = 0, end = 0;
        void* pack = nullptr;
        bool operator==(const IndexedBorrow&) const = default;
    };
    std::optional<PackIdentity> identity(void* pack) const;
    std::optional<EngineUuid> manifestUuid(void* pack) const;
    std::string packPathText(void* pack) const;
    std::string packNameText(void* pack) const;
    bool isTextureStack(void* stack) const;
    bool isVanillaEntry(void* pack, std::string_view path, const std::optional<EngineUuid>& uuid) const;
    bool entryExcluded(void* pack, const std::optional<PackIdentity>& id,
        const ResourceSelection& selection, const Exclusions& rules, std::string_view dataRoot) const;
    void applyExclusions(void* output, const ResourceSelection& selection, const Exclusions& rules);
    void* ownedResource(void* manager, const void* path) const;
    bool borrowIndexedPack(void* manager, const void* location, IndexedBorrow& out) const;
    bool knownAbsentInOwnedPack(void* pack, const void* path) const;
    ResourceSource& source;
    uintptr_t composeReturn = 0, managerGetter = 0;
    uintptr_t stackCtor = 0, stackDestroy = 0, stackInsert = 0, stackTable = 0;
    uintptr_t packManifest = 0, manifestIdentity = 0, packAccess = 0, accessRoot = 0, accessTable = 0;
    uintptr_t anyLookup = 0, locationPath = 0, packRead = 0;
    uintptr_t extensionRead = 0, indexedContainsReturn = 0;
    void* original = nullptr;
    void* lookupOriginal = nullptr;
    void* readOriginal = nullptr;
    void* containsOriginal = nullptr;
    void* indexedReadOriginal = nullptr;
    struct Rendered {
        void* manager;
        void* active;
        std::shared_ptr<const ResourceSelection> selection;
    };
    std::shared_ptr<const Rendered> rendered;
    std::shared_ptr<const Exclusions> exclusions = std::make_shared<const Exclusions>();
    std::atomic<uint64_t> exclusionsVersion{0};
    mutable std::shared_mutex looseMutex;
    std::vector<std::optional<LooseTextureIndex>> looseIndexes;
    std::vector<void*> loosePacks;
    std::atomic<bool> looseActive{false};
    std::atomic<bool> installed{false};
    std::atomic<const char*> state{"not_installed"};
    mutable std::mutex installation;
    std::string installationError;
};

}
