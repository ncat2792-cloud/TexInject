#include "GameUpdate.h"

namespace infinite::game {
namespace {

GameUpdate* update = nullptr;
thread_local bool inside = false;

// Verified 3.10.5 MinecraftGame::updateImpl ScopedItemRegistry binding from mItemRegistry (+0x7f8).
constexpr size_t itemRegistryOffset = 0x7f8;
constexpr size_t scopedItemRegistryBytes = 24;
constexpr ptrdiff_t registryPtrLoadOffset = 0x68;
constexpr ptrdiff_t registryCtrlLoadOffset = 0x6c;
constexpr ptrdiff_t registryBindCallOffset = 0x90;
constexpr ptrdiff_t registryUnbindCallOffset = 0x1c94;
constexpr ptrdiff_t registryUnbindAltOffset = 0x23c8;
constexpr uint32_t expectedRegistryPtrLoad = 0xf943fe69U;  // ldr x9, [x19, #0x7f8]
constexpr uint32_t expectedRegistryCtrlLoad = 0xf9440268U; // ldr x8, [x19, #0x800]

struct ItemRegistryScope {
    alignas(8) unsigned char storage[scopedItemRegistryBytes]{};
    uintptr_t unbind = 0;
    ItemRegistryScope(void* game, uintptr_t bind, uintptr_t unbindFn) {
        if (!game || !bind) return;
        const void* registryRef = static_cast<const unsigned char*>(game) + itemRegistryOffset;
        reinterpret_cast<void(*)(void*, const void*)>(bind)(storage, registryRef);
        unbind = unbindFn;
    }
    ~ItemRegistryScope() {
        if (unbind) reinterpret_cast<void(*)(void*)>(unbind)(storage);
    }
    ItemRegistryScope(const ItemRegistryScope&) = delete;
    ItemRegistryScope& operator=(const ItemRegistryScope&) = delete;
};

void updateHook(void* game) { update->dispatch(game); }

}

bool GameUpdate::active() { return inside; }

void GameUpdate::install(Signatures& signatures, HookManager& hooks) {
    const uintptr_t entry = signatures.resolve("MinecraftGame_updateImpl");
    const Image& image = signatures.image();
    if (image.contains(entry, registryUnbindAltOffset + sizeof(uint32_t))) {
        const uintptr_t bind = image.branch(entry + registryBindCallOffset);
        const uintptr_t unbind = image.branch(entry + registryUnbindCallOffset);
        if (image.instruction(entry + registryPtrLoadOffset) != expectedRegistryPtrLoad ||
            image.instruction(entry + registryCtrlLoadOffset) != expectedRegistryCtrlLoad ||
            !bind || !unbind || unbind != image.branch(entry + registryUnbindAltOffset)) {
            throw Error("game_signature", "物品注册表作用域入口已变化");
        }
        bindItemRegistry = bind;
        unbindItemRegistry = unbind;
    }
    update = this;
    hooks.install(entry, reinterpret_cast<void*>(updateHook), &original);
    installed.store(true, std::memory_order_release);
}

void GameUpdate::observe(Callback before, Callback after) {
    std::lock_guard lock(registration);
    auto next = std::make_shared<std::vector<Observer>>(*std::atomic_load(&observers));
    next->push_back({std::move(before), std::move(after)});
    std::atomic_store(&observers, std::shared_ptr<const std::vector<Observer>>(std::move(next)));
}

Json GameUpdate::read(std::function<Json(void*)> capture, std::chrono::milliseconds timeout) {
    return submit(std::move(capture), timeout, false);
}

Json GameUpdate::write(std::function<Json(void*)> operation, std::chrono::milliseconds timeout) {
    return submit(std::move(operation), timeout, true);
}

Json GameUpdate::submit(std::function<Json(void*)> operation, std::chrono::milliseconds timeout, bool completeStarted) {
    if (!installed.load(std::memory_order_acquire)) throw Error("game_update", "游戏更新入口尚未安装");
    auto request = std::make_shared<Request>();
    request->capture = std::packaged_task<Json(void*)>(std::move(operation));
    request->deadline = std::chrono::steady_clock::now() + timeout;
    std::future<Json> result = request->capture.get_future();
    {
        std::lock_guard lock(queue);
        pending.push_back(request);
    }
    if (result.wait_until(request->deadline) == std::future_status::ready) return result.get();
    Request::State expected = Request::State::Queued;
    const bool cancelled = request->state.compare_exchange_strong(expected, Request::State::Cancelled);
    if (!cancelled && completeStarted && expected == Request::State::Running) return result.get();
    {
        std::lock_guard lock(queue);
        std::erase(pending, request);
    }
    throw Error("game_update_timeout", "等待游戏更新超时");
}

void GameUpdate::dispatch(void* game) {
    const auto native = reinterpret_cast<void(*)(void*)>(__atomic_load_n(&original, __ATOMIC_ACQUIRE));
    if (inside || !installed.load(std::memory_order_acquire)) { native(game); return; }
    struct Scope {
        Scope() { inside = true; }
        ~Scope() { inside = false; }
    } scope;
    const auto callbacks = std::atomic_load(&observers);
    {
        ItemRegistryScope registryScope(game, bindItemRegistry, unbindItemRegistry);
        for (const Observer& observer : *callbacks) {
            if (observer.before) observer.before(game);
        }
    }
    native(game);
    {
        ItemRegistryScope registryScope(game, bindItemRegistry, unbindItemRegistry);
        for (const Observer& observer : *callbacks) {
            if (observer.after) observer.after(game);
        }
        std::deque<std::shared_ptr<Request>> ready;
        {
            std::lock_guard lock(queue);
            ready.swap(pending);
        }
        for (const auto& request : ready) {
            if (std::chrono::steady_clock::now() >= request->deadline) continue;
            Request::State expected = Request::State::Queued;
            if (!request->state.compare_exchange_strong(expected, Request::State::Running)) continue;
            request->capture(game);
        }
    }
    updates.fetch_add(1, std::memory_order_relaxed);
}

Json GameUpdate::status() const {
    auto result = object();
    cJSON_AddBoolToObject(result.get(), "installed", installed.load(std::memory_order_acquire));
    setString(result.get(), "updates", std::to_string(updates.load(std::memory_order_relaxed)));
    return result;
}

}
