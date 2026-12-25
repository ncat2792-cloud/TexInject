#include "ResourceReloadState.h"
#include "generated/Layout.h"
#include <algorithm>
#include <android/log.h>

namespace infinite::game {

using resource_reload::Phase;
using resource_reload::ReloadRun;
using resource_reload::Scope;

namespace {

bool contains(const std::vector<PackIdentity>& identities, const std::optional<PackIdentity>& identity) {
    return identity && std::find(identities.begin(), identities.end(), *identity) != identities.end();
}

bool globalMatches(const std::vector<PackEntry>& entries, const ResourceSelection& selection) {
    for (const auto& id : selection.enabled) {
        if (std::count_if(entries.begin(), entries.end(), [&](const auto& entry) { return entry.identity == id; }) != 1)
            return false;
    }
    return std::none_of(entries.begin(), entries.end(), [&](const auto& entry) {
        return contains(selection.managed, entry.identity) && !contains(selection.enabled, entry.identity);
    });
}

bool sameForeign(std::vector<PackEntry> previous, std::vector<PackEntry> next, const ResourceSelection& selection) {
    const auto managed = [&](const auto& entry) { return contains(selection.managed, entry.identity); };
    std::erase_if(previous, managed);
    std::erase_if(next, managed);
    return previous.size() == next.size() && std::equal(previous.begin(), previous.end(), next.begin(),
        [](const auto& a, const auto& b) { return a.pack == b.pack && a.subpack == b.subpack; });
}

void applyStackUnblocked(ReloadRun& run, void* game, void* manager, uintptr_t applyStack) {
    // While in a world, MinecraftGame sets gameBusyOffset bit 0, causing ResourcePackManager::applyStack
    // to abort at listener->vtable[3]. Clear bit 0 only until changed() runs (which restores it before
    // _onActiveResourcePacksChanged inspects game+0x588) and unconditionally restore on scope exit.
    auto* busyByte = reinterpret_cast<uint8_t*>(
        reinterpret_cast<uintptr_t>(game) + abi::ResourceReload_gameBusyOffset);
    const uint8_t saved = __atomic_load_n(busyByte, __ATOMIC_ACQUIRE);
    struct Restore {
        ReloadRun& target;
        ~Restore() { target.restoreBusy(); }
    } guard{run};
    if (saved & 1U) {
        run.busyByte = busyByte;
        run.savedBusy = saved;
        __atomic_store_n(busyByte, static_cast<uint8_t>(saved & ~uint8_t{1U}), __ATOMIC_RELEASE);
    }
    reinterpret_cast<void(*)(void*)>(applyStack)(manager);
}

const char* label(Phase phase) {
    switch (phase) {
    case Phase::Queued:
    case Phase::Pending: return "pending_game_update";
    case Phase::Publishing: return "publishing_resource_stack";
    case Phase::Reloading: return "reloading_resources";
    case Phase::Draining: return "waiting_native_completion";
    case Phase::Finished: return "finished";
    case Phase::Cancelled: return "cancelled";
    case Phase::Failed: return "failed";
    }
    return "failed";
}

}

ResourceReload::State* ResourceReload::State::instance = nullptr;

thread_local ReloadRun* ResourceReload::State::dispatching = nullptr;

std::vector<PackEntry> ResourceReload::State::active(void* manager) const {
    return stacks.entries(field<void*>(manager, abi::ResourceSource_lookupActiveStackOffset));
}

bool ResourceReload::State::ready(void* game) const {
    const auto group = field<void*>(game, abi::HotReload_TaskGroupOffset);
    return !reinterpret_cast<bool(*)(void*)>(busyEntry)(game) && group &&
        reinterpret_cast<bool(*)(void*)>(tasksReady)(group);
}

void* ResourceReload::State::level(void* game) const {
    auto* client = clients.primary(game);
    return client ? clients.level(client) : nullptr;
}

void ResourceReload::State::end(ReloadRun& run, Phase phase) {
    stacks.endLooseTextureReload();
    std::atomic_store(&run.textures, std::shared_ptr<const RetainedTextures>{});
    if (phase == Phase::Finished) {
        run.finishedFrame = render.completedFrames();
        iconRevision.fetch_add(1, std::memory_order_release);
    }
    run.phase.store(phase, std::memory_order_release);
}

bool ResourceReload::State::publish(ReloadRun& run, void* game, void* manager) {
    auto candidate = reinterpret_cast<EngineSelection(*)(void*)>(selectionRead)(game);
    struct Owner {
        EngineSelection& selection;
        uintptr_t release;
        ~Owner() { if (selection.value) reinterpret_cast<void(*)(void*)>(release)(selection.value); }
    } owner{candidate, selectionDelete};
    const auto entries = stacks.entries(candidate.value);
    if (!globalMatches(entries, *run.selection)) {
        if (!run.discovered) {
            auto* repository = reinterpret_cast<void*(*)(void*)>(repositoryGetter)(game);
            if (!repository) throw Error("resource_reload", "资源包仓库尚未创建");
            reinterpret_cast<void(*)(void*)>(refreshRepository)(repository);
            run.discovered = true;
        }
        run.nextDiscovery = std::chrono::steady_clock::now() + std::chrono::seconds(1);
        return false;
    }
    const auto old = stacks.entries(field<void*>(manager, abi::ResourceSource_stackGlobalSlotOffset));
    if (!sameForeign(old, entries, *run.selection)) throw Error("resource_reload", "游戏临时资源包在选择过程中发生变化");
    reinterpret_cast<bool(*)(void*, void**, int)>(setStack)(manager, &candidate.value, abi::ResourceReload_publicationStackType);
    if (candidate.value) {
        reinterpret_cast<void(*)(void*)>(selectionDelete)(candidate.value);
        candidate.value = nullptr;
    }
    run.submitted = true;
    if (!run.entered.load(std::memory_order_acquire)) {
        applyStackUnblocked(run, game, manager, applyStack);
    }
    return true;
}

void ResourceReload::State::tick(void* game) {
    ++updateTick;
    if (!reloadUiEntry && reloadUiVtableOffset && hookManager) {
        const uintptr_t entry = field<uintptr_t>(field<void*>(game, 0), reloadUiVtableOffset);
        if (entry) {
            hookManager->install(entry, reinterpret_cast<void*>(handleReloadUi), &reloadUiOriginal);
            reloadUiEntry = entry;
        }
    }
    const auto run = std::atomic_load(&current);
    if (!run || run->phase.load(std::memory_order_acquire) >= Phase::Finished) return;
    {
        std::lock_guard lock(control);
        if (run->phase.load() >= Phase::Finished) return;
        if (run->phase.load() == Phase::Queued) run->phase.store(Phase::Pending, std::memory_order_release);
    }
    try { source.authentication.publishResources(run->selection->session, [] {}); }
    catch (const Error&) { run->cancelled.store(true, std::memory_order_release); }
    try {
        const auto now = std::chrono::steady_clock::now();
        const bool loading = run->scheduled.load(std::memory_order_acquire);
        if (worlds.revision() != run->worldRevision) {
            run->error.store("native_world_changed", std::memory_order_release);
            if (loading && !run->completed.load(std::memory_order_acquire))
                run->phase.store(Phase::Draining, std::memory_order_release);
            else end(*run, Phase::Failed);
            return;
        }
        if (loading) {
            if (run->game != game || stacks.manager(game) != run->manager) {
                run->error.store("native_resource_owner_changed", std::memory_order_release);
                end(*run, Phase::Failed);
                return;
            }
            const bool timeout = now - run->dispatched > std::chrono::seconds(180);
            if (timeout) {
                run->error.store("native_reload_timeout", std::memory_order_release);
                end(*run, Phase::Failed);
                return;
            }
            if (!run->completed.load(std::memory_order_acquire)) return;
            if (updateTick < run->earliestCompletion || !ready(game)) return;
            const auto entries = active(run->manager);
            if (!stacks.matches(entries, *run->selection)) run->error.store("native_resource_stack_changed", std::memory_order_release);
            else {
                for (size_t i = 0; i < run->packs.size(); ++i) {
                    if (entries[i].pack != run->packs[i]) run->error.store("native_resource_owner_changed", std::memory_order_release);
                }
            }
            if (level(game) != run->level) run->error.store("native_world_changed", std::memory_order_release);
            // Main-menu reloads have no active level/client render targets, so only require world receipts in-game.
            if (run->level && (!run->clients.load() || run->categories.load() != 15 ||
                !atlasesChanged(*run) || !run->blockUvs.load()))
                run->error.store("native_render_resources_incomplete", std::memory_order_release);
            const Phase finalPhase = run->error.load()[0] ? Phase::Failed :
                (run->cancelled.load() || !source.enabled() ? Phase::Cancelled : Phase::Finished);
            if (finalPhase == Phase::Failed) {
                __android_log_print(ANDROID_LOG_WARN, "InfiniteReload",
                    "failed reason=%s level=%d clients=%u categories=%u atlasMask=%u atlasesChanged=%d blockUvs=%d",
                    run->error.load(), run->level ? 1 : 0, run->clients.load(), run->categories.load(),
                    run->atlasMask.load(), atlasesChanged(*run) ? 1 : 0, run->blockUvs.load() ? 1 : 0);
            }
            if (finalPhase == Phase::Finished) {
                const auto global = stacks.entries(field<void*>(run->manager, abi::ResourceSource_stackGlobalSlotOffset));
                if (globalMatches(global, *run->selection)) pendingPublication.store(false, std::memory_order_release);
                publishedExclusions = stacks.exclusionsRevision();
            }
            end(*run, finalPhase);
            return;
        }
        if (run->cancelled.load() || !source.enabled()) { end(*run, Phase::Cancelled); return; }
        if (now - run->queued > std::chrono::seconds(60)) {
            run->error.store(run->submitted ? "native_resource_stack_not_published" : "native_reload_timeout", std::memory_order_release);
            end(*run, Phase::Failed);
            return;
        }
        if (now < run->nextDiscovery || !ready(game)) return;
        auto* manager = stacks.manager(game);
        if (run->submitted && (run->game != game || run->manager != manager)) {
            run->error.store("native_resource_owner_changed", std::memory_order_release);
            end(*run, Phase::Failed);
            return;
        }
        run->game = game;
        run->manager = manager;
        run->cache = field<void*>(game, abi::HotReload_CacheOffset);
        run->atlases = {field<void*>(game, abi::HotReload_TerrainAtlasOffset), field<void*>(game, abi::HotReload_ItemAtlasOffset)};
        run->dispatched = now;
        Scope dispatch(dispatching, run.get());
        run->level = level(game);
        const auto global = stacks.entries(field<void*>(manager, abi::ResourceSource_stackGlobalSlotOffset));
        const bool exclusionsChanged = stacks.exclusionsRevision() != publishedExclusions;
        const bool activeMatches = stacks.matches(active(manager), *run->selection);
        const bool globalOk = globalMatches(global, *run->selection);
        const bool switchStack = !activeMatches || (run->selectionChanged && !globalOk) || exclusionsChanged;
        if (switchStack) {
            run->phase.store(Phase::Publishing, std::memory_order_release);
            if (!run->submitted && (!globalOk || run->selectionChanged || exclusionsChanged)) {
                if (!publish(*run, game, manager)) {
                    run->phase.store(Phase::Pending, std::memory_order_release);
                    return;
                }
            } else if (!activeMatches || exclusionsChanged) {
                run->submitted = true;
                applyStackUnblocked(*run, game, manager, applyStack);
            }
            if (!run->entered.load() && !stacks.matches(active(manager), *run->selection)) {
                run->nextDiscovery = now + std::chrono::milliseconds(750);
                run->phase.store(Phase::Pending, std::memory_order_release);
                return;
            }
        }
        if (!run->entered.load()) reinterpret_cast<void(*)(void*, void*)>(changeEntry)(game, manager);
        if (!run->scheduled.load(std::memory_order_acquire)) {
            if (!run->error.load()[0]) run->error.store("native_full_reload_not_scheduled", std::memory_order_release);
            end(*run, Phase::Failed);
        } else {
            run->earliestCompletion = updateTick + 2;
            run->phase.store(Phase::Reloading, std::memory_order_release);
        }
    } catch (const Error&) {
        run->error.store("native_reload_exception", std::memory_order_release);
        if (run->scheduled.load() && !run->completed.load()) run->phase.store(Phase::Draining, std::memory_order_release);
        else end(*run, Phase::Failed);
    }
}

ResourceReload::ResourceReload(ResourceSource& source, ResourceStack& stacks, WorldRender& render, WorldSession& worlds,
    GameClient& clients) : state(std::make_unique<State>(source, stacks, render, worlds, clients)) {}
ResourceReload::~ResourceReload() = default;

void ResourceReload::install(Signatures& signatures, HookManager& hooks, GameUpdate& update) {
    std::lock_guard lock(state->control);
    try { state->install(signatures, hooks, update); state->installationError.clear(); }
    catch (const Error& error) { state->installationError = error.what(); throw; }
}

bool ResourceReload::busy() const {
    const auto run = std::atomic_load(&state->current);
    return run && run->phase.load(std::memory_order_acquire) < Phase::Finished;
}

Json ResourceReload::request(resource::PackLibrary& library) {
    std::lock_guard lock(state->control);
    if (!state->installed.load(std::memory_order_acquire)) throw Error("resource_reload", "资源重载入口尚未安装 " + state->installationError);
    if (!state->source.enabled()) throw Error("resource_reload", "资源启动尚未完成");
    if (busy()) throw Error("resource_reload_busy", "资源重载正在进行");
    const std::shared_ptr<const ResourceSelection> previous = state->source.snapshot();
    state->source.prepare(library);
    auto run = std::make_shared<ReloadRun>();
    run->number = ++state->sequence;
    run->worldRevision = state->worlds.revision();
    run->selection = state->source.snapshot();
    const bool changed = !previous || previous->enabled != run->selection->enabled;
    if (changed) state->pendingPublication.store(true, std::memory_order_release);
    run->selectionChanged = changed || state->pendingPublication.load(std::memory_order_acquire);
    state->stacks.prepareLooseTextures(run->selection);
    state->source.authentication.publishResources(run->selection->session, [&] {
        std::atomic_store(&state->current, run);
    });
    auto result = object();
    setString(result.get(), "request", std::to_string(run->number));
    return result;
}

void ResourceReload::cancel(const std::string& request) {
    if (const auto run = std::atomic_load(&state->current); run && std::to_string(run->number) == request)
        run->cancelled.store(true, std::memory_order_release);
}

Json ResourceReload::status() const {
    std::lock_guard lock(state->control);
    const auto run = std::atomic_load(&state->current);
    if (run && run->phase.load(std::memory_order_acquire) == Phase::Queued) {
        if (run->cancelled.load()) state->end(*run, Phase::Cancelled);
        else if (std::chrono::steady_clock::now() - run->queued > std::chrono::seconds(8)) {
            run->error.store("game_update_not_observed", std::memory_order_release);
            state->end(*run, Phase::Failed);
        }
    }
    auto result = object();
    cJSON_AddBoolToObject(result.get(), "installed", state->installed.load(std::memory_order_acquire));
    cJSON_AddNumberToObject(result.get(), "iconRevision", static_cast<double>(iconRevision()));
    setString(result.get(), "state", run ? label(run->phase.load(std::memory_order_acquire)) : "idle");
    setString(result.get(), "request", run ? std::to_string(run->number) : "0");
    setString(result.get(), "reason", run ? run->error.load(std::memory_order_acquire) : state->installationError);
    cJSON_AddBoolToObject(result.get(), "busy", busy());
    const auto frames = run && run->phase.load(std::memory_order_acquire) == Phase::Finished
        ? std::min<uint64_t>(2, state->render.completedFrames() - run->finishedFrame) : 0;
    cJSON_AddNumberToObject(result.get(), "sceneFrames", frames);
    if (run) {
        cJSON_AddBoolToObject(result.get(), "finishScheduled", run->scheduled.load(std::memory_order_acquire));
        cJSON_AddBoolToObject(result.get(), "finishCompleted", run->completed.load(std::memory_order_acquire));
        cJSON_AddNumberToObject(result.get(), "refreshedCategories", run->categories.load());
        cJSON_AddNumberToObject(result.get(), "rebuiltAtlasMask", run->atlasMask.load());
        cJSON_AddBoolToObject(result.get(), "menuReload", run->scheduled.load(std::memory_order_acquire) && !run->level);
    }
    return result;
}

uint64_t ResourceReload::iconRevision() const {
    return state->iconRevision.load(std::memory_order_acquire);
}

Json ResourceReload::scriptStatus() const {
    const auto snapshot = status();
    const auto phase = stringField(snapshot.get(), "state");
    auto result = object();
    cJSON_AddBoolToObject(result.get(), "ready", true);
    cJSON_AddBoolToObject(result.get(), "installed", cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(snapshot.get(), "installed")));
    setString(result.get(), "requestId", stringField(snapshot.get(), "request"));
    setString(result.get(), "state", phase == "publishing_resource_stack" ? "dispatching" : phase);
    cJSON_AddBoolToObject(result.get(), "nativeCompletionObserved", cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(snapshot.get(), "finishCompleted")));
    cJSON_AddBoolToObject(result.get(), "menuReload", cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(snapshot.get(), "menuReload")));
    cJSON_AddNumberToObject(result.get(), "sceneFrames", cJSON_GetObjectItemCaseSensitive(snapshot.get(), "sceneFrames")->valuedouble);
    if (phase == "failed" || !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(snapshot.get(), "installed")))
        setString(result.get(), "reason", stringField(snapshot.get(), "reason"));
    else cJSON_AddNullToObject(result.get(), "reason");
    return result;
}

}
