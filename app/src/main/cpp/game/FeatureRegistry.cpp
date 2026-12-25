#include "FeatureRegistry.h"
#include "Startup.h"
#include "ContainerEspFeature.h"
#include "EntityOutline.h"
#include "ItemInfoHud.h"
#include "SubtleEffects.h"
#include "HitEffect.h"
#include "DeathDissolveFeature.h"
#include "WeaponTrailFeature.h"
#include "BarrelRollFeature.h"
#include "DynamicLightFeature.h"
#include "FreeCamFeature.h"
#include "PlayerRenderFeature.h"
#include "ToolGlowFeature.h"
#include "RenderAppearanceFeature.h"
#include "ItemRenderAnimationFeature.h"
#include "EnvironmentVisualFeatures.h"
#include "services/DisplayNames.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <mutex>

namespace infinite::game {
namespace {
using Access = ControlAccess;
using Status = Json (Startup::*)() const;
using Enable = void (Startup::*)(bool);

Json enabledState(bool enabled) {
    Json result = object();
    cJSON_AddTrueToObject(result.get(), "ready");
    cJSON_AddBoolToObject(result.get(), "enabled", enabled);
    return result;
}

template <Status status, Enable enable>
Json toggleObservation(const FeatureCall& call) {
    static std::mutex controls;
    std::lock_guard lock(controls);
    bool next;
    if (call.name == "toggle") {
        const Json current = (call.game.*status)();
        next = !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(current.get(), "enabled"));
    } else {
        const cJSON* value = cJSON_GetObjectItemCaseSensitive(call.args, "enabled");
        if (!cJSON_IsBool(value)) throw Error("invalid_argument", "enabled 必须为布尔值");
        next = cJSON_IsTrue(value);
    }
    (call.game.*enable)(next);
    return (call.game.*status)();
}

template <Status status, Enable enable>
Feature observation(std::string_view id, const char* title, const char* category) {
    return {id, title, category,
        {{"status", Access::Authorized, [](const FeatureCall& call) { return (call.game.*status)(); }}},
        {{"toggle", Access::Authorized, toggleObservation<status, enable>},
         {"setEnabled", Access::Authorized, toggleObservation<status, enable>}}};
}

Json crosshairTarget(const FeatureCall& call) {
    Json result = call.game.crosshairTarget();
    if (call.name == "target" || !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(result.get(), "ok"))) return result;
    const std::shared_ptr<const DisplayNames> names = call.loadNames();
    const cJSON* block = cJSON_GetObjectItemCaseSensitive(result.get(), "block");
    if (block) {
        const cJSON* held = cJSON_GetObjectItemCaseSensitive(result.get(), "held");
        setString(result.get(), "title", names->block(stringField(block, "id"), integerField(block, "aux")));
        setString(result.get(), "itemName", names->item(stringField(held, "id"), 0));
        return result;
    }
    const cJSON* entity = cJSON_GetObjectItemCaseSensitive(result.get(), "entity");
    std::string title = names->entity(stringField(entity, "id"));
    if (title.empty()) title = names->entity(stringField(entity, "type"));
    setString(result.get(), "title", title);
    return result;
}

Json shulkerTarget(const FeatureCall& call) {
    Json result = call.game.previewedShulker();
    if (call.name == "target" || !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(result.get(), "isShulkerBox"))) return result;
    const std::shared_ptr<const DisplayNames> names = call.loadNames();
    const cJSON* outer = cJSON_GetObjectItemCaseSensitive(result.get(), "outer");
    setString(result.get(), "title", names->item(stringField(outer, "id"), integerField(outer, "aux")));
    cJSON* items = cJSON_GetObjectItemCaseSensitive(result.get(), "items");
    for (cJSON* item = items->child; item; item = item->next)
        setString(item, "label", names->item(stringField(item, "id"), integerField(item, "aux")));
    return result;
}

Json atlasAction(const FeatureCall& call) {
    return call.game.atlasAction(std::string(call.name), *call.args);
}

