#include "WorldRender.h"

namespace infinite::game {
namespace {
WorldRender* render = nullptr;
thread_local unsigned depth = 0;

void* renderHook(void* renderer, void* context, void* frame) {
    return render->dispatch(renderer, context, frame);
}
}

void WorldRender::install(Signatures& signatures, HookManager& hooks) {
    const auto entry = signatures.resolve("Level_Render_Hook");
    render = this;
    hooks.install(entry, reinterpret_cast<void*>(renderHook), &original);
    installed.store(true, std::memory_order_release);
}

void* WorldRender::dispatch(void* renderer, void* context, void* frame) {
    const auto native = reinterpret_cast<void*(*)(void*, void*, void*)>(__atomic_load_n(&original, __ATOMIC_ACQUIRE));
    if (!installed.load(std::memory_order_acquire)) return native(renderer, context, frame);
    struct Scope {
        Scope() { ++depth; }
        ~Scope() { --depth; }
    } scope;
    if (depth == 1 && beforeDraw) beforeDraw();
    auto* result = native(renderer, context, frame);
    if (depth == 1) {
        frames.fetch_add(1, std::memory_order_release);
        if (afterDraw) afterDraw();
    }
    return result;
}

}
