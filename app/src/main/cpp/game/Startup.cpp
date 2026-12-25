#include "Startup.h"
#include "ItemRenderAnimationFeature.h"
#include "ToolGlowFeature.h"
#include "ResourceRead.h"
#include "platform/net/ItemStackResponse.h"
#include "script/Scripts.h"
#include <charconv>

namespace infinite::game {

namespace {

template <typename Fn>
void installChecked(std::string& errorSlot, Fn&& fn) {
    try {
        fn();
        errorSlot.clear();
    } catch (const Error& error) {
        errorSlot = error.what();
    }
}

} // namespace

Startup::Startup(std::string dataDirectory, const std::string& filesDirectory, auth::Session& authentication, resource::ResourceStore& resources,
    resource::PackLibrary& library)
    : building(std::filesystem::path(filesDirectory) / "building-execution.bin"),
      authentication(authentication), resources(resources), library(library), source(std::move(dataDirectory), authentication),
      stacks(source), reload(source, stacks, render, worlds, clients), xray(authentication),
      nightVision(authentication, clients, worlds), inventorySelection(worlds, authentication),
      playerActionPort(clients, worlds, playerObservation, nativeBlockUse, playerEnvironment), camera(worlds),
      journal(std::filesystem::path(filesDirectory) / "memory_atlas") {
    playerActionPort.attackSubmitted = [this](std::array<double, 3> point) {
        const auto now = HitEffect::Clock::now();
        const uint64_t revision = worlds.revision();
        hitEffect.observe(revision, point, now);
        weaponTrail.observe(revision, point, now);
        itemRenderAnimation.attack();
        subtleEffects.impact(revision, point, now);
        scriptPlayerActions.observeAttack(revision, point);
    };
    autoFishing.onBite = [this](uint32_t entity) {
        scriptPlayerActions.observeFishingBite(worlds.revision(), entity);
    };
    playerActionPort.freezeInput = [this] { return freeCamera.active(); };
    camera.rollAngle = [this](uint64_t world) { return barrelRoll.presentRoll(world, BarrelRoll::Clock::now()); };
    ItemRenderAnimationFeature::attach(*this);
    ToolGlowFeature::attach(*this);
    worlds.receivedBody = [this](uint64_t revision, uint32_t id, std::string_view body, const void* connection, size_t headerSize) {
        constexpr uint32_t mapItemData = 0x43;
        const bool chest = ChestMemory::accepts(id);
        const bool fishing = headerSize == 1 && autoFishing.accepts(id);
        const bool stackResponse = id == net::itemStackResponsePacket;
        if (id == DeathDissolve::actorEventPacket && this->authentication.authorized()) {
            deathDissolve.receiveActorEvent(revision, body);
            playerRender.observeHurtPacket(revision, body, PlayerRender::Clock::now());
        }
        if (id == net::buildingRpcPacket && this->authentication.authorized() && worlds.matchesConnection(revision, connection)) {
            const std::optional<uint64_t> generation = worlds.connectionGeneration(revision);
            if (generation) building.receive({revision, *generation, this->authentication.resourceGeneration()}, body);
        }
        if (stackResponse || id == ChestMemory::open || id == ChestMemory::close ||
            id == ChestMemory::content || id == ChestMemory::slot) {
            inventoryPort.receive(revision, connection, id, body);
        }
        if (id != mapItemData && !chest && !fishing && !stackResponse) return;
        if (!this->authentication.authorized()) return;
        if (id == mapItemData) atlasMaps.receive(revision, body);
        if (fishing && worlds.matchesConnection(revision, connection)) autoFishing.receive(revision, id, body);
        if (!chest) return;
        chests.receive(revision, id, body);
        if (headerSize != 1 || (id != ChestMemory::content && id != ChestMemory::slot)) return;
        const std::shared_ptr<script::Scripts> owner = scripts.lock();
        if (owner && owner->watchingInventory() && worlds.matchesConnection(revision, connection))
            inventorySelection.receive(revision, id, body);
    };
    render.beforeDraw = [this] { beginWorldDraw(); };
    render.afterDraw = [this] { drawWorld(); };
    update.observe([this](void* game) {
        beginInventoryFrame(game);
        playerActionPort.before(game, playerActions, visibleWorld && this->authentication.authorized());
        miningObservation.beginInput(game);
    }, [this](void* game) {
        miningObservation.endInput();
        const bool admitted = visibleWorld && this->authentication.authorized();
        playerActionPort.after(game, playerActions, admitted);
        endInventoryFrame(game);
        syncAuthorization(game);
        const uint64_t revision = worlds.revision();
        if (featureWorld != revision) { FeatureRegistry::reset(*this, FeatureReset::World); featureWorld = revision; }
        worlds.publish(game);
        actorModels.setLocalPlayer((admitted && clients.ready()) ? clients.player(clients.primary(game)) : nullptr);
        observeRenderPlayer(game);
        FeatureRegistry::tick(*this, game);
        if (admitted) inventoryPort.observe(game, [this] { return visibleWorld && this->authentication.authorized(); });
        inventoryPort.native.endFrame();
    });
}

void Startup::authorize() {
    std::lock_guard lock(operation);
    auto grant = authentication.resources();
    resources.refresh();
    if (authorizedSession != grant.session) {
        worlds.changed();
        playerActions.cancelAll();
        FeatureRegistry::reset(*this, FeatureReset::Session);
    }
    authorizedSession = grant.session;
    preparedSession.reset();
}

void Startup::prepare() {
    std::lock_guard lock(operation);
    if (reload.busy()) throw Error("resource_reload_busy", "资源重载正在进行");
    if (!authorizedSession) throw Error("startup_sequence", "请先确认启动授权");
    authentication.publishResources(*authorizedSession, [] {});
    if (!signatures) {
        signatures = std::make_unique<Signatures>(Image::minecraft());
        signatures->prepare();
    }
    source.install(*signatures, hooks);
    source.prepare(library);
    ResourceRead::install(signatures->image(), hooks, authentication);
    installChecked(xrayError, [&] { xray.install(*signatures, hooks); });
    try {
        clientLevelGetter = signatures->resolve("HotReload_ClientLevelGetter");
        markVisibleChunks = signatures->resolve("HotReload_MarkVisibleChunks");
    } catch (const Error&) { clientLevelGetter = 0; markVisibleChunks = 0; }
    installChecked(updateError, [&] { update.install(*signatures, hooks); });
    installChecked(worldError, [&] { worlds.install(*signatures, hooks); });
    if (worlds.ready()) installChecked(identityError, [&] { worlds.installIdentity(*signatures, hooks, clients); });
    if (updateError.empty() && worlds.ready()) installChecked(nightVisionError, [&] { nightVision.install(*signatures); });
    else nightVisionError = "夜视需要游戏更新和世界生命周期入口";
    for (size_t index = 0; index < playerObservationErrors.size(); ++index) {
        installChecked(playerObservationErrors[index], [&] { playerObservation.install(static_cast<PlayerObservation::Kind>(index), *signatures); });
    }
    installChecked(playerActionError, [&] { playerActionPort.install(*signatures); });
    installChecked(playerAttackHookError, [&] { playerActionPort.installAttackObservation(*signatures, hooks); });
    installChecked(autoFishingError, [&] { autoFishing.install(*signatures, hooks); });
    installChecked(trajectoryError, [&] { trajectory.install(*signatures); });
    prepareInventory(*signatures);
    installChecked(buildingRpcError, [&] { buildingRpc.install(*signatures); });
    installChecked(commandBlockError, [&] { commandBlock.install(*signatures); });
    for (size_t index = 0; index < environmentErrors.size(); ++index) {
        installChecked(environmentErrors[index], [&] { playerEnvironment.install(static_cast<PlayerEnvironment::Kind>(index), *signatures); });
    }
    installChecked(cameraError, [&] { camera.install(*signatures, hooks); });
    installChecked(actorModelsError, [&] { actorModels.install(*signatures, hooks); });
    try { soundEvents.install(*signatures, hooks); }
    catch (const Error& error) { soundEvents.failed(error); }
    try { itemRenderAnimation.install(*signatures, hooks); }
    catch (const Error& error) { itemRenderAnimation.fail(error); }
    installChecked(blockStatesError, [&] { blockStates.install(*signatures); });
    installChecked(blockEntitiesError, [&] { blockEntities.install(*signatures); });
    try { startupProgress.install(*signatures, hooks); }
    catch (const Error&) {}
    try {
        stacks.install(*signatures, hooks);
        if (updateError.empty() && worlds.ready()) reload.install(*signatures, hooks, update);
    } catch (const Error&) {
        // Each resource service retains its installation error for gameStatus().
    }
    authentication.publishResources(*authorizedSession, [&] { preparedSession = authorizedSession; });
}

void Startup::release() {
    std::lock_guard lock(operation);
    if (!preparedSession) throw Error("startup_unprepared", "资源启动入口尚未准备完成");
    authentication.publishResources(*preparedSession, [&] { source.release(); });
}

Json Startup::gameStatus() const {
    std::lock_guard lock(operation);
    Json result = object();
    cJSON_AddItemToObject(result.get(), "chunkGrid", chunkGrid.status().release());
    Json tick = update.status();
    setString(tick.get(), "reason", updateError);
    cJSON_AddItemToObject(result.get(), "update", tick.release());
    Json world = object();
    cJSON_AddBoolToObject(world.get(), "installed", worlds.ready());
    setString(world.get(), "revision", std::to_string(worlds.revision()));
    setString(world.get(), "reason", worldError);
    cJSON_AddItemToObject(result.get(), "world", world.release());
    Json identity = object();
    cJSON_AddBoolToObject(identity.get(), "installed", worlds.identityReady());
    constexpr std::array<const char*, static_cast<size_t>(PlayerObservation::Kind::Count)> playerFields = {
        "playerView", "playerEffects", "cameraPerspective", "movementInput", "mount", "fishingFloat",
        "hud", "mining", "itemUse", "interactionRange"};
    cJSON* reasons = cJSON_AddObjectToObject(identity.get(), "playerReasons");
    for (size_t index = 0; index < playerObservationErrors.size(); ++index) {
        cJSON_AddBoolToObject(identity.get(), playerFields[index], playerObservation.ready(static_cast<PlayerObservation::Kind>(index)));
        setString(reasons, playerFields[index], playerObservationErrors[index]);
    }
    setString(identity.get(), "reason", identityError);
    cJSON_AddItemToObject(result.get(), "identity", identity.release());
    cJSON_AddItemToObject(result.get(), "inventory", inventoryStatus().release());
    cJSON* actions = cJSON_AddObjectToObject(result.get(), "playerActions");
    constexpr std::array<const char*, static_cast<size_t>(PlayerActions::Kind::Count)> actionNames = {
        "look", "move", "jump", "mine", "place", "use", "attack", "interact"};
    cJSON* actionReasons = cJSON_AddObjectToObject(actions, "reasons");
    for (size_t index = 0; index < actionNames.size(); ++index) {
        const PlayerActions::Kind kind = static_cast<PlayerActions::Kind>(index);
        cJSON_AddBoolToObject(actions, actionNames[index], playerActionPort.ready(kind));
        setString(actionReasons, actionNames[index], playerActionPort.error(kind));
    }
    setString(actions, "reason", playerActionError);
    setString(actions, "observationReason", playerAttackHookError);
    setString(actions, "fishingObservationReason", autoFishingError);
    setString(result.get(), "trajectoryReason", trajectoryError);
    cJSON_AddBoolToObject(result.get(), "buildingRpc", buildingRpc.ready());
    setString(result.get(), "buildingRpcReason", buildingRpcError);
    cJSON_AddBoolToObject(result.get(), "commandBlock", commandBlock.ready());
    setString(result.get(), "commandBlockReason", commandBlockError);
    const auto addMod = [&](const char* key, bool ok, const std::string& reason) {
        cJSON* obj = cJSON_AddObjectToObject(result.get(), key);
        cJSON_AddBoolToObject(obj, "installed", ok);
        setString(obj, "reason", reason);
    };
    addMod("camera", camera.ready(), cameraError);
    addMod("actorModels", actorModels.ready(), actorModelsError);
    addMod("blockStates", blockStates.ready(), blockStatesError);
    addMod("blockEntities", blockEntities.ready(), blockEntitiesError);
    cJSON* environment = cJSON_AddObjectToObject(result.get(), "environment");
    constexpr std::array<const char*, static_cast<size_t>(PlayerEnvironment::Kind::Count)> environmentFields = {
        "spatial", "blocks", "clock", "identifiers", "rotation", "state", "health", "hunger", "hardness", "climate", "ray", "surface", "aim", "crosshairBlockInfo"};
    cJSON* environmentReasons = cJSON_AddObjectToObject(environment, "reasons");
    for (size_t index = 0; index < environmentErrors.size(); ++index) {
        cJSON_AddBoolToObject(environment, environmentFields[index], playerEnvironment.ready(static_cast<PlayerEnvironment::Kind>(index)));
        setString(environmentReasons, environmentFields[index], environmentErrors[index]);
    }
    cJSON_AddItemToObject(result.get(), "resources", stacks.status().release());
    cJSON_AddItemToObject(result.get(), "reload", reload.status().release());
    Json observation = xray.status(xrayOutlineReady());
    setString(observation.get(), "reason", xrayError);
    cJSON_AddItemToObject(result.get(), "xray", observation.release());
    Json night = nightVision.status();
    setString(night.get(), "reason", nightVisionError);
    cJSON_AddItemToObject(result.get(), "nightVision", night.release());
    return result;
}

Json Startup::resourceStack() {
    const auto generation = authentication.resourceGeneration();
    auto result = update.read([this](void* game) { return stacks.capture(game); }, std::chrono::seconds(1));
    authentication.publishResources(generation, [] {});
    return result;
}
Json Startup::loadedPacks() {
    const auto generation = authentication.resourceGeneration();
    auto result = update.read([this](void* game) { return stacks.loadedPacks(game); }, std::chrono::seconds(1));
    authentication.publishResources(generation, [] {});
    return result;
}
Json Startup::scriptResourceStack() {
    if (!worlds.ready()) throw Error("game_world", "世界生命周期入口尚未安装");
    const auto generation = authentication.resourceGeneration();
    const auto revision = worlds.revision();
    auto result = update.read([this, revision](void* game) {
        worlds.requireRevision(revision);
        auto snapshot = stacks.scriptCapture(game, revision);
        worlds.requireRevision(revision);
        return snapshot;
    }, std::chrono::seconds(1));
    authentication.publishResources(generation, [&] { worlds.requireRevision(revision); });
    return result;
}
Json Startup::reloadResources() { std::lock_guard lock(operation); return reload.request(library); }
void Startup::cancelReload(const std::string& request) { reload.cancel(request); }
Json Startup::reloadStatus() const { return reload.status(); }
Json Startup::scriptReloadStatus() const { return reload.scriptStatus(); }

Json Startup::scriptWorldIdentity() { return scriptWorld(std::nullopt); }
Json Startup::scriptPlayerView() { return scriptWorld(PlayerObservation::Kind::View); }
Json Startup::scriptPlayerEffects() { return scriptWorld(PlayerObservation::Kind::Effects); }
Json Startup::scriptCameraPerspective() { return scriptWorld(PlayerObservation::Kind::Perspective); }
Json Startup::scriptMovementInput() { return scriptWorld(PlayerObservation::Kind::Movement); }
Json Startup::scriptMountState() { return scriptWorld(PlayerObservation::Kind::Mount); }
Json Startup::scriptFishingFloat() { return scriptWorld(PlayerObservation::Kind::FishingFloat); }
Json Startup::scriptHudState() { return scriptWorld(PlayerObservation::Kind::Hud); }
Json Startup::scriptMiningState() { return scriptWorld(PlayerObservation::Kind::Mining); }
Json Startup::scriptItemUseState() { return scriptWorld(PlayerObservation::Kind::ItemUse); }
Json Startup::scriptInteractionRange() { return scriptWorld(PlayerObservation::Kind::InteractionRange); }

Json Startup::scriptPlayerInventory() {
    bool readable;
    {
        std::lock_guard lock(operation);
        readable = inventoryReader.ready();
    }
    const auto session = authentication.resourceGeneration();
    const auto revision = worlds.revision();
    auto result = update.read([this, readable, revision](void* game) {
        worlds.requireRevision(revision);
        const auto identity = worlds.identityReady() ? worlds.snapshot(game) : std::nullopt;
        auto result = object();
        bool ready = false;
        std::string error = identity ? "inventory_reader_unavailable" : "world_identity_unavailable";
        if (identity && readable) {
            inventoryPort.observe(game, [this] { return visibleWorld && authentication.authorized(); });
            try { result = inventoryReader.capture(identity->player); ready = true; }
            catch (const Error& failure) { error = failure.code; }
        }
        if (!ready) cJSON_AddArrayToObject(result.get(), "items");
        cJSON_AddBoolToObject(result.get(), "ready", ready);
        setString(result.get(), "error", ready ? "" : error);
        cJSON_AddNumberToObject(result.get(), "schema", 1);
        cJSON_AddNumberToObject(result.get(), "generation", revision);
        setString(result.get(), "worldId", identity ? identity->worldId : "unknown");
        if (identity) cJSON_AddNumberToObject(result.get(), "dimension", identity->dimension);
        else cJSON_AddNullToObject(result.get(), "dimension");
        setString(result.get(), "worldRevision", std::to_string(revision));
        return result;
    }, std::chrono::seconds(1));
    authentication.publishResources(session, [&] { worlds.requireRevision(revision); });
    return result;
}

Json Startup::craftingChecklist(const cJSON& request, const Crafting& crafting, const DisplayNames& names) {
    const uint64_t revision = worlds.revision();
    Json inventory(nullptr, cJSON_Delete);
    try {
        inventory = scriptPlayerInventory();
    } catch (const Error& error) {
        if (error.code != "game_update" && error.code != "game_update_timeout") throw;
        inventory = object();
        cJSON_AddFalseToObject(inventory.get(), "ready");
        setString(inventory.get(), "error", error.code);
    }
    Json result = crafting.checklist(request, *inventory, names);
    if (!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(inventory.get(), "ready"))) return result;
    if (!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(result.get(), "ready"))) return result;
    try {
        chests.locate(*result, crafting);
    } catch (const Error& error) {
        if (error.code != "chest_storage") throw;
        setString(result.get(), "locationError", error.what());
    }
    worlds.requireRevision(revision);
    return result;
}

