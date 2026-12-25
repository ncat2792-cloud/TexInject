#include "ResourceReloadState.h"
#include "generated/Layout.h"
#include <algorithm>

namespace infinite::game {

using resource_reload::Phase;
using resource_reload::ReloadRun;
using resource_reload::Scope;
using resource_reload::RetainedTextures;
using resource_reload::TextureKey;

namespace {

template<class F> F stock(void* const& entry) {
    return reinterpret_cast<F>(__atomic_load_n(&entry, __ATOMIC_ACQUIRE));
}

bool readTextureKey(void* group, const void* location, TextureKey& out) {
    if (!location) return false;
    const uint32_t filesystem = field<uint32_t>(location, 0);
    // Copy EngineString before taking stringView so SSO short strings (<= 22 bytes) do not dangle.
    const EngineString name = field<EngineString>(location, 8);
    const std::string_view raw = stringView(name);
    if (raw.empty() || raw.size() > resource_reload::maxTexturePathLength) return false;
    out.group = reinterpret_cast<uintptr_t>(group);
    out.filesystem = filesystem;
    out.length = static_cast<uint16_t>(raw.size());
    std::memcpy(out.path.data(), raw.data(), raw.size());
    return true;
}

thread_local ReloadRun* finishing = nullptr;
thread_local void* skinClient = nullptr;

}

thread_local ReloadRun* ResourceReload::State::changing = nullptr;

bool resource_reload::RetainedTextures::protects(void* group, const void* location) const {
    if (std::find(groups.begin(), groups.end(), group) == groups.end()) return false;
    if (field<uint32_t>(location, 0) == 2) return true;
    TextureKey key;
    return readTextureKey(group, location, key) && std::binary_search(keys.begin(), keys.end(), key);
}

void ResourceReload::State::observeSkin(void*, DobbyRegisterContext* context) {
    auto* repository = reinterpret_cast<void*>(context->general.regs.x0);
    if (field<uintptr_t>(repository, 0) == instance->skinTable)
        instance->remember(field<void*>(repository, abi::HotReload_SkinGroupOffset),
            reinterpret_cast<const void*>(context->general.regs.x1));
}

void ResourceReload::State::remember(void* group, const void* location) {
    if (!location || field<uint32_t>(location, 0) == 2) return;
    TextureKey key;
    if (!readTextureKey(group, location, key)) return;
    std::lock_guard lock(observations);
    std::erase(observed, key);
    observed.push_back(key);
    if (observed.size() > resource_reload::maxObservedTextures) observed.pop_front();
}

void* ResourceReload::State::upload(void* group, const void* location, void* image) {
    auto& self = *instance;
    auto* result = stock<decltype(&upload)>(self.uploadOriginal)(group, location, image);
    if (result && field<uintptr_t>(group, 0) == self.textureTable) self.remember(group, location);
    return result;
}

std::shared_ptr<const RetainedTextures> ResourceReload::State::snapshotTextures(void* game) {
    constexpr size_t maxTextureTreeNodes = 16384;
    constexpr size_t maxTextureTreeDepth = 64;
    auto result = std::make_shared<RetainedTextures>();
    result->groups = {field<void*>(game, abi::HotReload_WorldTextureGroupOffset),
        field<void*>(game, abi::HotReload_UiTextureGroupOffset)};
    {
        std::lock_guard lock(observations);
        result->keys.assign(observed.begin(), observed.end());
    }
    std::sort(result->keys.begin(), result->keys.end());
    result->keys.erase(std::unique(result->keys.begin(), result->keys.end()), result->keys.end());
    struct Candidate {
        void* group;
        const unsigned char* location;
        uintptr_t pair;
    };
    std::vector<Candidate> candidates;
    for (size_t index = 0; index < result->groups.size(); ++index) {
        auto* group = result->groups[index];
        if (!group || (index && group == result->groups.front())) continue;
        if (field<uintptr_t>(group, 0) != textureTable) throw Error("resource_reload", "纹理组布局已变化");
        const size_t nodeCount = field<size_t>(group, abi::HotReload_TextureTreeRootOffset + 8);
        if (nodeCount == 0 || nodeCount > maxTextureTreeNodes) continue;
        const auto root = field<uintptr_t>(group, abi::HotReload_TextureTreeRootOffset);
        std::vector<std::pair<uintptr_t, size_t>> nodes;
        nodes.reserve(std::min(nodeCount, size_t{512}));
        candidates.reserve(candidates.size() + nodeCount);
        if (root) nodes.emplace_back(root, 0);
        for (size_t cursor = 0; cursor < nodes.size(); ++cursor) {
            const auto [addr, depth] = nodes[cursor];
            auto* node = reinterpret_cast<const void*>(addr);
            if (depth < maxTextureTreeDepth && nodes.size() < nodeCount) {
                for (size_t offset : {size_t{0}, size_t{8}}) {
                    if (const auto child = field<uintptr_t>(node, offset); child && nodes.size() < nodeCount)
                        nodes.emplace_back(child, depth + 1);
                }
            }
            const auto* location = static_cast<const unsigned char*>(node) + abi::HotReload_TextureKeyOffset;
            candidates.push_back({group, location, addr + abi::HotReload_TexturePairOffset});
        }
    }
    for (const Candidate& item : candidates) {
        if (result->protects(item.group, item.location)) result->pairs.push_back(item.pair);
    }
    std::sort(result->pairs.begin(), result->pairs.end());
    return result;
}

std::shared_ptr<const RetainedTextures> ResourceReload::State::retained(uintptr_t caller, const std::array<uintptr_t, 6>& returns) const {
    if (std::find(returns.begin(), returns.end(), caller) == returns.end()) return {};
    const auto run = std::atomic_load(&current);
    return run ? std::atomic_load(&run->textures) : nullptr;
}

void ResourceReload::State::unload(void* texture) {
    const auto caller = reinterpret_cast<uintptr_t>(__builtin_extract_return_addr(__builtin_return_address(0)));
    auto& self = *instance;
    const auto textures = self.retained(caller, self.unloadReturns);
    if (textures && std::binary_search(textures->pairs.begin(), textures->pairs.end(), reinterpret_cast<uintptr_t>(texture))) return;
    stock<decltype(&unload)>(self.unloadOriginal)(texture);
}

void* ResourceReload::State::eraseImage(void* map, void* node) {
    const auto caller = reinterpret_cast<uintptr_t>(__builtin_extract_return_addr(__builtin_return_address(0)));
    auto& self = *instance;
    const auto textures = self.retained(caller, self.imageReturns);
    auto* group = reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(map) - abi::HotReload_TextureImageMapOffset);
    if (node && textures && textures->protects(group, static_cast<const unsigned char*>(node) + abi::HotReload_TextureKeyOffset)) return node;
    return stock<decltype(&eraseImage)>(self.imageOriginal)(map, node);
}

