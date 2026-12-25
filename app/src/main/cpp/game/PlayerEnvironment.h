#pragma once

#include "Signatures.h"
#include "EngineTypes.h"
#include "core/Json.h"
#include "BlockStates.h"
#include "BlockEntities.h"
#include "services/Atlas.h"
#include "services/Breeding.h"
#include "services/ContainerEsp.h"
#include "services/DeathDissolve.h"
#include "services/OreOutline.h"
#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace infinite::game {

class PlayerEnvironment {
public:
    struct BlockPos { int32_t x, y, z; };
    enum class Kind { Spatial, Blocks, Clock, Identifiers, Rotation, State, Health, Hunger, Hardness, Climate, Ray, Surface, Aim, Crosshair, Count };
    void install(Kind kind, Signatures& signatures);
    bool ready(Kind kind) const { return installed[static_cast<size_t>(kind)]; }
    void installBreeding(Signatures& signatures);
    bool breedingReady() const { return breedingInstalled.load(std::memory_order_acquire); }
    struct Position { std::array<float, 3> point; float feetY; };
    struct Anchor { Position position; uint64_t life; };
    struct EntityAnchor { uint64_t key; std::array<float, 3> point; };
    struct EntityBounds { std::array<float, 3> minimum, maximum; };
    struct Locomotion { bool onGround, sprinting, gliding; };
    Position playerPosition(void* player) const;
    std::optional<std::string> readBlockName(void* player, void* client, BlockPos target) const;
    bool regionChunksLoaded(void* player, void* client, int32_t minX, int32_t minZ,
        int32_t maxX, int32_t maxZ, int32_t probeY) const;
    Locomotion locomotion(void* player) const;
    std::optional<float> ambientTemperature(void* player, void* client) const;
    void trackPlayer(void* player, uint64_t revision, const Position& position);
    std::optional<Anchor> playerAnchor(uint64_t revision) const;
    void clearPlayerAnchor();
    void trackEntities(void* player, uint64_t revision, std::span<const uint64_t> keys);
    std::vector<EntityAnchor> entityAnchors(uint64_t revision) const;
    std::vector<EntityBounds> entityBounds(void* player) const;
    std::vector<DeathDissolve::ActorSample> entityLife(void* player) const;
    float nightSkyBrightness(void* player) const;
    std::optional<std::array<float, 2>> weather(void* player) const;
    bool headInWater(void* player) const;
    Json capture(void* player, void* client, int dx, int dy, int dz, uint64_t revision);
    Json blockState(void* player, void* client, BlockPos offset, size_t property, const BlockStates& states) const;
    Json blockBatch(void* player, void* client, const std::vector<BlockPos>& points, uint32_t fields,
        bool absolute, const BlockStates& states, const BlockEntities& entities) const;
    Json worldBlockBatch(void* player, void* client, const std::vector<BlockPos>& points,
        const BlockStates& states, const BlockEntities& entities) const;
    Json blockRay(void* player, void* client, const std::array<double, 6>& coordinates) const;
    enum class AimMode { Basic, Details, Crosshair };
    Json aim(void* player, void* client, AimMode mode, uint64_t revision) const;
    Json entities(void* player, uint64_t revision, unsigned fields, std::optional<uint64_t> key);
    static Json crosshairError(const char* code);
    Json regionBlocks(void* player, void* client, BlockPos minimum, BlockPos maximum, int offset, int limit) const;
    Json columns(void* player, void* client, const std::vector<BlockPos>& points, bool surface, bool absolute) const;
    Json standingColumns(void* player, void* client, const std::vector<BlockPos>& points, bool absolute) const;
    void survey(void* player, void* client, const atlas::SurveyPlan& plan, atlas::Survey& out) const;
    void scanOres(void* player, void* client, OreOutline& outline, uint64_t world,
                  std::unordered_map<const void*, OreOutline::Kind>& legacyCache) const;
    void scanContainers(void* player, void* client, const BlockEntities& entities,
                        ContainerEsp& esp, uint64_t world,
                        std::unordered_map<const void*, ContainerEsp::Kind>& legacyCache) const;

private:
    friend class TrajectoryFeature;
    friend class HotbarRefillFeature;
    friend class AutoToolFeature;
    friend class AutoFarmerFeature;
    friend class PlayerActionPort;
    friend class AutoBreedFeature;
    friend class ChestPagerFeature;
    friend class BuildingFeature;
    friend class DynamicLightFeature;
    friend class BarrelRollFeature;
    friend class WeatherEnhancement;
    friend class UnderwaterCaustics;
    friend class EnvironmentVisualFeatures;
    std::optional<breeding::Animal> breedingAnimal(void* actor) const;
    std::vector<breeding::Animal> breedingAnimals(void* player) const;
    bool breedingVisible(void* player, void* client, breeding::Position target) const;
    friend class NativeBlockUse;
    struct Vec3 { float x, y, z; };
    struct Shape { Vec3 lower, upper; float width, height; };
    struct Location { Vec3 point; Shape shape; BlockPos feet; };
    struct BlockSource {
        void* source = nullptr;
        void* dimension = nullptr;
        int16_t minimum = 0, maximum = 0;
        const char* error = nullptr;
    };
    struct BlockView {
        const void* block = nullptr;
        int16_t minimum = 0, maximum = 0;
        const char* error = nullptr;
    };
    struct RayIntersection { Vec3 point; BlockPos cell; uint8_t face; };
    struct RayResult { std::optional<RayIntersection> block, liquid; };
    std::optional<RayResult> clipBlocks(const BlockSource& source, Vec3 from, Vec3 to) const;
    void visitRemoteActors(const void* player, void* currentDimension, const std::function<bool(void*)>& visit) const;
    static bool finite(const Vec3& value);
    static int32_t coordinate(double value);
    static int32_t chunk(int32_t value);
    static bool virtualIs(const void* object, size_t slot, uintptr_t address);
    static void appendPosition(cJSON* parent, const char* key, double x, double y, double z);
    static void blockFields(cJSON& value, BlockPos position, const void* block, const std::string& identifier);
    static void appendSolar(cJSON* sample, int32_t time);
    Location locate(void* player) const;
    std::optional<Location> actorLocation(void* actor) const;
    BlockSource openBlocks(void* client, void* dimension) const;
    BlockView readBlock(const BlockSource& source, BlockPos target) const;
    int scanUpperBound(const BlockSource& source, const void* topBlock) const;
    bool naturalRoof(const BlockSource& source, BlockPos feet) const;
    bool surveyPart(const BlockSource& source, BlockPos point, int32_t layer,
        atlas::Detail& part, atlas::Tile& tile) const;
    void surveyCell(const BlockSource& source, atlas::Point key, atlas::Survey& out) const;
    Json describeBlock(const void* block, BlockPos target) const;
    void appendHarvest(cJSON& target, void* player, const void* block, const std::string& identifier) const;
    Json crosshairEntity(const void* actor, const std::string& identifier, std::string_view label) const;
    Json observedEntity(void* actor, bool local, uint64_t revision, unsigned fields);
    void* remoteActor(void* player, void* currentDimension, uint64_t key) const;
    std::optional<std::string_view> actorNameTag(const void* actor) const;
    void appendBlock(cJSON* sample, void* client, void* dimension, BlockPos target) const;
    void appendClock(cJSON* sample, void* dimension) const;
    std::optional<int32_t> readClock(const void* dimension) const;
    struct ActorFacts {
        int64_t unique = -1;
        uint64_t runtime = 0;
        int32_t health = -1, maxHealth = 0;
    };
    ActorFacts actorFacts(void* player) const;
    uint64_t recordAnchor(uint64_t revision, const Position& position, const ActorFacts& facts);
    void appendActor(cJSON* sample, void* player, const ActorFacts& facts) const;
    void appendHunger(cJSON* sample, void* player) const;
    std::optional<float> temperatureAt(const BlockSource& source, BlockPos target) const;
    void appendClimate(cJSON* cell, const BlockSource& source, BlockPos target) const;
    std::array<bool, static_cast<size_t>(Kind::Count)> installed{};
    uintptr_t position = 0, dimension = 0;
    uintptr_t region = 0, getBlock = 0;
    uintptr_t dimensionId = 0, levelTime = 0, levelData = 0, mutableLevelData = 0;
    uintptr_t rotation = 0, previousRotation = 0, usingItem = 0;
    uintptr_t health = 0, maxHealth = 0, hungerDefinition = 0;
    uintptr_t getBiome = 0, getTemperature = 0, getBrightness = 0;
    uintptr_t clip = 0, sourceTable = 0, rayFilter = 0, releaseHit = 0;
    uintptr_t uniformPaletteTable = 0;
    uintptr_t baby = 0, age = 0, cooldown = 0;
    uintptr_t breedingFlags = 0;
    std::atomic<bool> breedingInstalled{false};
    uintptr_t selectedItem = 0, rendererItem = 0, itemId = 0, itemName = 0, harvestItem = 0, miningSpeed = 0;
    uintptr_t stockHit = 0, hitEntity = 0, nameTag = 0, actorLevel = 0;
    mutable std::mutex anchorMutex;
    uint64_t anchorRevision = 0, actorLife = 0;
    ActorFacts lastActor;
    std::optional<Anchor> anchor;
    std::chrono::steady_clock::time_point anchorTime;
    uint64_t entityAnchorRevision = 0;
    std::vector<EntityAnchor> remoteAnchors;
    std::chrono::steady_clock::time_point entityAnchorTime;
};

}
