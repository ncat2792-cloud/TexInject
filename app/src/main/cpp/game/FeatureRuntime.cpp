#include "Startup.h"
#include "script/Scripts.h"
#include <numbers>

namespace infinite::game {

bool Startup::xrayOutlineReady() const {
    using Kind = PlayerEnvironment::Kind;
    return clients.ready() && worlds.ready() && render.ready() && camera.ready() && updateError.empty() &&
        playerEnvironment.ready(Kind::Spatial) && playerEnvironment.ready(Kind::Blocks);
}

Json Startup::xrayStatus() const {
    std::lock_guard lock(operation);
    auto result = xray.status(xrayOutlineReady());
    const std::string renderErr = xray.renderError();
    setString(result.get(), "reason", xrayError.empty() ? renderErr : xrayError);
    return result;
}

void Startup::setXray(bool enabled) {
    std::lock_guard lock(operation);
    xray.setEnabled(enabled, xrayOutlineReady());
}

Json Startup::configureXray(const cJSON& request) {
    std::lock_guard lock(operation);
    xray.configure(request, xrayOutlineReady());
    auto result = xray.status(xrayOutlineReady());
    setString(result.get(), "reason", xrayError);
    return result;
}

void Startup::rebuildVisibleChunks(void* game) {
    if (!visibleWorld || !clients.ready() || !clientLevelGetter || !markVisibleChunks) return;
    void* client = clients.primary(game);
    if (!client) return;
    void* renderer = reinterpret_cast<void*(*)(void*)>(clientLevelGetter)(client);
    if (renderer) reinterpret_cast<void(*)(void*)>(markVisibleChunks)(renderer);
}

void Startup::syncAuthorization(void* game) {
    const bool active = authentication.authorized();
    if (observedAuthorized && !active) {
        playerActions.cancelAll();
        FeatureRegistry::reset(*this, FeatureReset::Session);
        if (xray.consumeRebuildRequest()) rebuildVisibleChunks(game);
    }
    observedAuthorized = active;
}

void Startup::tickXray(void* game) {
    if (xray.consumeRebuildRequest()) rebuildVisibleChunks(game);
    if (!xray.renders()) return;
    if (!visibleWorld || !xrayOutlineReady()) {
        xray.reset(false);
        return;
    }
    void* client = clients.primary(game);
    void* player = client ? clients.player(client) : nullptr;
    if (!player) {
        xray.outlineService().clear();
        return;
    }
    playerEnvironment.scanOres(player, client, xray.outlineService(), worlds.revision(), xray.prepareCache());
}

void Startup::drawXray(const FeatureRender& frame) {
    geometry.clear();
    bool depthTest = true;
    xray.append(frame.world, frame.view.eye, geometry, depthTest);
    if (geometry.empty()) return;
    try {
        worldBatch.drawGlowGeometry(frame.view, geometry, frame.viewport, depthTest);
    } catch (const Error& error) {
        xray.failed(error);
    }
}

Json Startup::nightVisionStatus() const {
    std::lock_guard lock(operation);
    auto result = nightVision.status();
    setString(result.get(), "reason", nightVisionError);
    return result;
}

void Startup::setNightVision(bool enabled) {
    std::lock_guard lock(operation);
    nightVision.setEnabled(enabled);
}

bool Startup::nightSkyReady() const {
    using Kind = PlayerEnvironment::Kind;
    return clients.ready() && worlds.ready() && render.ready() && camera.ready() && updateError.empty() &&
        playerEnvironment.ready(Kind::Spatial) && playerEnvironment.ready(Kind::Clock);
}

bool Startup::heartTrailReady() const {
    return clients.ready() && worlds.ready() && render.ready() && camera.ready() && updateError.empty() &&
        playerEnvironment.ready(PlayerEnvironment::Kind::Spatial);
}

Json Startup::heartTrailStatus() const {
    std::lock_guard lock(operation);
    return heartTrail.status(heartTrailReady());
}

void Startup::setHeartTrail(bool enabled) {
    std::lock_guard lock(operation);
    if (enabled && !heartTrailReady())
        throw Error("feature_unavailable", "爱心拖尾需要世界渲染、相机和玩家位置");
    heartTrail.setEnabled(enabled);
}

void Startup::configureHeartTrail(const cJSON& request) {
    heartTrail.configure(request);
}

Json Startup::nightSkyStatus() const {
    std::lock_guard lock(operation);
    std::lock_guard sky(nightSky.mutex);
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "ready", nightSkyReady());
    cJSON_AddBoolToObject(result.get(), "enabled", nightSky.enabled);
    setString(result.get(), "reason", nightSky.error);
    return result;
}

