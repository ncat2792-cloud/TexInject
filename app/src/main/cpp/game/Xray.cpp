#include "Xray.h"
#include "EngineTypes.h"
#include "generated/Layout.h"
#include <elf.h>

namespace infinite::game {
namespace {
constexpr uintptr_t staticRenderLayerOffset = 0x54;
constexpr size_t staticRenderLayerBytes = 0x54;
constexpr uint32_t prologueStp = 0xa9be7bfdU;
constexpr uint32_t prologueStp2 = 0xa9014ff4U;
constexpr uint32_t loadRenderLayer = 0x3944c668U;
constexpr uint32_t selectLayer = 0x1a800100U;
constexpr uint32_t returnInstruction = 0xd65f03c0U;
constexpr int hiddenRenderLayer = 16;

// Verify the 0-arg BlockLegacy::getRenderLayer() overload directly adjacent to slot-142 getRenderLayer().
// Block::getRenderLayer() calls this overload during BlockTessellator face occlusion checks.
bool matchesStaticRenderLayer(const Image& image, uintptr_t virtualEntry, uintptr_t staticEntry) {
    if (!image.contains(staticEntry, staticRenderLayerBytes, PF_R | PF_X)) return false;
    if (image.instruction(staticEntry) != prologueStp || image.instruction(staticEntry + 4) != prologueStp2) return false;
    if (image.instruction(staticEntry + 0x24) != loadRenderLayer || image.instruction(staticEntry + 0x2c) != selectLayer) return false;
    if (image.instruction(staticEntry + 0x38) != returnInstruction || image.instruction(staticEntry + 0x50) != returnInstruction) return false;
    return image.branch(virtualEntry + 0x10) == image.branch(staticEntry + 0x10) &&
        image.branch(virtualEntry + 0x20) == image.branch(staticEntry + 0x20);
}
}

Xray* Xray::instance = nullptr;

void Xray::install(Signatures& signatures, HookManager& hooks) {
    const uintptr_t entry = signatures.resolve("BlockLegacy_getRenderLayer");
    instance = this;
    hooks.install(entry, reinterpret_cast<void*>(renderLayer), &original);
    const uintptr_t staticEntry = entry + staticRenderLayerOffset;
    if (matchesStaticRenderLayer(signatures.image(), entry, staticEntry)) {
        hooks.install(staticEntry, reinterpret_cast<void*>(staticRenderLayer), &staticOriginal);
    }
    installed.store(true, std::memory_order_release);
}

bool Xray::preserve(std::string_view name, bool showCommon) {
    if (name.starts_with("tile.")) name.remove_prefix(5);
    if (name.starts_with("minecraft:")) name.remove_prefix(10);
    if (!showCommon && name.find("ore") != name.npos &&
        (name.find("coal") != name.npos || name.find("copper") != name.npos)) {
        return false;
    }
    for (const char* part : {"ore", "lava", "water", "portal", "ancient_debris", "command_block",
        "structure_block", "bedrock", "border_block", "amethyst"}) {
        if (name.find(part) != name.npos) return true;
    }
    return name == "allow" || name == "deny";
}

Json Xray::schema() {
    return OreOutline::schema();
}

int Xray::renderLayer(void* block, void* a, void* b, void* c) {
    Xray& self = *instance;
    if (self.transparentActive.load(std::memory_order_acquire) && self.authentication.authorized() &&
        !preserve(stringView(field<EngineString>(block, abi::BlockLegacy_nameOffset)),
                  self.showCommonActive.load(std::memory_order_acquire))) {
        return hiddenRenderLayer;
    }
    return reinterpret_cast<int(*)(void*, void*, void*, void*)>(
        __atomic_load_n(&self.original, __ATOMIC_ACQUIRE))(block, a, b, c);
}

int Xray::staticRenderLayer(void* block) {
    Xray& self = *instance;
    if (self.transparentActive.load(std::memory_order_acquire) && self.authentication.authorized() &&
        !preserve(stringView(field<EngineString>(block, abi::BlockLegacy_nameOffset)),
                  self.showCommonActive.load(std::memory_order_acquire))) {
        return hiddenRenderLayer;
    }
    return reinterpret_cast<int(*)(void*)>(__atomic_load_n(&self.staticOriginal, __ATOMIC_ACQUIRE))(block);
}

void Xray::syncFlags() {
    const bool active = enabled.load(std::memory_order_acquire);
    const bool nextTransparent = active && outline.usesTransparent();
    const bool nextShowCommon = outline.showCommonOres();
    const bool prevTransparent = transparentActive.exchange(nextTransparent, std::memory_order_acq_rel);
    const bool prevShowCommon = showCommonActive.exchange(nextShowCommon, std::memory_order_acq_rel);
    if (prevTransparent != nextTransparent || (nextTransparent && prevShowCommon != nextShowCommon)) {
        rebuildPending.store(true, std::memory_order_release);
    }
}

bool Xray::consumeRebuildRequest() {
    return rebuildPending.exchange(false, std::memory_order_acq_rel);
}

void Xray::setEnabled(bool value, bool outlineReady) {
    if (value) {
        if (outline.usesTransparent() && !installed.load(std::memory_order_acquire))
            throw Error("feature_unavailable", "矿物透视入口不可用");
        if (outline.usesOutline() && !outlineReady)
            throw Error("feature_unavailable", "矿物轮廓需要世界方块读取和渲染入口");
    }
    enabled.store(value, std::memory_order_release);
    if (value) {
        std::lock_guard lock(errorMutex);
        lastRenderError.clear();
    }
    syncFlags();
    if (!value) outline.clear();
}

void Xray::failed(const Error& failure) {
    {
        std::lock_guard lock(errorMutex);
        lastRenderError = failure.what();
    }
    outline.clear();
}

std::string Xray::renderError() const {
    std::lock_guard lock(errorMutex);
    return lastRenderError;
}

void Xray::configure(const cJSON& request, bool outlineReady) {
    if (enabled.load(std::memory_order_acquire)) {
        if (const cJSON* modeItem = cJSON_GetObjectItemCaseSensitive(&request, "mode")) {
            if (!cJSON_IsString(modeItem)) throw Error("invalid_argument", "mode 必须为字符串");
            const std::optional<OreOutline::Mode> nextMode = OreOutline::parseMode(modeItem->valuestring);
            if (!nextMode) throw Error("invalid_argument", "未知的矿物透视模式");
            const bool needsTransparent = *nextMode == OreOutline::Mode::Transparent || *nextMode == OreOutline::Mode::Hybrid;
            const bool needsOutline = *nextMode == OreOutline::Mode::Outline || *nextMode == OreOutline::Mode::Hybrid;
            if (needsTransparent && !installed.load(std::memory_order_acquire))
                throw Error("feature_unavailable", "矿物透视入口不可用");
            if (needsOutline && !outlineReady)
                throw Error("feature_unavailable", "矿物轮廓需要世界方块读取和渲染入口");
        }
    }
    outline.configure(request);
    syncFlags();
}

void Xray::restoreSettings(const cJSON& values) {
    outline.restoreSettings(values);
    syncFlags();
}

bool Xray::renders() const {
    return enabled.load(std::memory_order_acquire) && outline.usesOutline() && authentication.authorized();
}

std::unordered_map<const void*, OreOutline::Kind>& Xray::prepareCache() {
    const uint64_t generation = cacheGeneration.load(std::memory_order_acquire);
    if (seenCacheGeneration != generation) {
        legacyCache.clear();
        seenCacheGeneration = generation;
    }
    return legacyCache;
}

void Xray::append(uint64_t world, const std::array<float, 3>& cameraEye,
                  std::vector<render::Primitive>& output, bool& depthTest) const {
    if (!renders()) {
        depthTest = true;
        return;
    }
    outline.append(world, cameraEye, OreOutline::Clock::now(), output, depthTest);
}

void Xray::reset(bool session) {
    if (session) {
        enabled.store(false, std::memory_order_release);
        if (transparentActive.exchange(false, std::memory_order_acq_rel)) {
            rebuildPending.store(true, std::memory_order_release);
        }
        std::lock_guard lock(errorMutex);
        lastRenderError.clear();
    }
    outline.clear();
    cacheGeneration.fetch_add(1, std::memory_order_release);
}

Json Xray::status(bool outlineReady) const {
    auto result = object();
    const bool hookInstalled = installed.load(std::memory_order_acquire);
    const bool ready = (outline.usesTransparent() ? hookInstalled : true) &&
                       (outline.usesOutline() ? outlineReady : true);
    cJSON_AddBoolToObject(result.get(), "installed", hookInstalled);
    cJSON_AddBoolToObject(result.get(), "ready", ready);
    cJSON_AddBoolToObject(result.get(), "enabled", enabled.load(std::memory_order_acquire) && authentication.authorized());
    outline.appendStatus(*result);
    return result;
}

}