float floatField(const cJSON* args, const char* key) {
    const cJSON* value = cJSON_GetObjectItemCaseSensitive(args, key);
    if (!cJSON_IsNumber(value) || !std::isfinite(value->valuedouble))
        throw Error("invalid_argument", std::string(key) + " 必须为有效数值");
    return static_cast<float>(value->valuedouble);
}
}

std::span<const Feature> FeatureRegistry::all() {
    static const std::array features = [] {
        Feature xray = observation<&Startup::xrayStatus, &Startup::setXray>("xray", "矿物透视", "观察");
        xray.actions.push_back({"configure", Access::Authorized, [](const FeatureCall& call) {
            return call.game.configureXray(*call.args);
        }});
        xray.settings = Xray::schema;
        xray.restoreSettings = [](Startup& game, const cJSON& values) { game.xray.restoreSettings(values); };
        xray.tick = [](Startup& game, void* client) { game.tickXray(client); };
        xray.renders = [](const Startup& game) { return game.xray.renders(); };
        xray.render = [](Startup& game, const FeatureRender& frame) { game.drawXray(frame); };
        xray.reset = [](Startup& game, FeatureReset reason) { game.xray.reset(reason == FeatureReset::Session); };
        Feature nightVision = observation<&Startup::nightVisionStatus, &Startup::setNightVision>("nightVision", "夜视", "观察");
        nightVision.tick = [](Startup& game, void* client) {
            if (game.visibleWorld) game.nightVision.tick(client);
        };
        nightVision.reset = [](Startup& game, FeatureReset reason) {
            if (reason == FeatureReset::Session) game.nightVision.setEnabled(false);
        };
        Feature sky = observation<&Startup::nightSkyStatus, &Startup::setNightSky>("nightSkyWonder", "夜空奇观", "视觉");
        sky.renders = [](const Startup& game) { return game.nightSkyBrightness(game.worlds.revision()) > 0; };
        sky.render = [](Startup& game, const FeatureRender& frame) { game.drawNightSky(frame); };
        sky.tick = [](Startup& game, void* client) { game.observeNightSky(client); };
        sky.reset = [](Startup& game, FeatureReset reason) {
            std::lock_guard lock(game.nightSky.mutex);
            game.nightSky.brightness = 0;
            if (reason == FeatureReset::Session) {
                game.nightSky.enabled = false;
                game.nightSky.error.clear();
            }
        };
        Feature depthOfField{"depthOfField", "动态模糊", "相机",
            {{"status", Access::Authorized, [](const FeatureCall& call) {
                return call.game.cameraMotionBlur.status(call.game.camera.ready() && call.game.render.ready());
            }}},
            {{"toggle", Access::Authorized, [](const FeatureCall& call) {
                return call.game.cameraMotionBlur.toggle(call.game.camera.ready() && call.game.render.ready());
            }},
             {"setEnabled", Access::Authorized, [](const FeatureCall& call) {
                 const cJSON* value = cJSON_GetObjectItemCaseSensitive(call.args, "enabled");
                 if (!cJSON_IsBool(value)) throw Error("invalid_argument", "enabled 必须为布尔值");
                 return call.game.cameraMotionBlur.setEnabled(
                     call.game.camera.ready() && call.game.render.ready(), cJSON_IsTrue(value));
             }},
             {"configure", Access::Authorized, [](const FeatureCall& call) {
                 return call.game.cameraMotionBlur.configure(
                     call.game.camera.ready() && call.game.render.ready(), *call.args);
             }}}};
        depthOfField.settings = CameraMotionBlur::schema;
        depthOfField.renders = [](const Startup& game) { return game.cameraMotionBlur.enabled(); };
        depthOfField.postprocess = [](Startup& game, const FeatureRender& frame) {
            const std::optional<CameraMotionBlur::Blur> blur = game.cameraMotionBlur.sample(
                frame.world, frame.view, CameraMotionBlur::Clock::now());
            if (!blur) return;
            try {
                game.worldBatch.drawCameraMotionBlur(
                    frame.viewport, blur->directionX, blur->directionY, blur->radiusPixels);
            } catch (const Error& error) {
                game.cameraMotionBlur.failed(error);
            }
        };
        depthOfField.reset = [](Startup& game, FeatureReset reason) {
            game.cameraMotionBlur.reset(reason == FeatureReset::Session);
        };
        Feature outline{"entityOutline", "实体描边", "视觉",
            {{"status", Access::Authorized, [](const FeatureCall& call) {
                return call.game.entityOutline.status(
                    call.game.actorModels.ready() && call.game.camera.ready() && call.game.render.ready());
            }}},
            {{"toggle", Access::Authorized, [](const FeatureCall& call) {
                return call.game.entityOutline.toggle(
                    call.game.actorModels.ready() && call.game.camera.ready() && call.game.render.ready());
            }},
             {"setEnabled", Access::Authorized, [](const FeatureCall& call) {
                 const cJSON* value = cJSON_GetObjectItemCaseSensitive(call.args, "enabled");
                 if (!cJSON_IsBool(value)) throw Error("invalid_argument", "enabled 必须为布尔值");
                 return call.game.entityOutline.setEnabled(
                     call.game.actorModels.ready() && call.game.camera.ready() && call.game.render.ready(),
                     cJSON_IsTrue(value));
             }},
             {"configure", Access::Authorized, [](const FeatureCall& call) {
                 return call.game.entityOutline.configure(
                     call.game.actorModels.ready() && call.game.camera.ready() && call.game.render.ready(),
                     *call.args);
             }}}};
        outline.settings = EntityOutline::schema;
        outline.restoreSettings = [](Startup& game, const cJSON& values) {
            game.entityOutline.restoreSettings(values);
        };
        outline.renders = [](const Startup& game) { return game.entityOutline.enabled(); };
        outline.render = [](Startup& game, const FeatureRender& frame) {
            const std::vector<render::ModelTriangle>& tris = game.actorModels.triangles();
            game.entityOutline.recordStats(game.actorModels.entityCount(), tris.size());
            if (tris.empty()) return;
            const EntityOutline::Style style = game.entityOutline.style();
            try {
                game.worldBatch.drawModelOutline(
                    frame.view, tris, frame.viewport, style.color, style.lineWidth, !style.throughWalls, style.glow);
            } catch (const Error& error) {
                game.entityOutline.failed(error);
            }
        };
        outline.reset = [](Startup& game, FeatureReset reason) {
            game.entityOutline.reset(reason == FeatureReset::Session);
        };
        Feature movementTrail{"movementTrail", "移动尾迹", "视觉",
            {{"status", Access::Authorized, [](const FeatureCall& call) {
                return call.game.movementTrail.status(call.game.playerEnvironment.ready(PlayerEnvironment::Kind::Spatial));
            }}},
            {{"toggle", Access::Authorized, [](const FeatureCall& call) {
                return call.game.movementTrail.toggle(call.game.playerEnvironment.ready(PlayerEnvironment::Kind::Spatial));
            }},
             {"setEnabled", Access::Authorized, [](const FeatureCall& call) {
                 const cJSON* value = cJSON_GetObjectItemCaseSensitive(call.args, "enabled");
                 if (!cJSON_IsBool(value)) throw Error("invalid_argument", "enabled 必须为布尔值");
                 return call.game.movementTrail.setEnabled(
                     call.game.playerEnvironment.ready(PlayerEnvironment::Kind::Spatial), cJSON_IsTrue(value));
             }},
             {"configure", Access::Authorized, [](const FeatureCall& call) {
                 return call.game.movementTrail.configure(
                     call.game.playerEnvironment.ready(PlayerEnvironment::Kind::Spatial), *call.args);
             }}}};
        movementTrail.settings = MovementTrail::schema;
        movementTrail.tick = [](Startup& game, void*) {
            if (!game.movementTrail.enabled()) return;
            if (!game.visibleWorld || !game.authentication.authorized()) {
                game.movementTrail.leave();
                return;
            }
            const uint64_t world = game.worlds.revision();
            const std::optional<PlayerEnvironment::Anchor> anchor = game.playerEnvironment.playerAnchor(world);
            if (!anchor) {
                game.movementTrail.leave();
                return;
            }
            const std::array<double, 3> position{
                anchor->position.point[0], anchor->position.feetY, anchor->position.point[2]};
            game.movementTrail.observe(world, anchor->life, position, MovementTrail::Clock::now());
        };
        movementTrail.renders = [](const Startup& game) { return game.movementTrail.enabled(); };
        movementTrail.render = [](Startup& game, const FeatureRender& frame) {
            game.geometry.clear();
            game.movementTrail.append(frame.world, MovementTrail::Clock::now(), game.geometry);
            if (game.geometry.empty()) return;
            try {
                game.worldBatch.drawGlowGeometry(frame.view, game.geometry, frame.viewport, true,
                    game.movementTrail.glowIntensity());
            } catch (const Error& error) {
                game.movementTrail.failed(error);
            }
        };
        movementTrail.reset = [](Startup& game, FeatureReset reason) {
            game.movementTrail.reset(reason == FeatureReset::Session);
        };
        Feature hearts = observation<&Startup::heartTrailStatus, &Startup::setHeartTrail>("heartTrail", "爱心拖尾", "视觉");
        hearts.renders = [](const Startup& game) { return game.heartTrail.enabled(); };
        hearts.render = [](Startup& game, const FeatureRender& frame) { game.drawHeartTrail(frame); };
        hearts.settings = HeartTrail::schema;
        hearts.actions.push_back({"configure", Access::Authorized, [](const FeatureCall& call) {
            call.game.configureHeartTrail(*call.args);
            return object();
        }});
        hearts.reset = [](Startup& game, FeatureReset reason) {
            if (reason == FeatureReset::Session) game.heartTrail.setEnabled(false);
            else game.heartTrail.leave();
        };
        Feature crosshair{"crosshairBlockInfo", "准星信息", "HUD",
            {{"status", Access::Authorized, [](const FeatureCall& call) { return enabledState(call.game.crosshair.enabled); }},
             {"target", Access::Authorized, crosshairTarget}, {"hud", Access::Authorized, crosshairTarget}},
            {{"toggle", Access::Authorized, [](const FeatureCall& call) { return call.game.toggleCrosshair(); }}}};
        crosshair.tick = [](Startup& game, void* client) { game.observeCrosshair(client); };
        crosshair.scriptToggle = "toggleCrosshairBlockInfo";
        crosshair.reset = [](Startup& game, FeatureReset reason) {
            std::lock_guard lock(game.crosshair.mutex);
            if (reason == FeatureReset::Session) game.crosshair.enabled = false;
            game.crosshair.target.reset();
        };
        Feature shulker{"shulkerPreview", "潜影盒预览", "HUD",
            {{"status", Access::Authorized, [](const FeatureCall& call) {
                return enabledState(call.game.inventorySelection.snapshot().enabled);
            }}, {"target", Access::Authorized, shulkerTarget}, {"hud", Access::Authorized, shulkerTarget}},
            {{"toggle", Access::Authorized, [](const FeatureCall& call) { return call.game.toggleShulkerPreview(); }},
             {"presentIcons", Access::Public, [](const FeatureCall& call) {
                 const cJSON* backdrop = cJSON_GetObjectItemCaseSensitive(call.args, "backdrop");
                 if (cJSON_IsNumber(backdrop))
                     call.game.nativeUiItems.setBackdropColor(static_cast<uint32_t>(backdrop->valuedouble));
                 const uint64_t rev = static_cast<uint64_t>(std::max<int64_t>(0, integerField(call.args, "revision")));
                 if (rev == 0) {
                     call.game.nativeUiItems.hideShulker();
                     Json empty = object();
                     cJSON_AddNumberToObject(empty.get(), "mask", 0);
                     return empty;
                 }
                 const NativeUiItemRenderer::ShulkerGrid grid{
                     floatField(call.args, "x"),
                     floatField(call.args, "y"),
                     floatField(call.args, "stepX"),
                     floatField(call.args, "stepY"),
                     floatField(call.args, "width"),
                     floatField(call.args, "height"),
                     floatField(call.args, "opacity"),
                 };
                 const uint32_t mask = call.game.nativeUiItems.presentShulker(rev, grid);
                 Json response = object();
                 cJSON_AddNumberToObject(response.get(), "mask", static_cast<double>(mask));
                 return response;
             }}}};
        shulker.reset = [](Startup& game, FeatureReset reason) {
            game.nativeUiItems.hideShulker();
            if (reason == FeatureReset::Session || reason == FeatureReset::World) game.nativeUiItems.invalidate();
            if (reason == FeatureReset::Session) game.inventorySelection.setEnabled(false);
        };
        Feature grid{"chunkGrid", "区块显示", "视觉",
            {{"status", Access::Authorized, [](const FeatureCall& call) { return call.game.chunkGrid.status(); }}},
            {{"toggle", Access::Authorized, [](const FeatureCall& call) { return call.game.toggleChunkGrid(); }},
             {"configure", Access::Authorized, [](const FeatureCall& call) {
                 return call.game.chunkGrid.configure(stringField(call.args, "mode"));
             }},
             {"page", Access::Script, [](const FeatureCall& call) {
                 return call.game.chunkGrid.page(call.game.worldRevision(), *call.args);
             }, false, true}}};
        grid.renders = [](const Startup& game) { return game.chunkGrid.enabled(); };
        grid.render = [](Startup& game, const FeatureRender& frame) { game.drawChunkGrid(frame); };
        grid.settings = ChunkGrid::schema;
        grid.reset = [](Startup& game, FeatureReset reason) {
            if (reason == FeatureReset::Session) game.chunkGrid.setEnabled(false);
            else game.chunkGrid.leave();
        };
        Feature atlas{"memoryAtlas", "探险图志", "探索",
            {{"status", Access::Authorized, [](const FeatureCall& call) { return call.game.atlasState(); }}},
            {{"toggle", Access::Authorized, atlasAction}, {"enable", Access::Authorized, atlasAction},
             {"disable", Access::Public, atlasAction}, {"pause", Access::Public, atlasAction},
             {"flush", Access::Public, atlasAction}, {"record", Access::Authorized, atlasAction},
             {"render", Access::Authorized, [](const FeatureCall& call) {
                 return call.game.atlasRender(*call.args, *call.buffers.output);
             }, true},
             {"pick", Access::Authorized, atlasAction},
             {"worldMarkers", Access::Authorized, [](const FeatureCall& call) {
                 return call.game.atlasWorldMarkers(*call.buffers.output);
             }, true},
             {"icons", Access::Authorized, atlasAction}, {"addIcon", Access::Authorized, atlasAction},
             {"add", Access::Authorized, atlasAction}, {"update", Access::Authorized, atlasAction},
             {"delete", Access::Authorized, atlasAction}}};
        atlas.tick = [](Startup& game, void* client) { game.observeHeldMap(client); };
        atlas.reset = [](Startup& game, FeatureReset reason) {
            if (reason != FeatureReset::World) game.atlasMaps.listen(0);
        };
        Feature chests{"chestMemory", "箱子记忆", "容器",
            {{"status", Access::Authorized, [](const FeatureCall& call) { return enabledState(call.game.chests.enabled()); }}},
            {{"toggle", Access::Authorized, [](const FeatureCall& call) { return call.game.chests.toggle(); }},
             {"save", Access::Authorized, [](const FeatureCall& call) { call.game.chests.commit(); return object(); }},
             {"search", Access::Authorized, [](const FeatureCall& call) {
                 if (!ChestMemory::validPage(call.args)) throw Error("invalid_argument", "箱子记忆查询参数无效");
                 return call.game.chestPage(*call.args);
             }}}};
        chests.tick = [](Startup& game, void* client) { game.observeChestWorld(client); };
        chests.reset = [](Startup& game, FeatureReset reason) {
            if (reason == FeatureReset::Session) game.chests.leave();
        };
        shulker.scriptToggle = "toggleShulkerPreview";
        grid.scriptToggle = "toggleChunkGrid";
        chests.scriptToggle = "toggleChestMemory";
        sky.scriptToggle = "toggleNightSkyWonder";
        depthOfField.scriptToggle = "toggleDepthOfField";
        outline.scriptToggle = "toggleEntityOutline";
        movementTrail.scriptToggle = "toggleMotionTrails";
        hearts.scriptToggle = "toggleHeartTrail";
        return std::array{std::move(xray), ContainerEspFeature::descriptor(), std::move(nightVision), std::move(sky),
            EnvironmentVisualFeatures::weather(), EnvironmentVisualFeatures::caustics(),
            std::move(depthOfField), BarrelRollFeature::descriptor(), DynamicLightFeature::descriptor(), FreeCamFeature::descriptor(), RenderAppearanceFeature::descriptor(), PlayerRenderFeature::descriptor(), ToolGlowFeature::descriptor(),
            ItemRenderAnimationFeature::dropped(), ItemRenderAnimationFeature::firstPerson(),
            std::move(outline),
            std::move(movementTrail), std::move(hearts),
            std::move(crosshair), std::move(shulker), std::move(grid), std::move(atlas), std::move(chests),
            ItemInfoHud::descriptor(),
            SoundEventObserver::descriptor(SoundEventObserver::Kind::Subtitles),
            SoundEventObserver::descriptor(SoundEventObserver::Kind::Compass),
            SoundEventObserver::descriptor(SoundEventObserver::Kind::Shaping),
            SoundEventObserver::descriptor(SoundEventObserver::Kind::Spatial),
            SubtleEffects::descriptor(),
            HitEffect::descriptor(), DeathDissolveFeature::descriptor(), WeaponTrailFeature::descriptor(),
            BuildingFeature::descriptor(), AutoFishingFeature::descriptor(), TrajectoryFeature::descriptor(),
            InventoryActions::descriptor(), HotbarRefillFeature::descriptor(), AutoToolFeature::descriptor(),
            AutoFarmerFeature::descriptor(), AutoBreedFeature::descriptor(), ChestPagerFeature::descriptor(),
            ScriptPlayerActions::descriptor()};
    }();
    return features;
}