void Startup::setNightSky(bool enabled) {
    std::lock_guard lock(operation);
    if (enabled && !nightSkyReady())
        throw Error("feature_unavailable", "夜空奇观需要世界渲染、相机和游戏时钟");
    std::lock_guard sky(nightSky.mutex);
    nightSky.enabled = enabled;
    nightSky.brightness = 0;
    nightSky.error.clear();
}

void Startup::observeNightSky(void* game) {
    if (!nightSky.enabled || !visibleWorld || !authentication.authorized()) return;
    std::lock_guard lock(nightSky.mutex);
    if (!nightSky.enabled || !visibleWorld) return;
    nightSky.revision = worlds.revision();
    void* player = clients.player(clients.primary(game));
    nightSky.brightness = player ? playerEnvironment.nightSkyBrightness(player) : 0;
    nightSky.sampled = std::chrono::steady_clock::now();
}

float Startup::nightSkyBrightness(uint64_t revision) const {
    if (!nightSky.enabled) return 0;
    std::lock_guard lock(nightSky.mutex);
    constexpr std::chrono::milliseconds freshness{2000};
    if (nightSky.revision != revision || std::chrono::steady_clock::now() - nightSky.sampled > freshness)
        return 0;
    return nightSky.brightness;
}

Json Startup::toggleShulkerPreview() {
    std::lock_guard lock(operation);
    const bool enable = !inventorySelection.snapshot().enabled;
    if (enable && (!inventorySelection.ready() || !inventoryReader.ready() || !inventoryReader.inspectionReady() ||
        !clients.ready() || !worlds.ready() || !updateError.empty()))
        throw Error("feature_unavailable", "潜影盒预览不可用，请检查背包和游戏更新入口");
    inventorySelection.setEnabled(enable);
    return featureState("shulkerPreview");
}

Json Startup::heldItemInfo() {
    const char* unavailable = nullptr;
    {
        std::lock_guard lock(operation);
        if (!inventoryReader.inspectionReady()) unavailable = "inventory_inspection_unavailable";
    }
    Json result = scriptSample([this](void* player, void*) {
        return inventoryReader.inspectHeldItem(player);
    }, unavailable);
    cJSON_AddNumberToObject(result.get(), "iconRevision", static_cast<double>(reload.iconRevision()));
    return result;
}

Json Startup::cameraPresentationState() {
    const uint64_t revision = worlds.revision();
    Json result = object();
    cJSON_AddNumberToObject(result.get(), "schema", 1);
    setString(result.get(), "worldRevision", std::to_string(revision));
    cJSON_AddItemToObject(result.get(), "playerView", scriptPlayerView().release());
    cJSON_AddItemToObject(result.get(), "perspective", scriptCameraPerspective().release());
    cJSON_AddItemToObject(result.get(), "camera", camera.position(revision).release());
    return result;
}

