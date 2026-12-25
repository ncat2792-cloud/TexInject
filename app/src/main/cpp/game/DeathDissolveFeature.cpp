#include "DeathDissolveFeature.h"
#include "Startup.h"

namespace infinite::game {

bool DeathDissolveFeature::ready(const Startup& game) {
    return game.clients.ready() && game.worlds.ready() &&
        game.playerEnvironment.ready(PlayerEnvironment::Kind::Spatial) &&
        game.playerEnvironment.ready(PlayerEnvironment::Kind::Identifiers) &&
        game.playerEnvironment.ready(PlayerEnvironment::Kind::Health);
}

Feature DeathDissolveFeature::descriptor() {
    using Access = ControlAccess;
    Feature feature{"deathDissolve", "死亡消散", "视觉",
        {{"status", Access::Authorized, [](const FeatureCall& call) {
            return call.game.deathDissolve.status(ready(call.game));
        }}},
        {{"toggle", Access::Authorized, [](const FeatureCall& call) {
            return call.game.deathDissolve.toggle(ready(call.game));
        }}, {"setEnabled", Access::Authorized, [](const FeatureCall& call) {
            const cJSON* value = cJSON_GetObjectItemCaseSensitive(call.args, "enabled");
            if (!cJSON_IsBool(value)) throw Error("invalid_argument", "enabled 必须为布尔值");
            return call.game.deathDissolve.setEnabled(ready(call.game), cJSON_IsTrue(value));
        }}, {"configure", Access::Authorized, [](const FeatureCall& call) {
            return call.game.deathDissolve.configure(ready(call.game), *call.args);
        }}}};
    feature.settings = DeathDissolve::schema;
    feature.tick = [](Startup& game, void* client) {
        if (!game.deathDissolve.enabled()) return;
        if (!game.visibleWorld || !game.authentication.authorized() || !ready(game)) {
            game.deathDissolve.leave();
            return;
        }
        void* player = game.clients.player(game.clients.primary(client));
        if (!player) {
            game.deathDissolve.leave();
            return;
        }
        try {
            const std::vector<DeathDissolve::ActorSample> actors = game.playerEnvironment.entityLife(player);
            game.deathDissolve.observe(game.worlds.revision(), actors, DeathDissolve::Clock::now());
        } catch (const Error& error) {
            game.deathDissolve.failed(error);
        }
    };
    feature.scriptToggle = "toggleDeathDissolve";
    feature.renders = [](const Startup& game) { return game.deathDissolve.enabled(); };
    feature.render = [](Startup& game, const FeatureRender& frame) {
        game.dissolveVertices.clear();
        game.deathDissolve.appendMeshes(frame.world, frame.view.eye, DeathDissolve::Clock::now(),
            game.dissolveVertices);
        if (game.dissolveVertices.empty()) return;
        try {
            game.worldBatch.drawDissolveMeshes(frame.view, game.dissolveVertices, frame.viewport);
        } catch (const Error& error) {
            game.deathDissolve.failed(error);
        }
    };
    feature.reset = [](Startup& game, FeatureReset reason) {
        game.deathDissolve.reset(reason == FeatureReset::Session);
    };
    return feature;
}

}