void FeatureRegistry::restoreSettings(Startup& game, const cJSON& settings, const LoadNames& loadNames) {
    assert(cJSON_IsObject(&settings));
    for (const Feature& feature : all()) {
        if (!feature.settings) continue;
        const std::string id(feature.id);
        const cJSON* saved = cJSON_GetObjectItemCaseSensitive(&settings, id.c_str());
        if (!saved) continue;
        if (!cJSON_IsObject(saved)) throw Error("invalid_argument", "功能偏好需要对象");
        if (feature.settingsPersistedByFeature) {
            assert(feature.restoreSettings != nullptr);
            feature.restoreSettings(game, *saved);
            continue;
        }
        const FeatureCommand& configure = command(feature, "configure", true);
        const Json result = configure.invoke({game, "configure", saved, loadNames, {}});
        const cJSON* accepted = cJSON_GetObjectItemCaseSensitive(result.get(), "accepted");
        if (accepted && !cJSON_IsTrue(accepted)) throw Error("invalid_argument", "功能偏好配置未被接受");
    }
}

const Feature* FeatureRegistry::scriptToggle(std::string_view name) {
    for (const Feature& feature : all()) if (!feature.scriptToggle.empty() && feature.scriptToggle == name) return &feature;
    return nullptr;
}

Json FeatureRegistry::events(Startup& game, const cJSON& arguments) {
    const std::string_view type = cJSON_GetArrayItem(&arguments, 1)->valuestring;
    for (const Feature& feature : all())
        if (!feature.eventType.empty() && feature.eventType == type) return feature.events(game, arguments);
    if (type == "sound" || type == "fishingBite" || type == "attack" || type == "swing" ||
        type == "jump" || type == "hurt" || type == "itemRelease") {
        return game.scriptPlayerActions.events(game, type, cJSON_GetArrayItem(&arguments, 2)->valuestring,
            cJSON_GetArrayItem(&arguments, 3)->valuestring);
    }
    if (type == "hotbarSelection" && !game.hotbarSelection.ready())
        throw Error("event_observer_unavailable", "event_observer_unavailable");
    return game.inventorySelection.events(type, cJSON_GetArrayItem(&arguments, 2)->valuestring,
        cJSON_GetArrayItem(&arguments, 3)->valuestring);
}