void ResourceReload::State::invalidateBackend(void* group, const void* key) {
    const auto caller = reinterpret_cast<uintptr_t>(__builtin_extract_return_addr(__builtin_return_address(0)));
    auto& self = *instance;
    const auto textures = self.retained(caller, self.backendReturns);
    if (key && textures && textures->protects(group, key)) return;
    stock<decltype(&invalidateBackend)>(self.backendOriginal)(group, key);
}

bool ResourceReload::State::reuseAtlas(void* atlas, void* manager) {
    const auto caller = reinterpret_cast<uintptr_t>(__builtin_extract_return_addr(__builtin_return_address(0)));
    auto& self = *instance;
    const auto run = std::atomic_load(&self.current);
    // Worker tasks can reach reuseAtlas after changed() dispatches them but before finish() sets scheduled.
    if (run && (run->scheduled.load(std::memory_order_acquire) || run->entered.load(std::memory_order_acquire)) &&
        run->phase.load(std::memory_order_acquire) < Phase::Finished && !run->cancelled.load(std::memory_order_acquire) &&
        !run->error.load(std::memory_order_acquire)[0] && std::atomic_load(&run->textures) && run->manager == manager) {
        for (size_t i = 0; i < self.atlasReturns.size(); ++i) {
            if (caller == self.atlasReturns[i] && atlas == run->atlases[i]) {
                run->atlasMask.fetch_or(1U << i, std::memory_order_relaxed);
                return false;
            }
        }
    }
    return stock<decltype(&reuseAtlas)>(self.atlasOriginal)(atlas, manager);
}

bool ResourceReload::State::loadMaterials(void* group, void* context, const void* location,
    void* manager, const void* settings, bool resetPrograms, bool options) {
    const auto caller = reinterpret_cast<uintptr_t>(__builtin_extract_return_addr(__builtin_return_address(0)));
    auto& self = *instance;
    if (changing && changing->manager == manager &&
        std::find(self.materialReturns.begin(), self.materialReturns.end(), caller) != self.materialReturns.end()) resetPrograms = true;
    return stock<decltype(&loadMaterials)>(self.materialOriginal)(group, context, location, manager, settings, resetPrograms, options);
}

