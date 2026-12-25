#include "WeaponTrailFeature.h"
#include "Startup.h"
#include "ToolGlowFeature.h"

namespace infinite::game {
namespace {
float lastTickSwing = 0.0f;
} // namespace

bool WeaponTrailFeature::ready(const Startup& game) {
    return (game.itemRenderAnimation.ready() || game.playerActionPort.observationReady()) &&
        game.clients.ready() && game.worlds.ready() && game.camera.ready();
}

Feature WeaponTrailFeature::descriptor() {
    using Access = ControlAccess;
    Feature feature{"weaponActionTrail", "武器动作光迹", "视觉",
        {{"status", Access::Authorized, [](const FeatureCall& call) {
            return call.game.weaponTrail.status(ready(call.game));
        }}},
        {{"toggle", Access::Authorized, [](const FeatureCall& call) {
            return call.game.weaponTrail.toggle(ready(call.game));
        }}, {"setEnabled", Access::Authorized, [](const FeatureCall& call) {
            const cJSON* value = cJSON_GetObjectItemCaseSensitive(call.args, "enabled");
            if (!cJSON_IsBool(value)) throw Error("invalid_argument", "enabled 必须为布尔值");
            return call.game.weaponTrail.setEnabled(ready(call.game), cJSON_IsTrue(value));
        }}, {"configure", Access::Authorized, [](const FeatureCall& call) {
            return call.game.weaponTrail.configure(ready(call.game), *call.args);
        }}}};
    feature.settings = WeaponTrail::schema;
    feature.scriptToggle = "toggleWeaponActionTrail";
    feature.tick = [](Startup& game, void* client) {
        if (!game.weaponTrail.enabled() || !game.visibleWorld || !game.authentication.authorized()) {
            game.weaponTrail.setWeaponHeld(false);
            lastTickSwing = 0.0f;
            return;
        }
        void* primaryClient = game.clients.ready() ? game.clients.primary(client) : nullptr;
        void* player = game.clients.player(primaryClient);
        if (!player) {
            game.weaponTrail.setWeaponHeld(false);
            lastTickSwing = 0.0f;
            return;
        }
        const bool holdsTool = !game.inventoryReader.ready() ||
            game.inventoryReader.selectedItemMatches(player, &ToolGlowFeature::isTool);
        game.weaponTrail.setWeaponHeld(holdsTool);

        // Poll real Mob::getAttackAnim on game thread so 3rd-person weapon swings also emit world-space trails.
        bool thirdPerson = false;
        if (game.playerObservation.ready(PlayerObservation::Kind::Perspective)) {
            const Json persp = game.playerObservation.sample(PlayerObservation::Kind::Perspective, player, primaryClient);
            const cJSON* mode = cJSON_GetObjectItemCaseSensitive(persp.get(), "perspective");
            if (cJSON_IsNumber(mode)) thirdPerson = mode->valueint != 0;
        }
        const float swing = game.itemRenderAnimation.sampleSwing(player);
        const bool started = swing > 0.0f && (lastTickSwing <= 0.0f || swing < lastTickSwing - 0.15f);
        lastTickSwing = swing;
        if (!started || !holdsTool || !thirdPerson) return;

        const uint64_t world = game.worlds.revision();
        const std::optional<CameraSnapshot::View> view = game.camera.snapshot(world);
        if (!view || !game.playerEnvironment.ready(PlayerEnvironment::Kind::Spatial)) return;
        try {
            const PlayerEnvironment::Position pos = game.playerEnvironment.playerPosition(player);
            game.weaponTrail.observeWorldSwing(world, {pos.point[0], pos.feetY + 1.15, pos.point[2]},
                view->right, view->up, view->forward, WeaponTrail::Clock::now());
        } catch (const Error&) {}
    };
    feature.renders = [](const Startup& game) { return game.weaponTrail.enabled(); };
    feature.render = [](Startup& game, const FeatureRender& frame) {
        std::vector<render::Primitive> fpRibbon;
        std::vector<render::Primitive> fpGlow;
        std::vector<render::Primitive> worldRibbon;
        std::vector<render::Primitive> worldGlow;
        game.weaponTrail.appendRender(frame.world, frame.view.eye, frame.view.right, frame.view.up,
            frame.view.forward, WeaponTrail::Clock::now(), fpRibbon, fpGlow, worldRibbon, worldGlow);
        const float glow = game.weaponTrail.glowIntensity();
        try {
            if (!worldRibbon.empty()) game.worldBatch.drawGeometry(frame.view, worldRibbon, frame.viewport, true);
            if (!worldGlow.empty()) game.worldBatch.drawGlowGeometry(frame.view, worldGlow, frame.viewport, true, glow);
            if (!fpRibbon.empty()) game.worldBatch.drawGeometry(frame.view, fpRibbon, frame.viewport, false);
            if (!fpGlow.empty()) game.worldBatch.drawGlowGeometry(frame.view, fpGlow, frame.viewport, false, glow);
        } catch (const Error& error) {
            game.weaponTrail.failed(error);
        }
    };
    feature.reset = [](Startup& game, FeatureReset reason) {
        game.weaponTrail.setWeaponHeld(false);
        lastTickSwing = 0.0f;
        game.weaponTrail.reset(reason == FeatureReset::Session);
    };
    return feature;
}

}
