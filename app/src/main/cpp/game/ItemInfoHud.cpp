#include "ItemInfoHud.h"
#include "Startup.h"
#include "services/DisplayNames.h"
#include <cassert>

namespace infinite::game {

Json ItemInfoHud::statusLocked(bool ready) const {
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "ready", ready);
    cJSON_AddBoolToObject(result.get(), "enabled", active);
    return result;
}

Json ItemInfoHud::status(bool ready) const {
    std::lock_guard lock(mutex);
    return statusLocked(ready);
}

Json ItemInfoHud::toggle(bool ready) {
    std::lock_guard lock(mutex);
    active = !active;
    return statusLocked(ready);
}

Json ItemInfoHud::setEnabled(bool ready, bool enabled) {
    std::lock_guard lock(mutex);
    active = enabled;
    return statusLocked(ready);
}

bool ItemInfoHud::enabled() const {
    std::lock_guard lock(mutex);
    return active;
}

void ItemInfoHud::reset(bool session) {
    if (!session) return;
    std::lock_guard lock(mutex);
    active = false;
}

Feature ItemInfoHud::descriptor() {
    Feature feature{"itemInfoHud", "物品信息", "HUD",
        {{"status", ControlAccess::Authorized, [](const FeatureCall& call) {
            return call.game.itemInfoHud.status(call.game.inventoryReader.inspectionReady());
        }}, {"hud", ControlAccess::Authorized, [](const FeatureCall& call) {
            if (!call.game.itemInfoHud.enabled()) {
                Json result = object();
                cJSON_AddFalseToObject(result.get(), "ok");
                setString(result.get(), "error", "feature_disabled");
                return result;
            }
            Json result = call.game.heldItemInfo();
            const cJSON* ready = cJSON_GetObjectItemCaseSensitive(result.get(), "ready");
            if (!cJSON_IsTrue(ready)) {
                cJSON_AddFalseToObject(result.get(), "ok");
                return result;
            }
            cJSON* sample = cJSON_GetObjectItemCaseSensitive(result.get(), "sample");
            assert(sample != nullptr);
            cJSON* item = cJSON_GetObjectItemCaseSensitive(sample, "item");
            assert(item != nullptr);
            if (!cJSON_IsNull(item)) {
                const std::shared_ptr<const DisplayNames> names = call.loadNames();
                setString(item, "displayName", names->item(
                    stringField(item, "id"), integerField(item, "aux")));
            }
            cJSON_AddTrueToObject(result.get(), "ok");
            return result;
        }}},
        {{"toggle", ControlAccess::Authorized, [](const FeatureCall& call) {
            return call.game.itemInfoHud.toggle(call.game.inventoryReader.inspectionReady());
        }}, {"setEnabled", ControlAccess::Authorized, [](const FeatureCall& call) {
            const cJSON* value = cJSON_GetObjectItemCaseSensitive(call.args, "enabled");
            if (!cJSON_IsBool(value)) throw Error("invalid_argument", "enabled 必须为布尔值");
            return call.game.itemInfoHud.setEnabled(call.game.inventoryReader.inspectionReady(), cJSON_IsTrue(value));
        }}}};
    feature.reset = [](Startup& game, FeatureReset reason) {
        game.itemInfoHud.reset(reason == FeatureReset::Session);
    };
    return feature;
}

}