bool ResourceReload::State::cacheValid(void* cache, unsigned category) {
    if (changing && changing->cache == cache && category < 4) {
        changing->categories.fetch_or(1U << category, std::memory_order_relaxed);
        return false;
    }
    return stock<decltype(&cacheValid)>(instance->cacheOriginal)(cache, category);
}

void ResourceReload::State::changed(void* game, void* manager, bool change) {
    auto& self = *instance;
    auto* run = dispatching;
    if (!run || run->game != game || run->manager != manager || !change) {
        const auto pending = std::atomic_load(&self.current);
        if (pending && pending->phase.load(std::memory_order_acquire) < Phase::Finished &&
            pending->scheduled.load(std::memory_order_acquire) && pending->game == game && !pending->completed.load())
            pending->error.store("native_resource_owner_changed", std::memory_order_release);
        stock<decltype(&changed)>(self.changedOriginal)(game, manager, change);
        return;
    }
    run->entered.store(true, std::memory_order_release);
    // Restore game+0x588 before _onActiveResourcePacksChanged inspects it for world/menu reload mode.
    run->restoreBusy();
    try {
        const auto entries = self.active(manager);
        if (!self.stacks.matches(entries, *run->selection)) throw Error("resource_reload", "活动资源栈尚未应用所选顺序");
        run->hasNetworkPacks = self.stacks.hasNetworkPacks(entries);
        run->packs.clear();
        for (size_t i = 0; i < run->selection->enabled.size(); ++i) run->packs.push_back(entries[i].pack);
        self.stacks.bindLooseTextures(run->packs);
        for (auto* pack : run->packs) reinterpret_cast<void(*)(void*)>(self.packReload)(pack);
        std::atomic_store(&run->textures, self.snapshotTextures(game));
    } catch (const Error&) {
        run->error.store("native_resource_preparation_failed", std::memory_order_release);
        return;
    }
    auto& flag = *(static_cast<uint8_t*>(game) + self.keepFlag);
    Scope keepTransfer(flag, uint8_t{0});
    Scope currentChange(changing, run);
    stock<decltype(&changed)>(self.changedOriginal)(game, manager, change);
}

void ResourceReload::State::finish(void* game, void* manager, bool change) {
    auto& self = *instance;
    const auto run = std::atomic_load(&self.current);
    const bool ours = run.get() == changing && changing && changing->game == game &&
        changing->manager == manager && change;
    if (ours) run->scheduled.store(true, std::memory_order_release);
    stock<decltype(&finish)>(self.finishOriginal)(game, manager, change);
}

void ResourceReload::State::handleReloadUi(void* game) {
    // Only skip UIDefRepository/SceneStack::reload on network-game servers with ModSDK packs
    // (e.g. Bujidao) whose dynamic HUD screens get torn down by UI reload. Local/single-player
    // worlds reload UI definitions normally so resource-pack JSON UI updates take effect.
    if (changing && changing->game == game && changing->level && changing->hasNetworkPacks) return;
    stock<decltype(&handleReloadUi)>(instance->reloadUiOriginal)(game);
}

void ResourceReload::State::invokeFinish(void* closure) {
    auto& self = *instance;
    const auto currentRun = std::atomic_load(&self.current);
    const bool ours = currentRun &&
        currentRun->phase.load(std::memory_order_acquire) < Phase::Finished &&
        currentRun->scheduled.load(std::memory_order_acquire) &&
        field<uintptr_t>(closure, 0) == self.finishTable &&
        field<void*>(closure, abi::HotReload_ClosureGameOffset) == currentRun->game;
    ReloadRun* const run = ours ? currentRun.get() : nullptr;
    Scope currentFinish(finishing, run);
    struct FinishGuard {
        ReloadRun* target;
        bool completed = false;
        ~FinishGuard() {
            if (!completed && target) {
                target->error.store("native_reload_exception", std::memory_order_release);
                target->phase.store(Phase::Draining, std::memory_order_release);
            }
        }
    } guard{run};
    stock<decltype(&invokeFinish)>(self.invokeOriginal)(closure);
    guard.completed = true;
    if (run) run->completed.store(true, std::memory_order_release);
}

