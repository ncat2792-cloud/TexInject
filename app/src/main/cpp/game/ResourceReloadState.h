#pragma once

#include "ResourceReload.h"
#include <dobby.h>
#include <array>
#include <deque>

namespace infinite::game {
namespace resource_reload {

constexpr size_t maxTexturePathLength = 384;
constexpr size_t maxObservedTextures = 2048;

struct TextureKey {
    uintptr_t group = 0;
    uint32_t filesystem = 0;
    uint16_t length = 0;
    std::array<char, maxTexturePathLength> path{};
    bool operator==(const TextureKey& other) const {
        return group == other.group && filesystem == other.filesystem &&
            length == other.length && std::memcmp(path.data(), other.path.data(), length) == 0;
    }
    bool operator<(const TextureKey& other) const {
        if (group != other.group) return group < other.group;
        if (filesystem != other.filesystem) return filesystem < other.filesystem;
        if (length != other.length) return length < other.length;
        return std::memcmp(path.data(), other.path.data(), length) < 0;
    }
    std::string_view text() const { return {path.data(), length}; }
};

enum class Phase { Queued, Pending, Publishing, Reloading, Draining, Finished, Cancelled, Failed };

struct RetainedTextures {
    std::array<void*, 2> groups{};
    std::vector<TextureKey> keys;
    std::vector<uintptr_t> pairs;

    bool protects(void* group, const void* location) const;
};

struct ReloadRun {
    uint64_t number;
    uint64_t worldRevision;
    std::shared_ptr<const ResourceSelection> selection;
    std::atomic<Phase> phase{Phase::Queued};
    std::atomic<const char*> error{""};
    std::atomic<bool> cancelled{false}, scheduled{false}, completed{false}, entered{false};
    std::atomic<unsigned> categories{0}, atlasMask{0}, clients{0};
    std::atomic<bool> blockUvs{false};
    uint64_t finishedFrame = 0;
    uint64_t earliestCompletion = 0;
    std::shared_ptr<const RetainedTextures> textures;
    std::chrono::steady_clock::time_point queued = std::chrono::steady_clock::now(), dispatched;
    void* game = nullptr;
    void* manager = nullptr;
    void* cache = nullptr;
    void* level = nullptr;
    std::array<void*, 2> atlases{};
    std::vector<void*> packs;
    uint8_t* busyByte = nullptr;
    uint8_t savedBusy = 0;
    bool discovered = false, submitted = false, selectionChanged = false;
    bool hasNetworkPacks = false;
    std::chrono::steady_clock::time_point nextDiscovery{};

    void restoreBusy() {
        if (!busyByte) return;
        __atomic_store_n(busyByte, savedBusy, __ATOMIC_RELEASE);
        busyByte = nullptr;
    }
};

template<class T> struct Scope {
    T& target;
    T previous;
    Scope(T& target, T value) : target(target), previous(target) { target = value; }
    ~Scope() { target = previous; }
};

}

struct ResourceReload::State {
    explicit State(ResourceSource& source, ResourceStack& stacks, WorldRender& render, WorldSession& worlds,
        GameClient& clients) : source(source), stacks(stacks), render(render), worlds(worlds), clients(clients) {}
    static State* instance;
    using Phase = resource_reload::Phase;
    using ReloadRun = resource_reload::ReloadRun;
    using RetainedTextures = resource_reload::RetainedTextures;
    using TextureKey = resource_reload::TextureKey;

    static thread_local ReloadRun* dispatching;
    static thread_local ReloadRun* changing;
    ResourceSource& source;
    ResourceStack& stacks;
    WorldRender& render;
    WorldSession& worlds;
    GameClient& clients;
    std::atomic<bool> installed{false};
    std::string installationError;
    std::mutex control, observations;
    std::shared_ptr<ReloadRun> current;
    uint64_t sequence = 0;
    uint64_t updateTick = 0;
    uint64_t publishedExclusions = 0;
    std::atomic<uint64_t> iconRevision{0};
    std::atomic<bool> pendingPublication{false};
    std::deque<TextureKey> observed;

    uintptr_t busyEntry = 0, tasksReady = 0, changeEntry = 0, packReload = 0;
    uintptr_t selectionRead = 0, selectionDelete = 0, setStack = 0, applyStack = 0;
    uintptr_t repositoryGetter = 0, refreshRepository = 0, keepFlag = 0;
    size_t reloadUiVtableOffset = 0;
    uintptr_t reloadUiEntry = 0;
    HookManager* hookManager = nullptr;
    uintptr_t textureTable = 0, skinTable = 0, finishTable = 0, finalClientTable = 0;
    uintptr_t blockRegistry = 0, blockUvClear = 0, blockUvRefresh = 0, itemClear = 0;
    uintptr_t clearMeshes = 0, localPlayer = 0, skinTick = 0, playerAnimation = 0;
    uintptr_t clientLevel = 0, skyCamera = 0, skyRebind = 0, cameraDimension = 0, markChunks = 0;
    std::array<uintptr_t, 6> unloadReturns{}, imageReturns{}, backendReturns{};
    std::array<uintptr_t, 2> atlasReturns{}, materialReturns{};
    void* changedOriginal = nullptr;
    void* finishOriginal = nullptr;
    void* invokeOriginal = nullptr;
    void* cacheOriginal = nullptr;
    void* atlasOriginal = nullptr;
    void* materialOriginal = nullptr;
    void* uploadOriginal = nullptr;
    void* unloadOriginal = nullptr;
    void* imageOriginal = nullptr;
    void* backendOriginal = nullptr;
    void* clientOriginal = nullptr;
    void* skinOriginal = nullptr;
    void* reloadUiOriginal = nullptr;

    static void observeSkin(void*, DobbyRegisterContext* context);
    void remember(void* group, const void* location);
    static void* upload(void* group, const void* location, void* image);
    std::shared_ptr<const RetainedTextures> snapshotTextures(void* game);
    std::shared_ptr<const RetainedTextures> retained(uintptr_t caller, const std::array<uintptr_t, 6>& returns) const;
    __attribute__((noinline)) static void unload(void* texture);
    __attribute__((noinline)) static void* eraseImage(void* map, void* node);
    __attribute__((noinline)) static void invalidateBackend(void* group, const void* key);
    __attribute__((noinline)) static bool reuseAtlas(void* atlas, void* manager);
    __attribute__((noinline)) static bool loadMaterials(void* group, void* context, const void* location,
        void* manager, const void* settings, bool resetPrograms, bool options);
    static bool cacheValid(void* cache, unsigned category);
    std::vector<PackEntry> active(void* manager) const;
    static void changed(void* game, void* manager, bool change);
    static void finish(void* game, void* manager, bool change);
    static void handleReloadUi(void* game);
    static void invokeFinish(void* closure);
    bool atlasesChanged(const ReloadRun& run) const;
    void refreshBlockUvs() const;
    static void initializeSkin(void* client, void* skin, void* dispatcher, void* geometry,
        void* definitions, void* controllers, void* textures, void* retire);
    static void finalClient(void* closure, void* client);
    bool ready(void* game) const;
    void* level(void* game) const;
    void end(ReloadRun& run, Phase phase);
    bool publish(ReloadRun& run, void* game, void* manager);
    void tick(void* game);
    void install(Signatures& signatures, HookManager& hooks, GameUpdate& update);
};

}