Json Startup::scriptEquipment(int group) {
    const char* unavailable = nullptr;
    {
        std::lock_guard lock(operation);
        if (!inventoryReader.ready()) unavailable = "inventory_reader_unavailable";
    }
    return scriptSample([this, group](void* player, void*) {
        return inventoryReader.equipment(player, group);
    }, unavailable);
}

Json Startup::scriptEquipmentInspection(int group, int index) {
    const char* unavailable = nullptr;
    {
        std::lock_guard lock(operation);
        if (!inventoryReader.inspectionReady()) unavailable = "equipment_inspection_unavailable";
    }
    return scriptSample([this, group, index](void* player, void*) {
        return inventoryReader.inspectEquipment(player, group, index);
    }, unavailable);
}

Json Startup::scriptInventoryInspection(const std::string& name, int index, int second) {
    const char* unavailable = nullptr;
    {
        std::lock_guard lock(operation);
        if (!inventoryReader.inspectionReady()) unavailable = "inventory_inspection_unavailable";
    }
    return scriptSample([this, name, index, second](void* player, void*) {
        return inventoryReader.inspectInventory(player, name, index, second);
    }, unavailable);
}

Json Startup::scriptAim(bool entityDetails) {
    const char* unavailable = nullptr;
    {
        std::lock_guard lock(operation);
        if (!playerEnvironment.ready(PlayerEnvironment::Kind::Aim) ||
            !playerEnvironment.ready(PlayerEnvironment::Kind::Blocks))
            unavailable = "aim_reader_unavailable";
    }
    using Mode = PlayerEnvironment::AimMode;
    const Mode mode = entityDetails ? Mode::Details : Mode::Basic;
    const uint64_t revision = worlds.revision();
    return scriptSample([this, mode, revision](void* player, void* client) {
        return playerEnvironment.aim(player, client, mode, revision);
    }, unavailable, revision);
}

