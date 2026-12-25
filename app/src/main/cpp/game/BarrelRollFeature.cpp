#include "BarrelRollFeature.h"
#include "Startup.h"
#include <cmath>
#include <numbers>

namespace infinite::game {

bool BarrelRollFeature::ready(const Startup& game) {
    using Kind = PlayerEnvironment::Kind;
    return game.camera.ready() && game.camera.rollReady() && game.updateError.empty() &&
        game.playerEnvironment.ready(Kind::Spatial) && game.playerEnvironment.ready(Kind::State) &&
        game.playerEnvironment.ready(Kind::Rotation);
}

Feature BarrelRollFeature::descriptor() {
    Feature roll{"barrelRoll", "鞘翅视角", "相机",
        {{"status", ControlAccess::Authorized, [](const FeatureCall& call) {
            return call.game.barrelRoll.status(BarrelRollFeature::ready(call.game));
        }}},
        {{"toggle", ControlAccess::Authorized, [](const FeatureCall& call) {
            return call.game.barrelRoll.toggle(BarrelRollFeature::ready(call.game));
        }}, {"setEnabled", ControlAccess::Authorized, [](const FeatureCall& call) {
            const cJSON* value = cJSON_GetObjectItemCaseSensitive(call.args, "enabled");
            if (!cJSON_IsBool(value)) throw Error("invalid_argument", "enabled 必须为布尔值");
            return call.game.barrelRoll.setEnabled(BarrelRollFeature::ready(call.game), cJSON_IsTrue(value));
        }}, {"configure", ControlAccess::Authorized, [](const FeatureCall& call) {
            call.game.barrelRoll.configure(*call.args);
            return call.game.barrelRoll.status(BarrelRollFeature::ready(call.game));
        }}}};
    roll.settings = BarrelRoll::schema;
    roll.tick = [](Startup& game, void* client) {
        if (!game.barrelRoll.active()) return;
        void* player = game.visibleWorld && game.authentication.authorized() && game.updateError.empty() ?
            game.clients.player(game.clients.primary(client)) : nullptr;
        if (!player || !BarrelRollFeature::ready(game)) {
            game.barrelRoll.reset(false);
            return;
        }
        try {
            const PlayerEnvironment::Position pos = game.playerEnvironment.playerPosition(player);
            const PlayerEnvironment::Locomotion locomotion = game.playerEnvironment.locomotion(player);
            const bool submerged = game.playerEnvironment.headInWater(player);
            const auto* rot = reinterpret_cast<const float*(*)(const void*)>(
                game.playerEnvironment.rotation)(player);
            if (!rot || !std::isfinite(rot[0]) || !std::isfinite(rot[1]) ||
                std::fabs(rot[0]) > 90.1f || std::fabs(rot[1]) > 36000.0f) return;
            constexpr double degToRad = std::numbers::pi / 180.0;
            const double yawRad = std::remainder(static_cast<double>(rot[1]), 360.0) * degToRad;
            game.barrelRoll.observeFlight(game.worlds.revision(), locomotion.gliding, submerged,
                pos.point[0], pos.point[2], yawRad, BarrelRoll::Clock::now());
        } catch (const Error& error) {
            game.barrelRoll.fail(error);
        }
    };
    roll.reset = [](Startup& game, FeatureReset reason) {
        game.barrelRoll.reset(reason == FeatureReset::Session);
    };
    roll.scriptToggle = "toggleBarrelRoll";
    return roll;
}

}