bool ResourceReload::State::atlasesChanged(const ReloadRun& run) const {
    const auto terrain = field<void*>(run.game, abi::HotReload_TerrainAtlasOffset);
    const auto item = field<void*>(run.game, abi::HotReload_ItemAtlasOffset);
    return (!run.atlases[0] || (terrain && terrain != run.atlases[0])) &&
           (!run.atlases[1] || (item && item != run.atlases[1]));
}

void ResourceReload::State::refreshBlockUvs() const {
    const auto begin = field<uintptr_t>(reinterpret_cast<void*>(blockRegistry), 0);
    const auto end = field<uintptr_t>(reinterpret_cast<void*>(blockRegistry), 8);
    reinterpret_cast<void(*)()>(blockUvClear)();
    for (auto cursor = begin; cursor < end; cursor += 8) {
        if (auto* graphics = field<void*>(reinterpret_cast<void*>(cursor), 0))
            reinterpret_cast<void(*)(void*)>(blockUvRefresh)(graphics);
    }
}

void ResourceReload::State::initializeSkin(void* client, void* skin, void* dispatcher, void* geometry,
    void* definitions, void* controllers, void* textures, void* retire) {
    if (skinClient == client && skin && field<uint8_t>(skin, 0) == 1 &&
        !field<uint8_t>(skin, 1) && field<int32_t>(skin, 4) > 0) *static_cast<uint8_t*>(skin) = 0;
    stock<decltype(&initializeSkin)>(instance->skinOriginal)(client, skin, dispatcher, geometry, definitions, controllers, textures, retire);
}

void ResourceReload::State::finalClient(void* closure, void* client) {
    auto& self = *instance;
    auto* run = finishing;
    if (!run || field<uintptr_t>(closure, 0) != self.finalClientTable) {
        stock<decltype(&finalClient)>(self.clientOriginal)(closure, client);
        return;
    }
    run->clients.fetch_add(1, std::memory_order_relaxed);
    const auto level = self.clients.level(client);
    const bool sameWorld = self.worlds.revision() == run->worldRevision && level == run->level;
    if (!sameWorld) run->error.store("native_world_changed", std::memory_order_release);
    const bool refreshWorld = level && sameWorld;
    if (refreshWorld) {
        if (!run->blockUvs.load(std::memory_order_acquire)) {
            try {
                if (!self.atlasesChanged(*run)) throw Error("resource_reload", "原生图集尚未重新绑定");
                self.refreshBlockUvs();
                run->blockUvs.store(true, std::memory_order_release);
            } catch (const Error&) { run->error.store("native_block_uv_refresh_failed", std::memory_order_release); }
        }
    }
    stock<decltype(&finalClient)>(self.clientOriginal)(closure, client);
    if (!refreshWorld || self.worlds.revision() != run->worldRevision) return;
    if (auto* item = field<void*>(client, abi::HotReload_ClientItemRendererOffset))
        reinterpret_cast<void(*)(void*)>(self.itemClear)(item);
    reinterpret_cast<void(*)(void*)>(self.clearMeshes)(client);
    if (auto* player = reinterpret_cast<void*(*)(void*)>(self.localPlayer)(client)) {
        Scope skinScope(skinClient, client);
        reinterpret_cast<void(*)(void*)>(self.skinTick)(client);
        if (reinterpret_cast<void*(*)(void*)>(self.localPlayer)(client) == player)
            reinterpret_cast<void(*)(void*)>(self.playerAnimation)(player);
    }
    // Reborrow after the native callback, whose client refresh can replace render owners.
    auto* renderer = reinterpret_cast<void*(*)(void*)>(self.clientLevel)(client);
    if (!renderer) return;
    if (auto* camera = reinterpret_cast<void*(*)(void*)>(self.skyCamera)(renderer)) {
        if (auto* dimension = field<void*>(camera, self.cameraDimension))
            reinterpret_cast<void(*)(void*, void*)>(self.skyRebind)(camera, dimension);
    }
    reinterpret_cast<void(*)(void*)>(self.markChunks)(renderer);
}

