#include "ItemRenderAnimationFeature.h"
#include "Startup.h"

namespace infinite::game {

void ItemRenderAnimationFeature::attach(Startup& game) {
    game.actorModels.suppressActor = [&game](void* actor, uint64_t runtimeId) {
        return game.deathDissolve.shouldSuppress(actor, runtimeId);
    };
    game.itemRenderAnimation.readCameraForward = [&game]() -> std::optional<std::array<float, 3>> {
        const std::optional<CameraSnapshot::View> view = game.camera.frame(game.worlds.revision());
        if (!view) return std::nullopt;
        return view->forward;
    };
    game.itemRenderAnimation.onSwingStart = [&game](void*) {
        if (!game.visibleWorld || !game.authentication.authorized() ||
            !game.weaponTrail.enabled() || !game.weaponTrail.weaponHeld()) return;
        game.weaponTrail.observeSwing(game.worlds.revision(), WeaponTrail::Clock::now());
    };
}

Json ItemRenderAnimation::droppedSchema() {
    Json fields(cJSON_CreateArray(), cJSON_Delete);
    for (const Field& field : {Field{"scalePercent", "模型缩放", "%", 100, 200, 125},
             Field{"spinPercent", "旋转速度", "%", 0, 200, 100},
             Field{"tiltDegrees", "倾斜幅度", "度", 0, 45, 18}}) {
        cJSON* row = cJSON_CreateObject();
        cJSON_AddItemToArray(fields.get(), row);
        setString(row, "key", field.key);
        setString(row, "label", field.label);
        setString(row, "unit", field.unit);
        setString(row, "type", "integer");
        cJSON_AddNumberToObject(row, "min", field.minimum);
        cJSON_AddNumberToObject(row, "max", field.maximum);
        cJSON_AddNumberToObject(row, "default", field.initial);
    }
    return fields;
}

Json ItemRenderAnimation::firstPersonSchema() {
    Json fields(cJSON_CreateArray(), cJSON_Delete);
    for (const Field& field : {Field{"attackPercent", "攻击动作", "%", 0, 200, 100},
             Field{"swayDegrees", "摆动幅度", "度", 0, 15, 4}}) {
        cJSON* row = cJSON_CreateObject();
        cJSON_AddItemToArray(fields.get(), row);
        setString(row, "key", field.key);
        setString(row, "label", field.label);
        setString(row, "unit", field.unit);
        setString(row, "type", "integer");
        cJSON_AddNumberToObject(row, "min", field.minimum);
        cJSON_AddNumberToObject(row, "max", field.maximum);
        cJSON_AddNumberToObject(row, "default", field.initial);
    }
    return fields;
}

int ItemRenderAnimation::setting(const cJSON& request, const Field& field) {
    const int64_t value = integerField(&request, field.key);
    if (value < field.minimum || value > field.maximum)
        throw Error("invalid_argument", std::string(field.label) + " 超出允许范围");
    return static_cast<int>(value);
}

Json ItemRenderAnimation::droppedStatusLocked(bool readyValue) const {
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "ready", readyValue);
    cJSON_AddBoolToObject(result.get(), "enabled", droppedActive.load(std::memory_order_acquire));
    cJSON_AddNumberToObject(result.get(), "scalePercent", droppedScale.load(std::memory_order_acquire));
    cJSON_AddNumberToObject(result.get(), "spinPercent", droppedSpin.load(std::memory_order_acquire));
    cJSON_AddNumberToObject(result.get(), "tiltDegrees", droppedTilt.load(std::memory_order_acquire));
    setString(result.get(), "reason", error);
    return result;
}

Json ItemRenderAnimation::firstPersonStatusLocked(bool readyValue) const {
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "ready", readyValue);
    cJSON_AddBoolToObject(result.get(), "enabled", firstActive.load(std::memory_order_acquire));
    cJSON_AddNumberToObject(result.get(), "attackPercent", attackPercent.load(std::memory_order_acquire));
    cJSON_AddNumberToObject(result.get(), "swayDegrees", swayDegrees.load(std::memory_order_acquire));
    setString(result.get(), "reason", error);
    return result;
}

Json ItemRenderAnimation::droppedStatus() const {
    std::lock_guard lock(mutex);
    return droppedStatusLocked(ready());
}

Json ItemRenderAnimation::firstPersonStatus() const {
    std::lock_guard lock(mutex);
    return firstPersonStatusLocked(ready());
}

Json ItemRenderAnimation::toggleDropped() {
    if (!ready()) throw Error("feature_unavailable", "3D 掉落物 Hook 不可用");
    droppedActive.store(!droppedActive.load(std::memory_order_acquire), std::memory_order_release);
    std::lock_guard lock(mutex);
    return droppedStatusLocked(ready());
}

Json ItemRenderAnimation::setDropped(bool enabled) {
    if (enabled && !ready()) throw Error("feature_unavailable", "3D 掉落物 Hook 不可用");
    droppedActive.store(enabled, std::memory_order_release);
    std::lock_guard lock(mutex);
    return droppedStatusLocked(ready());
}