Json Startup::scriptEntities(unsigned fields, std::string_view key, std::string_view world) {
    constexpr unsigned allFields = 7;
    if (fields > allFields) throw Error("script_argument", "无效的实体快照字段");
    const uint64_t revision = worlds.revision();
    std::optional<uint64_t> target;
    if (!key.empty()) {
        uint64_t value;
        const char* end = key.data() + key.size();
        const std::from_chars_result parsed = std::from_chars(key.data(), end, value);
        if (parsed.ec != std::errc() || parsed.ptr != end || !value || key.front() == '0')
            throw Error("script_argument", "无效的实体键");
        target = value;
        if (world != std::to_string(revision)) throw Error("world_changed", "world_changed");
    }
    const char* unavailable = nullptr;
    {
        std::lock_guard lock(operation);
        using Kind = PlayerEnvironment::Kind;
        if (!playerObservation.targetsReady() || !playerEnvironment.ready(Kind::Spatial) ||
            !playerEnvironment.ready(Kind::Identifiers) || !playerEnvironment.ready(Kind::Health) ||
            !playerEnvironment.ready(Kind::Aim))
            unavailable = "entity_observer_unavailable";
    }
    return scriptSample([this, revision, fields, target](void* player, void*) {
        return playerEnvironment.entities(player, revision, fields, target);
    }, unavailable, revision);
}