Json Startup::previewedShulker() {
    constexpr std::chrono::milliseconds timeout(700);
    const auto stamp = [this](Json result) {
        cJSON_DeleteItemFromObjectCaseSensitive(result.get(), "iconRevision");
        cJSON_AddNumberToObject(result.get(), "iconRevision", static_cast<double>(reload.iconRevision()));
        return result;
    };
    const uint64_t session = authentication.resourceGeneration();
    const InventorySelection::Snapshot selection = inventorySelection.snapshot();
    if (!selection.enabled) return stamp(InventoryReader::previewError("feature_disabled"));
    try {
        Json result = update.read([this, selection, session](void* game) {
            if (inventorySelection.snapshot() != selection)
                return InventoryReader::previewError("native_preview_selection_changed");
            if (authentication.resourceGeneration() != session) return InventoryReader::previewError("session_reset");
            void* player = clients.player(clients.primary(game));
            if (!player) return InventoryReader::previewError("player_unavailable");
            return inventoryReader.previewShulker(player, selection.slot,
                [this](const void* outerStack, const std::string& fingerprint,
                    const std::vector<std::pair<int, int>>& listIndices) {
                    return nativeUiItems.captureShulker(outerStack, fingerprint, listIndices);
                });
        }, timeout);
        if (authentication.resourceGeneration() != session) return stamp(InventoryReader::previewError("session_reset"));
        if (inventorySelection.snapshot() != selection)
            return stamp(InventoryReader::previewError("native_preview_selection_changed"));
        return stamp(std::move(result));
    } catch (const Error& error) {
        if (error.code == "game_update_timeout") return stamp(InventoryReader::previewError("game_thread_timeout"));
        return stamp(InventoryReader::previewError(error.code));
    }
}

Json Startup::toggleChunkGrid() {
    std::lock_guard lock(operation);
    const bool enable = !chunkGrid.enabled();
    if (enable && (!clients.ready() || !worlds.ready() || !render.ready() || !camera.ready() ||
        !playerEnvironment.ready(PlayerEnvironment::Kind::Spatial) || !updateError.empty()))
        throw Error("feature_unavailable", "区块显示需要世界渲染、相机和玩家位置");
    chunkGrid.setEnabled(enable);
    return chunkGrid.status();
}

void Startup::presentWorld(bool visible) {
    visibleWorld = visible;
    if (!visible) {
        playerActions.cancelAll();
        FeatureRegistry::reset(*this, FeatureReset::Pause);
        camera.pause();
        playerEnvironment.clearPlayerAnchor();
        if (const std::shared_ptr<script::Scripts> owner = scripts.lock()) owner->clearProjectedLabels();
    }
}

void Startup::observeRenderPlayer(void* game) {
    if (!visibleWorld) return;
    const bool grid = chunkGrid.enabled();
    const bool hearts = heartTrail.enabled();
    const bool trail = movementTrail.enabled();
    const std::shared_ptr<script::Scripts> owner = scripts.lock();
    const bool tracking = owner && owner->drawingWorld();
    if ((!grid && !tracking && !hearts && !trail) || !clients.ready() ||
        !playerEnvironment.ready(PlayerEnvironment::Kind::Spatial))
        return;
    const uint64_t revision = worlds.revision();
    void* player = clients.player(clients.primary(game));
    if (!player || !authentication.authorized()) {
        chunkGrid.leave();
        heartTrail.leave();
        movementTrail.leave();
        playerEnvironment.clearPlayerAnchor();
        return;
    }
    try {
        const PlayerEnvironment::Position position = playerEnvironment.playerPosition(player);
        if (grid) chunkGrid.observe(revision, position.point);
        if (tracking || trail) {
            playerEnvironment.trackPlayer(player, revision, position);
        }
        if (tracking) {
            if (playerObservation.targetsReady()) {
                const std::vector<uint64_t> keys = owner->drawingEntityKeys(revision);
                playerEnvironment.trackEntities(player, revision, keys);
            }
        }
        if (hearts)
            heartTrail.observe(revision, player, {position.point[0], position.feetY, position.point[2]}, HeartTrail::Clock::now());
    } catch (const Error& error) {
        if (error.code != "player_position_unavailable") throw;
        chunkGrid.leave();
        heartTrail.leave();
        movementTrail.leave();
        playerEnvironment.clearPlayerAnchor();
    }
}

