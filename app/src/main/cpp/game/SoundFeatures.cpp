#include "SoundEventObserver.h"
#include "Startup.h"
#include "CameraSnapshot.h"
#include <optional>

namespace infinite::game {
namespace {

using Kind = SoundEventObserver::Kind;

std::optional<SoundHistory::Listener> listener(const Startup& game) {
    return game.soundListener();
}

Json unavailable(const char* code) {
    Json result = object();
    cJSON_AddFalseToObject(result.get(), "ok");
    setString(result.get(), "error", code);
    return result;
}

Json hud(const FeatureCall& call, Kind kind) {
    SoundEventObserver& sounds = call.game.soundEvents;
    if (!sounds.enabled(kind)) return unavailable("feature_disabled");
    if (!sounds.ready()) return unavailable("feature_unavailable");
    const uint64_t world = call.game.worldRevision();
    std::optional<SoundHistory::Listener> sample = listener(call.game);
    if (kind == Kind::Compass && !sample) return unavailable("camera_unavailable");
    Json result = kind == Kind::Subtitles ? sounds.subtitles(world, sample) : sounds.compass(world, *sample);
    cJSON_AddTrueToObject(result.get(), "ok");
    cJSON_AddBoolToObject(result.get(), "enabled", true);
    return result;
}

Json setEnabled(const FeatureCall& call, Kind kind) {
    const cJSON* value = cJSON_GetObjectItemCaseSensitive(call.args, "enabled");
    if (!cJSON_IsBool(value)) throw Error("invalid_argument", "enabled 必须为布尔值");
    return call.game.soundEvents.setEnabled(kind, cJSON_IsTrue(value));
}

void addCommands(Feature& feature, Kind kind) {
    if (kind == Kind::Subtitles) {
        feature.queries.push_back({"status", ControlAccess::Authorized, [](const FeatureCall& call) {
            return call.game.soundEvents.status(Kind::Subtitles, call.game.worldRevision());
        }});
        feature.actions.push_back({"toggle", ControlAccess::Authorized, [](const FeatureCall& call) {
            return call.game.soundEvents.toggle(Kind::Subtitles);
        }});
        feature.actions.push_back({"setEnabled", ControlAccess::Authorized, [](const FeatureCall& call) {
            return setEnabled(call, Kind::Subtitles);
        }});
        return;
    }
    if (kind == Kind::Compass) {
        feature.queries.push_back({"status", ControlAccess::Authorized, [](const FeatureCall& call) {
            return call.game.soundEvents.status(Kind::Compass, call.game.worldRevision());
        }});
        feature.actions.push_back({"toggle", ControlAccess::Authorized, [](const FeatureCall& call) {
            return call.game.soundEvents.toggle(Kind::Compass);
        }});
        feature.actions.push_back({"setEnabled", ControlAccess::Authorized, [](const FeatureCall& call) {
            return setEnabled(call, Kind::Compass);
        }});
        return;
    }
    if (kind == Kind::Shaping) {
        feature.queries.push_back({"status", ControlAccess::Authorized, [](const FeatureCall& call) {
            return call.game.soundEvents.status(Kind::Shaping, call.game.worldRevision());
        }});
        feature.actions.push_back({"toggle", ControlAccess::Authorized, [](const FeatureCall& call) {
            return call.game.soundEvents.toggle(Kind::Shaping);
        }});
        feature.actions.push_back({"setEnabled", ControlAccess::Authorized, [](const FeatureCall& call) {
            return setEnabled(call, Kind::Shaping);
        }});
        return;
    }
    feature.queries.push_back({"status", ControlAccess::Authorized, [](const FeatureCall& call) {
        return call.game.soundEvents.status(Kind::Spatial, call.game.worldRevision());
    }});
    feature.actions.push_back({"toggle", ControlAccess::Authorized, [](const FeatureCall& call) {
        return call.game.soundEvents.toggle(Kind::Spatial);
    }});
    feature.actions.push_back({"setEnabled", ControlAccess::Authorized, [](const FeatureCall& call) {
        return setEnabled(call, Kind::Spatial);
    }});
}

Feature build(Kind kind, std::string_view id, const char* title, const char* category,
    std::string_view scriptToggle) {
    Feature feature{id, title, category, {}, {}};
    addCommands(feature, kind);
    feature.scriptToggle = scriptToggle;
    return feature;
}

}

std::optional<SoundHistory::Listener> Startup::soundListener() const {
    const std::optional<CameraSnapshot::View> view = camera.snapshot(worlds.revision());
    if (!view) return std::nullopt;
    return SoundHistory::Listener{view->eye, view->right, view->forward};
}

Json SoundEventObserver::spatialSchema() {
    return SpatialAudio::schema();
}

Json SoundEventObserver::shapingSchema() {
    Json fields(cJSON_CreateArray(), cJSON_Delete);
    const std::array<Field, 5> entries{ambient, mob, interface, combat, pitch};
    for (const Field& field : entries) {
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

Feature SoundEventObserver::descriptor(Kind kind) {
    if (kind == Kind::Subtitles) {
        Feature feature = build(kind, "soundSubtitles", "声音字幕", "HUD", "toggleSoundSubtitles");
        feature.queries.push_back({"recent", ControlAccess::Authorized, [](const FeatureCall& call) {
            Json result = call.game.soundEvents.recent(call.game.worldRevision());
            const bool ready = call.game.soundEvents.ready();
            cJSON_AddBoolToObject(result.get(), "ok", ready);
            if (!ready) setString(result.get(), "error", "feature_unavailable");
            return result;
        }});
        feature.queries.push_back({"hud", ControlAccess::Authorized, [](const FeatureCall& call) { return hud(call, Kind::Subtitles); }});
        feature.tick = [](Startup& game, void*) {
            game.soundEvents.setWorld(game.worldRevision());
            game.soundEvents.setListener(game.soundListener());
        };
        feature.reset = [](Startup& game, FeatureReset reason) {
            game.soundEvents.reset(reason == FeatureReset::Session);
        };
        return feature;
    }
    if (kind == Kind::Compass) {
        Feature feature = build(kind, "soundCompass", "声音罗盘", "HUD", "toggleSoundCompass");
        feature.queries.push_back({"hud", ControlAccess::Authorized, [](const FeatureCall& call) { return hud(call, Kind::Compass); }});
        return feature;
    }
    if (kind == Kind::Shaping) {
        Feature feature = build(kind, "soundShaping", "声音塑形", "音频", "toggleSoundShaping");
        feature.settings = shapingSchema;
        feature.actions.push_back({"configure", ControlAccess::Authorized, [](const FeatureCall& call) {
            return call.game.soundEvents.configureShaping(*call.args);
        }});
        return feature;
    }
    Feature feature = build(kind, "spatialAudio", "空间音效增强", "音频", "toggleSpatialAudio");
    feature.settings = spatialSchema;
    feature.actions.push_back({"configure", ControlAccess::Authorized, [](const FeatureCall& call) {
        return call.game.soundEvents.configureSpatial(*call.args);
    }});
    return feature;
}

}