const Feature* FeatureRegistry::find(std::string_view id) {
    const std::span<const Feature> features = all();
    const auto found = std::ranges::find(features, id, &Feature::id);
    if (found == features.end()) return nullptr;
    return &*found;
}

const FeatureCommand& FeatureRegistry::command(const Feature& feature, std::string_view name, bool action) {
    const std::vector<FeatureCommand>& commands = action ? feature.actions : feature.queries;
    const auto found = std::ranges::find(commands, name, &FeatureCommand::name);
    if (found == commands.end())
        throw Error("unsupported_operation", "未知功能操作 " + std::string(feature.id) + "/" + std::string(name));
    return *found;
}

Json FeatureRegistry::descriptors() {
    Json result = object();
    cJSON* rows = cJSON_AddArrayToObject(result.get(), "features");
    for (const Feature& feature : all()) {
        cJSON* row = cJSON_CreateObject();
        cJSON_AddItemToArray(rows, row);
        setString(row, "id", std::string(feature.id));
        setString(row, "title", feature.title);
        setString(row, "category", feature.category);
        const bool toggle = std::ranges::find(feature.actions, "toggle", &FeatureCommand::name) != feature.actions.end();
        cJSON_AddBoolToObject(row, "toggle", toggle);
        cJSON_AddBoolToObject(row, "settingsPersistedByFeature", feature.settingsPersistedByFeature);
        Json settings = feature.settings ? feature.settings() : Json(cJSON_CreateArray(), cJSON_Delete);
        cJSON_AddItemToObject(row, "settings", settings.release());
    }
    return result;
}