Json Startup::scriptDrawView(std::string_view revision) {
    const uint64_t world = worlds.revision();
    if (revision != std::to_string(world)) throw Error("world_changed", "world_changed");
    Json frame = camera.projection(world);
    worlds.requireRevision(world);
    return frame;
}

void Startup::beginWorldDraw() {
    const bool admitted = visibleWorld && authentication.authorized();
    const bool wantPose = admitted && playerRender.beginRenderFrame(worlds.revision(), PlayerRender::Clock::now());
    actorModels.beginFrame(admitted && entityOutline.enabled(), wantPose, admitted && deathDissolve.enabled());
}

void Startup::drawWorld() {
    actorModels.endFrame();
    if (!visibleWorld) return;
    const bool projection = camera.projectionRequested();
    const std::shared_ptr<script::Scripts> owner = scripts.lock();
    const bool drawing = owner && owner->drawingWorld();
    const uint64_t revision = worlds.revision();
    if (!projection && !drawing && !FeatureRegistry::renders(*this)) return;
    if (!authentication.authorized()) return;
    const std::optional<CameraSnapshot::View> view = camera.frame(revision);
    if (!view || revision != worlds.revision()) return;
    const std::optional<render::WorldBatch::Viewport> bounds = render::WorldBatch::viewport();
    if (!bounds) return;
    if (projection) camera.present(*view, revision, render.completedFrames(), bounds->at(2), bounds->at(3));
    if (!render::WorldBatch::overlayTargetReady()) return;
    if (deathDissolve.enabled()) {
        try {
            // Blit pending death tiles that reference the previous frame BEFORE capturing this frame.
            for (const DeathDissolve::AtlasCapture& job : deathDissolve.drainAtlasCaptures()) {
                worldBatch.captureDissolveTile(job.slot, job.uvRect);
            }
            worldBatch.captureDissolveHistory(*bounds);
            const std::vector<ActorModelCapture::CapturedActor>& captured = actorModels.actorMeshes();
            std::vector<DeathDissolve::FrameActorModel> frameModels;
            frameModels.reserve(captured.size());
            for (const ActorModelCapture::CapturedActor& entry : captured) {
                frameModels.push_back({entry.actor, entry.runtimeId, entry.triangles, entry.cubes});
            }
            deathDissolve.cacheFrameModels(revision, frameModels, view->eye, view->matrix);
            for (const DeathDissolve::AtlasCapture& job : deathDissolve.drainAtlasCaptures()) {
                worldBatch.captureDissolveTile(job.slot, job.uvRect);
            }
        } catch (const Error& error) {
            deathDissolve.failed(error);
        }
    }
    const FeatureRender featureFrame{*view, *bounds, revision};
    FeatureRegistry::postprocess(*this, featureFrame);
    if (drawing) {
        const std::vector<PlayerEnvironment::EntityAnchor> entities = playerEnvironment.entityAnchors(revision);
        owner->renderWorld(revision, *view, *bounds, render::WorldBatch::surface(*bounds),
            playerEnvironment.playerAnchor(revision), geometry, entities);
        try {
            if (!geometry.empty()) worldBatch.drawGeometry(*view, geometry, *bounds);
        } catch (const Error& error) {
            owner->drawingFailed(error);
        }
    }
    FeatureRegistry::render(*this, featureFrame);
}

void Startup::drawNightSky(const FeatureRender& frame) {
    std::lock_guard lock(nightSky.mutex);
    constexpr std::chrono::milliseconds freshness{2000};
    const auto now = std::chrono::steady_clock::now();
    if (!visibleWorld || !nightSky.enabled || nightSky.brightness <= 0 ||
        nightSky.revision != frame.world || now - nightSky.sampled > freshness) return;
    const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
    try {
        worldBatch.drawNightSky(frame.view, frame.world, nightSky.brightness, nowMs);
    } catch (const Error& error) {
        nightSky.error = error.what();
        nightSky.enabled = false;
    }
}