Json Startup::scriptPlayerEnvironment(int dx, int dy, int dz) {
    const uint64_t revision = worlds.revision();
    return scriptEnvironment([this, dx, dy, dz, revision](void* player, void* client) {
        auto sample = playerEnvironment.capture(player, client, dx, dy, dz, revision);
        auto position = camera.position(revision);
        if (position) cJSON_AddItemToObject(sample.get(), "camera", position.release());
        return sample;
    }, nullptr, revision);
}

Json Startup::scriptBlocks(const std::string& name, const cJSON* args) {
    if (name == "requestBlockAtOffset") return scriptPlayerEnvironment(cJSON_GetArrayItem(args, 1)->valueint,
        cJSON_GetArrayItem(args, 2)->valueint, cJSON_GetArrayItem(args, 3)->valueint);
    if (name == "requestBlockRay") {
        std::array<double, 6> coordinates;
        for (size_t index = 0; index < coordinates.size(); ++index)
            coordinates[index] = cJSON_GetArrayItem(args, index + 1)->valuedouble;
        const char* unavailable = nullptr;
        {
            std::lock_guard lock(operation);
            if (!playerEnvironment.ready(PlayerEnvironment::Kind::Blocks) || !playerEnvironment.ready(PlayerEnvironment::Kind::Ray))
                unavailable = "block_ray_reader_unavailable";
        }
        return scriptEnvironment([this, coordinates](void* player, void* client) {
            return playerEnvironment.blockRay(player, client, coordinates);
        }, unavailable);
    }
    if (name == "requestRegionBlocks" || name == "requestColumnBatch" || name == "requestSurfaceBatch" ||
        name == "requestStandingColumns") {
        const char* unavailable = nullptr;
        {
            std::lock_guard lock(operation);
            if (!playerEnvironment.ready(PlayerEnvironment::Kind::Blocks)) unavailable = "block_reader_unavailable";
        }
        if (name == "requestRegionBlocks") {
            const PlayerEnvironment::BlockPos minimum{cJSON_GetArrayItem(args, 1)->valueint,
                cJSON_GetArrayItem(args, 2)->valueint, cJSON_GetArrayItem(args, 3)->valueint};
            const PlayerEnvironment::BlockPos maximum{cJSON_GetArrayItem(args, 4)->valueint,
                cJSON_GetArrayItem(args, 5)->valueint, cJSON_GetArrayItem(args, 6)->valueint};
            const auto offset = cJSON_GetArrayItem(args, 7)->valueint, limit = cJSON_GetArrayItem(args, 8)->valueint;
            const auto revision = BlockQueries::revision(cJSON_GetArrayItem(args, 9)->valuestring);
            return scriptEnvironment([this, minimum, maximum, offset, limit](void* player, void* client) {
                return playerEnvironment.regionBlocks(player, client, minimum, maximum, offset, limit);
            }, unavailable, revision);
        }
        const bool surface = name == "requestSurfaceBatch";
        const bool standing = name == "requestStandingColumns";
        if (!standing) {
            std::lock_guard lock(operation);
            if (!unavailable && !playerEnvironment.ready(PlayerEnvironment::Kind::Surface))
                unavailable = "surface_reader_unavailable";
        }
        const int stride = surface || standing ? 3 : 2;
        const auto values = parse(cJSON_GetArrayItem(args, 1)->valuestring);
        std::vector<PlayerEnvironment::BlockPos> points;
        for (int index = 0; index < cJSON_GetArraySize(values.get()); index += stride)
            points.push_back({cJSON_GetArrayItem(values.get(), index)->valueint,
                stride == 3 ? cJSON_GetArrayItem(values.get(), index + 1)->valueint : 0,
                cJSON_GetArrayItem(values.get(), index + stride - 1)->valueint});
        const auto revision = surface || standing ? BlockQueries::revision(cJSON_GetArrayItem(args, 2)->valuestring) : std::nullopt;
        return scriptEnvironment([this, points = std::move(points), surface, standing, absolute = revision.has_value()](void* player, void* client) {
            if (standing) return playerEnvironment.standingColumns(player, client, points, absolute);
            return playerEnvironment.columns(player, client, points, surface, absolute);
        }, unavailable, revision);
    }
    const char* unavailable = nullptr;
    const bool state = name == "requestBlockState";
    const uint32_t fields = state ? 0x3fff : name == "requestBlockBatch" ? 0 : cJSON_GetArrayItem(args, 2)->valueint;
    {
        std::lock_guard lock(operation);
        if (!playerEnvironment.ready(PlayerEnvironment::Kind::Blocks)) unavailable = "block_reader_unavailable";
        else if ((fields & 0x3fff) && !blockStates.ready()) unavailable = "block_state_reader_unavailable";
        else if ((fields & 0x4000) && !playerEnvironment.ready(PlayerEnvironment::Kind::Climate)) unavailable = "block_climate_reader_unavailable";
        else if ((fields & 0x8000) && !blockEntities.ready()) unavailable = "block_entity_reader_unavailable";
        else if ((fields & 0x10000) && !playerEnvironment.ready(PlayerEnvironment::Kind::Hardness)) unavailable = "block_hardness_reader_unavailable";
    }
    if (state) {
        const PlayerEnvironment::BlockPos offset{cJSON_GetArrayItem(args, 1)->valueint,
            cJSON_GetArrayItem(args, 2)->valueint, cJSON_GetArrayItem(args, 3)->valueint};
        const auto property = BlockQueries::property(cJSON_GetArrayItem(args, 4)->valuestring);
        return scriptEnvironment([this, offset, property](void* player, void* client) {
            return playerEnvironment.blockState(player, client, offset, property, blockStates);
        }, unavailable);
    }
    const auto values = parse(cJSON_GetArrayItem(args, 1)->valuestring);
    std::vector<PlayerEnvironment::BlockPos> points;
    for (int index = 0; index < cJSON_GetArraySize(values.get()); index += 3)
        points.push_back({cJSON_GetArrayItem(values.get(), index)->valueint,
            cJSON_GetArrayItem(values.get(), index + 1)->valueint, cJSON_GetArrayItem(values.get(), index + 2)->valueint});
    const bool absolute = name == "requestWorldBlockBatch";
    const auto revision = absolute ? BlockQueries::revision(cJSON_GetArrayItem(args, 3)->valuestring) : std::nullopt;
    return scriptEnvironment([this, points = std::move(points), fields, absolute](void* player, void* client) {
        return playerEnvironment.blockBatch(player, client, points, fields, absolute, blockStates, blockEntities);
    }, unavailable, revision);
}

