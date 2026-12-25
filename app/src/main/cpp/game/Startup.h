#pragma once

#include "ResourceSource.h"
#include "StartupProgress.h"
#include "GameUpdate.h"
#include "ResourceStack.h"
#include "ResourceReload.h"
#include "Xray.h"
#include "ContainerEspFeature.h"
#include "NightVision.h"
#include "PlayerObservation.h"
#include "PlayerActionPort.h"
#include "ScriptPlayerActions.h"
#include "AutoFishingFeature.h"
#include "AutoToolFeature.h"
#include "AutoFarmerFeature.h"
#include "AutoBreedFeature.h"
#include "EntityOutline.h"
#include "ActorModelCapture.h"
#include "MovementTrail.h"
#include "CameraMotionBlur.h"
#include "WeatherEnhancement.h"
#include "UnderwaterCaustics.h"
#include "BarrelRollFeature.h"
#include "DynamicLightFeature.h"
#include "FreeCamFeature.h"
#include "PlayerRenderFeature.h"
#include "ItemInfoHud.h"
#include "SoundEventObserver.h"
#include "SubtleEffects.h"
#include "HitEffect.h"
#include "TrajectoryFeature.h"
#include "BuildingFeature.h"
#include "NativeBuildingRpc.h"
#include "NativeCommandBlock.h"
#include "InventoryReader.h"
#include "ChestPagerFeature.h"
#include "ContainerScenes.h"
#include "InventoryTransactionPort.h"
#include "InventoryActions.h"
#include "HotbarRefillFeature.h"
#include "NativeHotbarSelection.h"
#include "InventorySelection.h"
#include "PlayerEnvironment.h"
#include "CameraSnapshot.h"
#include "NativeUiItemRenderer.h"
#include "FeatureRegistry.h"
#include "render/WorldBatch.h"
#include "services/Crafting.h"
#include "services/ChestMemory.h"
#include "services/HeartTrail.h"
#include "services/BarrelRoll.h"
#include "services/DynamicLight.h"
#include "services/FreeCam.h"
#include "services/PlayerRender.h"
#include "services/ToolGlow.h"
#include "services/RenderAppearance.h"
#include "ItemRenderAnimation.h"
#include "services/DeathDissolve.h"
#include "services/WeaponTrail.h"
#include "platform/resource/ResourceStore.h"
#include <chrono>
#include <memory>
#include <mutex>
#include <optional>

namespace infinite::script { class Scripts; }