Json FeatureRegistry::enabledStates(Startup& game, const LoadNames& loadNames) {
    Json result = object();
    cJSON* rows = cJSON_AddArrayToObject(result.get(), "features");
    for (const Feature& feature : all()) {
        const auto toggleIt = std::ranges::find(feature.actions, "toggle", &FeatureCommand::name);
        if (toggleIt == feature.actions.end()) continue;
        const auto statusIt = std::ranges::find(feature.queries, "status", &FeatureCommand::name);
        assert(statusIt != feature.queries.end());
        const Json status = statusIt->invoke({game, "status", nullptr, loadNames, {}});
        const cJSON* enabledField = cJSON_GetObjectItemCaseSensitive(status.get(), "enabled");
        cJSON* row = cJSON_CreateObject();
        cJSON_AddItemToArray(rows, row);
        setString(row, "id", std::string(feature.id));
        setString(row, "title", feature.title);
        cJSON_AddBoolToObject(row, "enabled", cJSON_IsTrue(enabledField));
    }
    return result;
}

void FeatureRegistry::reset(Startup& game, FeatureReset reason) {
    for (const Feature& feature : all()) {
        if (feature.reset) feature.reset(game, reason);
    }
}

void FeatureRegistry::tick(Startup& game, void* client) {
    for (const Feature& feature : all()) {
        if (feature.tick) feature.tick(game, client);
    }
}

bool FeatureRegistry::renders(const Startup& game) {
    for (const Feature& feature : all()) {
        if (feature.renders && feature.renders(game)) return true;
    }
    return false;
}

void FeatureRegistry::postprocess(Startup& game, const FeatureRender& frame) {
    for (const Feature& feature : all()) {
        if (feature.postprocess && feature.renders && feature.renders(game)) feature.postprocess(game, frame);
    }
}

void FeatureRegistry::render(Startup& game, const FeatureRender& frame) {
    for (const Feature& feature : all()) {
        if (feature.render && feature.renders && feature.renders(game)) feature.render(game, frame);
    }
}

}