void Startup::drawHeartTrail(const FeatureRender& frame) {
    geometry.clear();
    heartTrail.append(frame.world, frame.view.matrix, HeartTrail::Clock::now(), geometry);
    if (geometry.empty()) return;
    try {
        worldBatch.drawGeometry(frame.view, geometry, frame.viewport);
    } catch (const Error& error) {
        heartTrail.failed(error);
    }
}

void Startup::drawChunkGrid(const FeatureRender& frame) {
    const std::optional<ChunkGrid::Frame> grid = chunkGrid.frame(frame.world);
    if (!grid) return;
    try {
        worldBatch.draw(frame.view, *grid, frame.viewport);
    } catch (const Error& error) {
        chunkGrid.failed(grid->generation, error.what());
    }
}

Json Startup::toggleCrosshair() {
    std::lock_guard lock(operation);
    std::lock_guard guard(crosshair.mutex);
    if (!crosshair.enabled) {
        using Kind = PlayerEnvironment::Kind;
        if (!clients.ready() || !worlds.ready() || !updateError.empty() || !playerEnvironment.ready(Kind::Blocks) ||
            !playerEnvironment.ready(Kind::Aim) || !playerEnvironment.ready(Kind::Health) || !playerEnvironment.ready(Kind::Crosshair))
            throw Error("feature_unavailable", "准星信息不可用，请检查 C 层 Hook 或版本");
    }
    crosshair.target.reset();
    crosshair.enabled = !crosshair.enabled;
    return featureState("crosshairBlockInfo");
}

void Startup::observeCrosshair(void* game) {
    using Clock = std::chrono::steady_clock;
    constexpr std::chrono::milliseconds interval(50);
    if (!crosshair.enabled) return;
    const Clock::time_point now = Clock::now();
    const uint64_t revision = worlds.revision();
    std::lock_guard lock(crosshair.mutex);
    if (!crosshair.enabled || !authentication.authorized()) return;
    if (crosshair.target && crosshair.world == revision && now - crosshair.captured < interval) return;
    void* client = clients.primary(game);
    void* player = clients.player(client);
    if (!player) {
        crosshair.target.reset();
        return;
    }
    try {
        crosshair.target = playerEnvironment.aim(player, client, PlayerEnvironment::AimMode::Crosshair, revision);
    } catch (const Error& error) {
        crosshair.target = PlayerEnvironment::crosshairError(error.code.c_str());
    }
    crosshair.captured = now;
    crosshair.world = revision;
}

Json Startup::crosshairTarget() const {
    constexpr std::chrono::milliseconds expiry(300);
    std::lock_guard lock(crosshair.mutex);
    if (!crosshair.enabled) {
        Json result = PlayerEnvironment::crosshairError("feature_disabled");
        cJSON_SetValuestring(cJSON_GetObjectItemCaseSensitive(result.get(), "source"), "latest_hit_result");
        return result;
    }
    if (!crosshair.target || crosshair.world != worlds.revision() || std::chrono::steady_clock::now() - crosshair.captured > expiry)
        return PlayerEnvironment::crosshairError("no_target_in_range");
    return Json(cJSON_Duplicate(crosshair.target.get(), true), cJSON_Delete);
}

Json Startup::atlasState() const {
    std::lock_guard lock(journalMutex);
    return journal.status(worlds.revision());
}

Json Startup::featureState(std::string_view name) {
    const Feature* feature = FeatureRegistry::find(name);
    if (!feature && name == "toggleDepthOfFieldPreservingSettings") feature = FeatureRegistry::find("depthOfField");
    if (!feature) feature = FeatureRegistry::scriptToggle(name);
    if (feature && name != "building") {
        const FeatureCommand& status = FeatureRegistry::command(*feature, "status", false);
        const LoadNames names;
        return status.invoke({*this, "status", nullptr, names, {}});
    }
    Json result = object();
    cJSON_AddFalseToObject(result.get(), "ready");
    setString(result.get(), "error", "unknown_feature");
    return result;
}