Json ItemRenderAnimation::configureDropped(const cJSON& request) {
    const int scale = setting(request, Field{"scalePercent", "模型缩放", "%", 100, 200, 125});
    const int spin = setting(request, Field{"spinPercent", "旋转速度", "%", 0, 200, 100});
    const int tilt = setting(request, Field{"tiltDegrees", "倾斜幅度", "度", 0, 45, 18});
    droppedScale.store(scale, std::memory_order_release);
    droppedSpin.store(spin, std::memory_order_release);
    droppedTilt.store(tilt, std::memory_order_release);
    return droppedStatus();
}

Json ItemRenderAnimation::toggleFirstPerson() {
    if (!ready()) throw Error("feature_unavailable", "第一人称动作 Hook 不可用");
    firstActive.store(!firstActive.load(std::memory_order_acquire), std::memory_order_release);
    std::lock_guard lock(mutex);
    return firstPersonStatusLocked(ready());
}

Json ItemRenderAnimation::setFirstPerson(bool enabled) {
    if (enabled && !ready()) throw Error("feature_unavailable", "第一人称动作 Hook 不可用");
    firstActive.store(enabled, std::memory_order_release);
    std::lock_guard lock(mutex);
    return firstPersonStatusLocked(ready());
}

Json ItemRenderAnimation::configureFirstPerson(const cJSON& request) {
    const int attackValue = setting(request, Field{"attackPercent", "攻击动作", "%", 0, 200, 100});
    const int sway = setting(request, Field{"swayDegrees", "摆动幅度", "度", 0, 15, 4});
    attackPercent.store(attackValue, std::memory_order_release);
    swayDegrees.store(sway, std::memory_order_release);
    return firstPersonStatus();
}

Feature ItemRenderAnimationFeature::dropped() {
    Feature feature{"droppedItem3D", "3D 掉落物", "视觉",
        {{"status", ControlAccess::Authorized, [](const FeatureCall& call) {
            return call.game.itemRenderAnimation.droppedStatus();
        }}},
        {{"toggle", ControlAccess::Authorized, [](const FeatureCall& call) {
            return call.game.itemRenderAnimation.toggleDropped();
        }}, {"setEnabled", ControlAccess::Authorized, [](const FeatureCall& call) {
            const cJSON* value = cJSON_GetObjectItemCaseSensitive(call.args, "enabled");
            if (!cJSON_IsBool(value)) throw Error("invalid_argument", "enabled 必须为布尔值");
            return call.game.itemRenderAnimation.setDropped(cJSON_IsTrue(value));
        }}, {"configure", ControlAccess::Authorized, [](const FeatureCall& call) {
            return call.game.itemRenderAnimation.configureDropped(*call.args);
        }}}};
    feature.settings = ItemRenderAnimation::droppedSchema;
    feature.scriptToggle = "toggleDroppedItem3D";
    feature.reset = [](Startup& game, FeatureReset reason) {
        game.itemRenderAnimation.reset(reason == FeatureReset::Session);
    };
    return feature;
}

Feature ItemRenderAnimationFeature::firstPerson() {
    Feature feature{"firstPersonItemAnimation", "第一人称动作", "视觉",
        {{"status", ControlAccess::Authorized, [](const FeatureCall& call) {
            return call.game.itemRenderAnimation.firstPersonStatus();
        }}},
        {{"toggle", ControlAccess::Authorized, [](const FeatureCall& call) {
            return call.game.itemRenderAnimation.toggleFirstPerson();
        }}, {"setEnabled", ControlAccess::Authorized, [](const FeatureCall& call) {
            const cJSON* value = cJSON_GetObjectItemCaseSensitive(call.args, "enabled");
            if (!cJSON_IsBool(value)) throw Error("invalid_argument", "enabled 必须为布尔值");
            return call.game.itemRenderAnimation.setFirstPerson(cJSON_IsTrue(value));
        }}, {"configure", ControlAccess::Authorized, [](const FeatureCall& call) {
            return call.game.itemRenderAnimation.configureFirstPerson(*call.args);
        }}}};
    feature.settings = ItemRenderAnimation::firstPersonSchema;
    feature.scriptToggle = "toggleFirstPersonItemAnimation";
    feature.tick = [](Startup& game, void* client) {
        if (!game.itemRenderAnimation.ready() || !game.visibleWorld || !game.authentication.authorized() ||
            !game.playerEnvironment.ready(PlayerEnvironment::Kind::Spatial)) return;
        void* player = game.clients.player(game.clients.primary(client));
        if (!player) {
            game.itemRenderAnimation.reset(false);
            return;
        }
        try {
            const PlayerEnvironment::Position position = game.playerEnvironment.playerPosition(player);
            const PlayerEnvironment::Locomotion locomotion = game.playerEnvironment.locomotion(player);
            game.itemRenderAnimation.observe(game.worlds.revision(), position.point[0], position.point[2],
                locomotion.onGround, locomotion.sprinting, ItemRenderAnimation::Clock::now());
        } catch (const Error& error) {
            game.itemRenderAnimation.fail(error);
            game.itemRenderAnimation.reset(false);
        }
    };
    feature.reset = [](Startup& game, FeatureReset reason) {
        game.itemRenderAnimation.reset(reason == FeatureReset::Session);
    };
    return feature;
}

}
