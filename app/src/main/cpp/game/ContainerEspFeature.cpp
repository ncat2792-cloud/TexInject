#include "ContainerEspFeature.h"
#include "Startup.h"

namespace infinite::game {

bool ContainerEspFeature::ready(const Startup& game) {
    using Kind = PlayerEnvironment::Kind;
    return game.clients.ready() && game.worlds.ready() && game.render.ready() && game.camera.ready() &&
        game.updateError.empty() && game.playerEnvironment.ready(Kind::Spatial) &&
        game.playerEnvironment.ready(Kind::Blocks);
}

std::unordered_map<const void*, ContainerEsp::Kind>& ContainerEspFeature::prepareCache() {
    const uint64_t generation = cacheGeneration.load(std::memory_order_acquire);
    if (seenCacheGeneration != generation) {
        legacyCache.clear();
        seenCacheGeneration = generation;
    }
    return legacyCache;
}

void ContainerEspFeature::tick(Startup& game, void* clientGame) {
    ContainerEspFeature& self = game.containerEsp;
    if (!self.service.enabled()) return;
    if (!game.visibleWorld || !ready(game) || !game.authentication.authorized()) {
        self.service.reset(false);
        return;
    }
    void* client = game.clients.primary(clientGame);
    void* player = client ? game.clients.player(client) : nullptr;
    if (!player) {
        self.service.reset(false);
        return;
    }
    game.playerEnvironment.scanContainers(player, client, game.blockEntities, self.service,
                                          game.worlds.revision(), self.prepareCache());
}

void ContainerEspFeature::render(Startup& game, const FeatureRender& frame) {
    game.geometry.clear();
    bool depthTest = true;
    game.containerEsp.service.append(frame.world, frame.view.eye, ContainerEsp::Clock::now(), game.geometry, depthTest);
    if (game.geometry.empty()) return;
    try {
        game.worldBatch.drawGlowGeometry(frame.view, game.geometry, frame.viewport, depthTest);
    } catch (const Error& failure) {
        game.containerEsp.service.failed(failure);
    }
}

void ContainerEspFeature::reset(Startup& game, FeatureReset reason) {
    game.containerEsp.service.reset(reason == FeatureReset::Session);
    game.containerEsp.cacheGeneration.fetch_add(1, std::memory_order_release);
}

Feature ContainerEspFeature::descriptor() {
    using Access = ControlAccess;
    Feature feature{"containerEsp", "容器绘制", "视觉",
        {{"status", Access::Authorized, [](const FeatureCall& call) {
            return call.game.containerEsp.service.status(ready(call.game));
        }}},
        {{"toggle", Access::Authorized, [](const FeatureCall& call) {
            return call.game.containerEsp.service.toggle(ready(call.game));
        }}, {"setEnabled", Access::Authorized, [](const FeatureCall& call) {
            const cJSON* value = cJSON_GetObjectItemCaseSensitive(call.args, "enabled");
            if (!cJSON_IsBool(value)) throw Error("invalid_argument", "enabled 必须为布尔值");
            return call.game.containerEsp.service.setEnabled(ready(call.game), cJSON_IsTrue(value));
        }}, {"configure", Access::Authorized, [](const FeatureCall& call) {
            return call.game.containerEsp.service.configure(*call.args, ready(call.game));
        }}}};
    feature.settings = ContainerEsp::schema;
    feature.restoreSettings = [](Startup& game, const cJSON& values) {
        game.containerEsp.service.restoreSettings(values);
    };
    feature.tick = tick;
    feature.renders = [](const Startup& game) {
        return game.containerEsp.service.enabled() && game.authentication.authorized();
    };
    feature.render = render;
    feature.reset = reset;
    return feature;
}

}