Json Startup::scriptEnvironment(std::function<Json(void*, void*)> capture, const char* unavailable,
    std::optional<uint64_t> expectedRevision) {
    {
        std::lock_guard lock(operation);
        if (!unavailable && !playerEnvironment.ready(PlayerEnvironment::Kind::Spatial))
            unavailable = "player_reader_unavailable";
    }
    return scriptSample(std::move(capture), unavailable, expectedRevision);
}

Json Startup::scriptSample(std::function<Json(void*, void*)> capture, const char* unavailable,
    std::optional<uint64_t> expectedRevision) {
    const uint64_t session = authentication.resourceGeneration();
    const uint64_t revision = worlds.revision();
    if (expectedRevision) worlds.requireRevision(*expectedRevision);
    Json result = update.read([this, revision, unavailable, capture = std::move(capture)](void* game) {
        worlds.requireRevision(revision);
        const std::optional<WorldSession::Snapshot> identity = worlds.identityReady() ? worlds.snapshot(game) : std::nullopt;
        Json result = object();
        Json sample(nullptr, cJSON_Delete);
        std::string error = identity ? "player_reader_unavailable" :
            worlds.identityReady() ? "player_unavailable" : "world_identity_unavailable";
        if (identity && !unavailable) {
            try { sample = capture(identity->player, clients.primary(game)); }
            catch (const Error& failure) { error = failure.code; }
        } else if (identity && unavailable) error = unavailable;
        cJSON_AddBoolToObject(result.get(), "ready", bool(sample));
        setString(result.get(), "error", sample ? "" : error);
        setString(result.get(), "worldId", identity ? identity->worldId : "unknown");
        if (identity) cJSON_AddNumberToObject(result.get(), "dimension", identity->dimension);
        else cJSON_AddNullToObject(result.get(), "dimension");
        cJSON_AddNumberToObject(result.get(), "schema", 1);
        cJSON_AddNumberToObject(result.get(), "generation", revision);
        setString(result.get(), "worldRevision", std::to_string(revision));
        if (sample) cJSON_AddItemToObject(result.get(), "sample", sample.release());
        return result;
    }, std::chrono::seconds(1));
    authentication.publishResources(session, [&] { worlds.requireRevision(revision); });
    return result;
}

