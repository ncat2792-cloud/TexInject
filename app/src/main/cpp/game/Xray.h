#pragma once

#include "HookManager.h"
#include "Signatures.h"
#include "platform/auth/Session.h"
#include "services/OreOutline.h"
#include <atomic>
#include <string_view>
#include <unordered_map>

namespace infinite::game {

class Xray {
public:
    explicit Xray(auth::Session& authentication) : authentication(authentication) {}
    void install(Signatures& signatures, HookManager& hooks);
    void setEnabled(bool enabled, bool outlineReady = true);
    void configure(const cJSON& request, bool outlineReady);
    void restoreSettings(const cJSON& values);
    Json status(bool outlineReady = true) const;
    bool renders() const;
    OreOutline& outlineService() { return outline; }
    std::unordered_map<const void*, OreOutline::Kind>& prepareCache();
    void append(uint64_t world, const std::array<float, 3>& cameraEye,
                std::vector<render::Primitive>& output, bool& depthTest) const;
    bool consumeRebuildRequest();
    void failed(const Error& failure);
    std::string renderError() const;
    void reset(bool session);
    static bool preserve(std::string_view name, bool showCommon = true);
    static Json schema();

private:
    static Xray* instance;
    static int renderLayer(void* block, void* a, void* b, void* c);
    static int staticRenderLayer(void* block);
    void syncFlags();

    auth::Session& authentication;
    OreOutline outline;
    std::atomic<bool> installed{false};
    std::atomic<bool> enabled{false};
    std::atomic<bool> transparentActive{false};
    std::atomic<bool> showCommonActive{true};
    std::atomic<bool> rebuildPending{false};
    std::atomic<uint64_t> cacheGeneration{1};
    uint64_t seenCacheGeneration = 0;
    std::unordered_map<const void*, OreOutline::Kind> legacyCache;
    mutable std::mutex errorMutex;
    std::string lastRenderError;
    void* original = nullptr;
    void* staticOriginal = nullptr;
};

}