void Startup::observeChestWorld(void* game) {
    if (!chests.enabled() || !worlds.identityReady()) return;
    using Clock = std::chrono::steady_clock;
    const Clock::time_point now = Clock::now();
    if (worlds.revision() == observedChestRevision && now < nextChestWorld) return;
    if (!authentication.authorized()) {
        chests.enter(0, {}, 0);
        return;
    }
    try {
        const std::optional<WorldSession::Snapshot> identity = worlds.snapshot(game);
        if (!identity) {
            chests.enter(0, {}, 0);
            return;
        }
        chests.enter(identity->generation, identity->worldId, identity->dimension);
        observedChestRevision = identity->generation;
        nextChestWorld = now + std::chrono::milliseconds(250);
    } catch (const Error& error) {
        if (error.code != "game_world_changed") throw;
        chests.enter(0, {}, 0);
    }
}

Json Startup::chestPage(const cJSON& arguments) {
    const uint64_t revision = worlds.revision();
    chests.commit(true);
    Json page = chests.page(revision, arguments);
    worlds.requireRevision(revision);
    return page;
}

void Startup::observeHeldMap(void* game) {
    if (!atlasMaps.pending()) return;
    if (!authentication.authorized()) {
        atlasMaps.listen(0);
        return;
    }
    const uint64_t revision = worlds.revision();
    void* player = clients.player(clients.primary(game));
    std::optional<atlas::HeldMap> held;
    if (player) {
        try {
            held = inventoryReader.heldMap(player);
        } catch (const Error& error) {
            if (error.code == "inventory_wire") return atlasMaps.interrupted(revision, error.what());
            if (error.code != "inventory_unavailable") throw;
        }
    }
    atlasMaps.observe(revision, held);
}

void Startup::recordAtlas(bool viewing) {
    const atlas::SurveyPlan plan = journal.plan();
    const uint64_t revision = worlds.revision();
    const bool trackMaps = inventoryReader.ready() && inventoryReader.inspectionReady();
    const uint64_t generation = authentication.resourceGeneration();
    if (trackMaps) atlasMaps.listen(revision);
    // The game thread can finish a capture after its waiting worker has timed out.
    const std::shared_ptr<atlas::Survey> sample = std::make_shared<atlas::Survey>();
    sample->viewing = viewing;
    update.read([this, sample, plan, revision](void* game) {
        worlds.requireRevision(revision);
        const std::optional<WorldSession::Snapshot> identity = worlds.snapshot(game);
        if (!identity) return object();
        constexpr size_t prefixBytes = std::string_view("stable:v1:").size();
        constexpr size_t digestBytes = 64;
        sample->world = identity->worldId.substr(prefixBytes, digestBytes);
        sample->session = revision;
        sample->tick = update.tick();
        sample->dimension = identity->dimension;
        void* client = clients.primary(game);
        playerEnvironment.survey(identity->player, client, plan, *sample);
        if (sample->viewing && playerObservation.ready(PlayerObservation::Kind::Mount)) {
            const Json mount = playerObservation.sample(PlayerObservation::Kind::Mount, identity->player, client);
            sample->mount = atlas::mountName(*mount);
        }
        if (playerObservation.ready(PlayerObservation::Kind::Hud)) {
            Json hud = playerObservation.sample(PlayerObservation::Kind::Hud, identity->player, client);
            const std::string state = stringField(hud.get(), "state");
            if (state != "unknown") sample->hudVisible = state == "visible";
        }
        return object();
    }, std::chrono::seconds(1));
    authentication.publishResources(generation, [this, revision] { worlds.requireRevision(revision); });
    std::lock_guard lock(journalMutex);
    if (sample->world.empty()) {
        atlasMaps.listen(0);
        journal.leave();
        return;
    }
    if (trackMaps) sample->findings = atlasMaps.collect(revision);
    else sample->findings.problem = "当前版本无法读取手持探索地图";
    journal.observe(std::move(*sample));
}

}