Json Startup::scriptWorld(std::optional<PlayerObservation::Kind> kind) {
    bool readable;
    { std::lock_guard lock(operation); readable = !kind || playerObservation.ready(*kind); }
    const uint64_t session = authentication.resourceGeneration();
    const uint64_t revision = worlds.revision();
    Json result = update.read([this, revision, kind, readable](void* game) {
        worlds.requireRevision(revision);
        const std::optional<WorldSession::Snapshot> identity = worlds.identityReady() ? worlds.snapshot(game) : std::nullopt;
        Json sample(nullptr, cJSON_Delete);
        std::string error = "world_identity_unavailable";
        if (identity && kind) {
            constexpr std::array<const char*, static_cast<size_t>(PlayerObservation::Kind::Count)> errors = {"player_view_reader_unavailable", "player_effects_reader_unavailable",
                "perspective_reader_unavailable", "movement_input_reader_unavailable", "mount_state_reader_unavailable",
                "fishing_float_reader_unavailable", "hud_state_reader_unavailable", "mining_state_reader_unavailable",
                "item_use_state_reader_unavailable", "interaction_range_reader_unavailable"};
            error = errors[static_cast<unsigned>(*kind)];
            if (readable) sample = playerObservation.sample(*kind, identity->player, clients.primary(game));
        }
        const bool ready = identity && (!kind || sample);
        Json result = object();
        cJSON_AddBoolToObject(result.get(), "ready", ready);
        setString(result.get(), "worldId", ready ? identity->worldId : "unknown");
        if (kind) {
            cJSON_AddNumberToObject(result.get(), "schema", 1);
            cJSON_AddNumberToObject(result.get(), "generation", revision);
            if (ready) {
                cJSON_AddNumberToObject(result.get(), "dimension", identity->dimension);
                setString(result.get(), "worldRevision", std::to_string(revision));
                cJSON_AddItemToObject(result.get(), "sample", sample.release());
            } else {
                cJSON_AddNullToObject(result.get(), "dimension");
                cJSON_AddArrayToObject(result.get(), "items");
                setString(result.get(), "error", error);
            }
        }
        return result;
    }, std::chrono::seconds(1));
    authentication.publishResources(session, [&] { worlds.requireRevision(revision); });
    return result;
}

}