namespace infinite::game {

class Startup {
public:
    Startup(std::string dataDirectory, const std::string& filesDirectory, auth::Session& authentication, resource::ResourceStore& resources,
        resource::PackLibrary& library);
    void authorize();
    void prepare();
    void release();
    Json gameStatus() const;
    Json xrayStatus() const;
    void setXray(bool enabled);
    Json configureXray(const cJSON& request);
    Json nightVisionStatus() const;
    void setNightVision(bool enabled);
    Json nightSkyStatus() const;
    void setNightSky(bool enabled);
    Json heartTrailStatus() const;
    void setHeartTrail(bool enabled);
    void configureHeartTrail(const cJSON& request);
    Json resourceStack();
    Json loadedPacks();
    void setPackExclusions(std::vector<std::string> keys, bool blockNetworkPacks) {
        stacks.setExclusions(std::move(keys), blockNetworkPacks);
    }
    Json packExclusionsStatus() const { return stacks.exclusionsStatus(); }
    Json scriptResourceStack();
    uint64_t worldRevision() const { return worlds.revision(); }
    Json scriptWorldIdentity();
    Json scriptPlayerView();
    Json scriptPlayerEffects();
    Json scriptCameraPerspective();
    Json cameraPresentationState();
    std::optional<SoundHistory::Listener> soundListener() const;
    Json scriptMovementInput();
    Json scriptMountState();
    Json scriptFishingFloat();
    Json scriptHudState();
    Json scriptMiningState();
    Json scriptItemUseState();
    Json scriptInteractionRange();
    Json scriptAim(bool entityDetails);
    Json scriptEntities(unsigned fields, std::string_view key, std::string_view world);
    Json crosshairTarget() const;
    Json toggleCrosshair();
    ChunkGrid chunkGrid;
    EntityOutline entityOutline;
    MovementTrail movementTrail;
    CameraMotionBlur cameraMotionBlur;
    BarrelRoll barrelRoll;
    DynamicLight dynamicLight;
    FreeCam freeCamera;
    PlayerRender playerRender;
    ToolGlow toolGlow;
    RenderAppearance renderAppearance;
    ItemRenderAnimation itemRenderAnimation;
    WeatherEnhancement weatherEnhancement;
    UnderwaterCaustics underwaterCaustics;
    ItemInfoHud itemInfoHud;
    SoundEventObserver soundEvents;
    SubtleEffects subtleEffects;
    HitEffect hitEffect;
    DeathDissolve deathDissolve;
    WeaponTrail weaponTrail;
    StartupProgress startupProgress;
    std::weak_ptr<script::Scripts> scripts;
    Json toggleChunkGrid();
    Json scriptDrawView(std::string_view revision);
    void presentWorld(bool visible);
    Json toggleShulkerPreview();
    Json previewedShulker();
    Json atlasState() const;
    ChestMemory chests;
    BuildingFeature building;
    Json chestPage(const cJSON& arguments);
    Json featureState(std::string_view name);
    Json atlasAction(const std::string& action, const cJSON& request);
    Json atlasRender(const cJSON& request, std::string& output);
    Json atlasWorldMarkers(std::string& output);
    Json scriptPlayerInventory();
    Json craftingChecklist(const cJSON& request, const Crafting& crafting, const DisplayNames& names);
    Json scriptEquipment(int group);
    Json scriptEquipmentInspection(int group, int index);
    Json scriptInventoryInspection(const std::string& name, int index, int second);
    Json scriptPlayerEnvironment(int dx = 0, int dy = 0, int dz = 0);
    Json scriptBlocks(const std::string& name, const cJSON* args);
    Json reloadResources();
    void cancelReload(const std::string& request);
    Json reloadStatus() const;
    Json scriptReloadStatus() const;

private:
    friend class FeatureRegistry;
    friend class BarrelRollFeature;
    friend class DynamicLightFeature;
    friend class FreeCamFeature;
    friend class PlayerRenderFeature;
    friend class ToolGlowFeature;
    friend class ItemRenderAnimationFeature;
    friend class ItemInfoHud;
    friend class SubtleEffects;
    friend class HitEffect;
    friend class DeathDissolveFeature;
    friend class WeaponTrailFeature;
    friend class AutoFishingFeature;
    friend class TrajectoryFeature;
    friend class BuildingFeature;
    friend class BuildingMapMaker;
    friend class InventoryActions;
    friend class HotbarRefillFeature;
    friend class AutoToolFeature;
    friend class AutoFarmerFeature;
    friend class AutoBreedFeature;
    friend class ChestPagerFeature;
    friend class ContainerEspFeature;
    friend class ScriptPlayerActions;
    friend class EnvironmentVisualFeatures;
    friend class BuildingCommandWriter;
    void observeCrosshair(void* game);
    void prepareInventory(Signatures& signatures);
    void beginInventoryFrame(void* game);
    void endInventoryFrame(void* game);
    Json inventoryStatus() const;
    Json heldItemInfo();
    void observeRenderPlayer(void* game);
    bool xrayOutlineReady() const;
    bool nightSkyReady() const;
    bool heartTrailReady() const;
    void rebuildVisibleChunks(void* game);
    void syncAuthorization(void* game);
    void tickXray(void* game);
    void drawXray(const FeatureRender& frame);
    void observeNightSky(void* game);
    float nightSkyBrightness(uint64_t revision) const;
    void beginWorldDraw();
    void drawWorld();
    void drawNightSky(const FeatureRender& frame);
    void drawHeartTrail(const FeatureRender& frame);
    void drawChunkGrid(const FeatureRender& frame);
    uint64_t featureWorld = 0;
    bool observedAuthorized = false;
    std::atomic<bool> visibleWorld{false};
    uintptr_t clientLevelGetter = 0, markVisibleChunks = 0;
    render::WorldBatch worldBatch;
    struct {
        std::atomic<bool> enabled{false};
        mutable std::mutex mutex;
        uint64_t revision = 0;
        float brightness = 0;
        std::chrono::steady_clock::time_point sampled{};
        std::string error;
    } nightSky;
    HeartTrail heartTrail;
    std::vector<render::Primitive> geometry;
    std::vector<render::DissolveVertex> dissolveVertices;
    void recordAtlas(bool viewing);
    Json scriptEnvironment(std::function<Json(void*, void*)> capture, const char* unavailable = nullptr,
        std::optional<uint64_t> expectedRevision = std::nullopt);
    Json scriptSample(std::function<Json(void*, void*)> capture, const char* unavailable,
        std::optional<uint64_t> expectedRevision = std::nullopt);
    Json scriptWorld(std::optional<PlayerObservation::Kind> kind);
    auth::Session& authentication;
    resource::ResourceStore& resources;
    resource::PackLibrary& library;
    ResourceSource source;
    ResourceStack stacks;
    WorldRender render;
    WorldSession worlds;
    ContainerScenes containerScenes{worlds};
    GameClient clients;
    ResourceReload reload;
    Xray xray;
    ContainerEspFeature containerEsp;
    NightVision nightVision;
    PlayerObservation playerObservation;
    PlayerActions playerActions;
    ScriptPlayerActions scriptPlayerActions;
    AutoFishingFeature autoFishing;
    AutoToolFeature autoTool;
    AutoFarmerFeature autoFarmer;
    AutoBreedFeature autoBreed;
    ChestPagerFeature chestPager;
    MiningObservation miningObservation;
    TrajectoryFeature trajectory;
    InventoryReader inventoryReader;
    InventoryTransactions inventoryTransactions;
    InventoryActions inventoryActions;
    HotbarRefillFeature hotbarRefill;
    NativeHotbarSelection hotbarSelection;
    InventorySelection inventorySelection;
    InventoryTransactionPort inventoryPort{worlds, clients, inventoryReader, inventorySelection, inventoryTransactions};
    NativeBuildingRpc buildingRpc{inventoryPort.native};
    NativeCommandBlock commandBlock{inventoryPort.native};
    PlayerEnvironment playerEnvironment;
    NativeBlockUse nativeBlockUse{inventoryReader, playerEnvironment, inventoryPort.native};
    PlayerActionPort playerActionPort;
    struct {
        std::atomic<bool> enabled{false};
        mutable std::mutex mutex;
        std::chrono::steady_clock::time_point captured{};
        uint64_t world = 0;
        Json target{nullptr, cJSON_Delete};
    } crosshair;
    BlockStates blockStates;
    BlockEntities blockEntities;
    CameraSnapshot camera;
    FreeCamFeature freeCamNative;
    DynamicLightFeature dynamicLightNative;
    PlayerRenderFeature playerRenderNative;
    NativeUiItemRenderer nativeUiItems;
    uint64_t observedIconRevision = 0;
    ActorModelCapture actorModels;
    atlas::Journal journal;
    atlas::MapTracker atlasMaps;
    void observeHeldMap(void* game);
    void observeChestWorld(void* game);
    uint64_t observedChestRevision = 0;
    std::chrono::steady_clock::time_point nextChestWorld{};
    // Serialize commands while status readers can inspect the last frame during GameUpdate::read.
    std::mutex atlasCommands;
    mutable std::mutex journalMutex;
    HookManager hooks;
    GameUpdate update;
    std::unique_ptr<Signatures> signatures;
    std::optional<uint64_t> authorizedSession;
    std::optional<uint64_t> preparedSession;
    mutable std::mutex operation;
    std::string updateError;
    std::string worldError;
    std::string identityError;
    std::string xrayError;
    std::string nightVisionError;
    std::string inventoryError;
    std::string inventoryInspectionError;
    std::string inventorySelectionError;
    std::string inventoryRequestError;
    std::string containerReadError;
    std::string containerSceneError;
    std::string hotbarSelectionError;
    std::string inventoryMiningError, miningObservationError;
    std::string blockUseError;
    std::string breedingError;
    std::string playerActionError;
    std::string playerAttackHookError;
    std::string autoFishingError;
    std::string trajectoryError;
    std::string buildingRpcError;
    std::string commandBlockError;
    std::string cameraError;
    std::string nativeUiItemsError;
    std::string actorModelsError;
    std::string blockStatesError;
    std::string blockEntitiesError;
    std::array<std::string, static_cast<size_t>(PlayerEnvironment::Kind::Count)> environmentErrors;
    std::array<std::string, static_cast<size_t>(PlayerObservation::Kind::Count)> playerObservationErrors;
};

}