void ResourceReload::State::install(Signatures& signatures, HookManager& hooks, GameUpdate& update) {
    if (installed.load(std::memory_order_acquire)) return;
    const auto resolve = [&](const char* name) { return signatures.resolve(name); };
    const auto hot = [&](const char* name) { return signatures.resolve(std::string("HotReload_") + name); };
    busyEntry = resolve("MinecraftGame_isResourcePackReloading");
    tasksReady = hot("TasksReady");
    changeEntry = hot("ChangeEntry");
    packReload = hot("PackReload");
    selectionRead = resolve("ResourceSource_StackInputWitness");
    selectionDelete = resolve("ResourceSource_StackDeletingDestroy");
    setStack = resolve("ResourcePackManager_setStack");
    applyStack = resolve("ResourceSource_ApplyStacksWitness");
    repositoryGetter = resolve("MinecraftGame_getResourcePackRepository");
    refreshRepository = resolve("ResourcePackRepository_refreshPacks");
    textureTable = hot("TextureTable");
    skinTable = hot("SkinTable");
    finishTable = hot("FinishTable");
    finalClientTable = hot("FinalClientTable");
    blockRegistry = hot("BlockGraphicsRegistry");
    blockUvClear = hot("BlockUvCacheClear");
    blockUvRefresh = hot("BlockUvRefresh");
    itemClear = hot("ItemCacheClear");
    clearMeshes = hot("ClientClearMeshes");
    localPlayer = resolve("ClientInstance_getLocalPlayerForFishing");
    skinTick = hot("ClientSkinTick");
    playerAnimation = hot("PlayerAnimationReload");
    clientLevel = hot("ClientLevelGetter");
    skyCamera = hot("SkyCameraGetter");
    skyRebind = hot("RebindSkyTextures");
    markChunks = hot("MarkVisibleChunks");
    clients.install(signatures);
    const auto changedEntry = resolve("MinecraftGame_onActiveResourcePacksChanged");
    const auto finishEntry = hot("Finish");
    const auto invokeEntry = hot("FinishInvoke");
    const auto constructEntry = hot("FinishConstruct");
    const auto cacheEntry = hot("CacheQuery");
    const auto atlasEntry = hot("AtlasReuse");
    const auto materialEntry = hot("MaterialGroupLoad");
    const auto uploadEntry = hot("MemoryTextureUpload");
    const auto unloadEntry = hot("UnloadTexture");
    const auto imageEntry = hot("EraseTextureImage");
    const auto backendEntry = hot("InvalidateTextureBackend");
    const auto clientEntry = hot("FinalClientInvoke");
    const auto skinEntry = hot("InitializeClientSkin");
    const auto skinLookup = hot("SkinLookup"), skinUpload = hot("SkinUpload");
    const auto& image = signatures.image();
    if (image.pageAddress(constructEntry + 8, constructEntry + 12) != finishTable)
        throw Error("game_signature", "资源重载完成回调的构造虚表已变化");
    const auto callReturn = [&](uintptr_t parent, size_t offset, uintptr_t target) {
        if (image.branch(parent + offset) != target) throw Error("game_signature", "资源重载调用关系已变化");
        return parent + offset + 4;
    };
    callReturn(changeEntry, abi::HotReload_ChangeEntryCallOffset, changedEntry);
    callReturn(changedEntry, abi::HotReload_FinishCallOffset, finishEntry);
    callReturn(changedEntry, abi::HotReload_CacheQueryCallOffset, cacheEntry);
    const auto keep = image.instruction(hot("PreparationActive"));
    if ((keep & 0xffc003ffU) != 0x39400000U) throw Error("game_signature", "资源转服标志读取布局已变化");
    keepFlag = (keep >> 10U) & 0xfffU;
    constexpr size_t finishReloadUiCallOffset = 0x578U;
    const uint32_t uiVtableLoad = image.instruction(finishEntry + finishReloadUiCallOffset);
    const uint32_t uiSlotLoad = image.instruction(finishEntry + finishReloadUiCallOffset + 4);
    const uint32_t uiThisMove = image.instruction(finishEntry + finishReloadUiCallOffset + 8);
    const uint32_t uiBranch = image.instruction(finishEntry + finishReloadUiCallOffset + 12);
    if (uiVtableLoad != 0xf9400288U || (uiSlotLoad & 0xffc003ffU) != 0xf9400108U ||
        uiThisMove != 0xaa1403e0U || uiBranch != 0xd63f0100U)
        throw Error("game_signature", "资源重载UI刷新虚表调用布局已变化");
    reloadUiVtableOffset = ((uiSlotLoad >> 10U) & 0xfffU) * 8U;
    hookManager = &hooks;
    const auto dimensionWitness = hot("SkyDimensionWitness");
    const auto dimensionStore = image.instruction(dimensionWitness + 0x9c);
    const auto dimensionLoad = image.instruction(dimensionWitness + 0x2c);
    if ((dimensionStore & 0xffc003ffU) != 0xf9000260U || (dimensionLoad & 0xffc003ffU) != 0xf9400000U ||
        ((dimensionLoad ^ dimensionStore) & 0x003ffc00U)) throw Error("game_signature", "天空维度字段布局已变化");
    cameraDimension = ((dimensionStore >> 10U) & 0xfffU) * 8;
    atlasReturns = {callReturn(hot("TerrainTask"), abi::HotReload_TerrainReuseCallOffset, atlasEntry),
        callReturn(hot("ItemTask"), abi::HotReload_ItemReuseCallOffset, atlasEntry)};
    materialReturns = {callReturn(hot("MaterialPhase"), 0xe8, materialEntry), callReturn(hot("MaterialPhase"), 0x3bc, materialEntry)};
    const std::array<uintptr_t, 6> parents{hot("TextureReload"), hot("TexturePrepare"), hot("TexturePrepare"),
        hot("TextureReloadAlternative"), hot("TextureReload"), hot("TextureUnloadAll")};
    const std::array<size_t, 6> unloadOffsets{abi::HotReload_RawTextureUnloadCallOffset, abi::HotReload_PrepareUnloadFirstCallOffset,
        abi::HotReload_PrepareUnloadSecondCallOffset, abi::HotReload_AlternativeUnloadCallOffset, abi::HotReload_BulkUnloadCallOffset, abi::HotReload_AllUnloadCallOffset};
    const std::array<size_t, 6> imageOffsets{abi::HotReload_RawImageEraseCallOffset, abi::HotReload_PrepareImageFirstCallOffset,
        abi::HotReload_PrepareImageSecondCallOffset, abi::HotReload_AlternativeImageCallOffset, abi::HotReload_BulkImageCallOffset, abi::HotReload_AllImageCallOffset};
    const std::array<size_t, 6> backendOffsets{abi::HotReload_RawBackendInvalidateCallOffset, abi::HotReload_PrepareBackendFirstCallOffset,
        abi::HotReload_PrepareBackendSecondCallOffset, abi::HotReload_AlternativeBackendCallOffset, abi::HotReload_BulkBackendCallOffset, abi::HotReload_AllBackendCallOffset};
    for (size_t i = 0; i < parents.size(); ++i) {
        unloadReturns[i] = callReturn(parents[i], unloadOffsets[i], unloadEntry);
        imageReturns[i] = callReturn(parents[i], imageOffsets[i], imageEntry);
        backendReturns[i] = callReturn(parents[i], backendOffsets[i], backendEntry);
    }
    render.install(signatures, hooks);
    instance = this;
    hooks.install(uploadEntry, reinterpret_cast<void*>(upload), &uploadOriginal);
    hooks.instrument(skinLookup, reinterpret_cast<void*>(observeSkin));
    hooks.instrument(skinUpload, reinterpret_cast<void*>(observeSkin));
    hooks.install(cacheEntry, reinterpret_cast<void*>(cacheValid), &cacheOriginal);
    hooks.install(atlasEntry, reinterpret_cast<void*>(reuseAtlas), &atlasOriginal);
    hooks.install(materialEntry, reinterpret_cast<void*>(loadMaterials), &materialOriginal);
    hooks.install(unloadEntry, reinterpret_cast<void*>(unload), &unloadOriginal);
    hooks.install(imageEntry, reinterpret_cast<void*>(eraseImage), &imageOriginal);
    hooks.install(backendEntry, reinterpret_cast<void*>(invalidateBackend), &backendOriginal);
    hooks.install(changedEntry, reinterpret_cast<void*>(changed), &changedOriginal);
    hooks.install(finishEntry, reinterpret_cast<void*>(finish), &finishOriginal);
    hooks.install(invokeEntry, reinterpret_cast<void*>(invokeFinish), &invokeOriginal);
    hooks.install(clientEntry, reinterpret_cast<void*>(finalClient), &clientOriginal);
    hooks.install(skinEntry, reinterpret_cast<void*>(initializeSkin), &skinOriginal);
    update.observe({}, [this](void* game) { tick(game); });
    installed.store(true, std::memory_order_release);
}

}
