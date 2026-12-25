#pragma once

#include "BuildingMapMaker.h"
#include "BuildingCommandWriter.h"
#include "FeatureRegistry.h"
#include "core/Json.h"
#include "building/ChunkedBlueprint.h"
#include "building/ChunkedProjection.h"
#include "building/CommandMusic.h"
#include "building/ConstructionPlan.h"
#include "building/StreamingImport.h"
#include "services/BuildingCommands.h"
#include "services/BuildingExecutionStore.h"
#include "services/InventoryTransactions.h"
#include "services/MusicPlayback.h"
#include "services/ProjectionPrinter.h"
#include <condition_variable>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>

namespace infinite::game {

class BuildingFeature {
public:
    explicit BuildingFeature(std::filesystem::path checkpointPath);
    ~BuildingFeature();
    static Feature descriptor();
    Json load(Startup& startup, const cJSON& arguments, std::span<const uint8_t> input);
    Json loadFile(Startup& startup, const cJSON& arguments);
    Json save(const cJSON& arguments, std::string& output) const;
    Json saveFile(const cJSON& arguments) const;
    Json status() const;
    Json playerPosition(Startup& startup) const;
    Json materials(Startup& startup, const LoadNames& loadNames) const;
    Json projectionMaterials(Startup& startup);
    Json uploadProjectionTextures(Startup& startup, const cJSON& arguments, std::span<const uint8_t> input);
    Json readProjectionPackAsset(Startup& startup, const cJSON& arguments, std::string& output) const;
    Json place(Startup& startup, const cJSON& arguments);
    Json configure(const cJSON& arguments);
    Json printerStatus(const LoadNames& loadNames) const;
    Json configurePrinter(const cJSON& arguments, const LoadNames& loadNames);
    Json script(Startup& startup, const cJSON& arguments);
    Json build(Startup& startup, const cJSON& arguments);
    Json execution();
    Json resumeExecution(Startup& startup);
    Json undoExecution(Startup& startup);
    Json cancelExecution();
    Json beginWorldExport(Startup& startup, const cJSON& arguments);
    Json worldExportStatus() const;
    Json cancelWorldExport();
    Json writeWorldExport(std::string& output) const;
    Json writeWorldExportFile(const cJSON& arguments) const;
    Json loadMusic(const cJSON& arguments, std::span<const uint8_t> input);
    Json music() const;
    Json saveMusic(std::string& output) const;
    Json saveMusicLayout(std::string& output) const;
    Json loadMusicLayout(Startup& startup);
    Json clearMusic();
    Json startMusic(Startup& startup);
    Json musicPlayback() const;
    Json stopMusic();
    void receive(BuildingCommands::Scope scope, std::string_view body);
    void restoreSettings(const cJSON& saved);
    Json unload();
    void reset(FeatureReset reason);
    void tick(Startup& startup, void* game);
    void draw(Startup& startup, const FeatureRender& frame);
    bool renders() const;

private:
    Json commitLoadedBlueprint(Startup& startup, uint64_t authorization, uint64_t request,
        std::shared_ptr<const building::ChunkedBlueprint> next, std::string displayName);
    std::filesystem::path nextSpoolPath(const char* prefix);
    void cleanupStaleSpools() const;
    Json describe() const;
    Json scriptSettings() const;
    Json scriptTargets(Startup& startup, const cJSON& arguments) const;
    std::shared_ptr<building::ChunkedProjection> ensureProjection();
    static const building::BlockMapper& mapper();
    void advanceUndoCapture(Startup& startup, void* game);
    void advanceExecution(Startup& startup, void* game);
    void advanceIdleExecution(Startup& startup, void* game, const std::optional<BuildingCommands::Scope>& scope,
        bool admitted, uint64_t worldRev, const std::optional<uint64_t>& connection);
    bool sendImportControl(Startup& startup, void* game, const std::optional<BuildingCommands::Scope>& scope,
        bool admitted, uint64_t worldRev, const std::optional<uint64_t>& connection,
        std::span<const std::string> batch);
    void clearStreamingBuildLocked();
    void advanceWorldExport(Startup& startup, void* game);
    void advanceMusic(Startup& startup, void* game);
    void advanceProjectionMatch(Startup& startup, void* game);
    void advanceProjectionPrinter(Startup& startup, void* game);
    void cancelPrinterWork(Startup& startup);
    void resetPrinterRuntime();
    static bool readPlayerInventoryCounts(Startup& startup, std::unordered_map<std::string, uint64_t>& owned);
    static Json capturePlayerInventory(Startup& startup, void* player);
    void ensureCheckpointLoaded();
    void checkpointWriterMain();
    void persistResumeCheckpoint();
    void discardResumeCheckpoint();
    void eraseResumeCheckpoint();
    void ensureUndoLoaded();
    void persistUndoPlan();
    void eraseUndoPlan();
    Json describeWorldExport() const;

    struct UndoCapture {
        enum class State { Idle, Capturing, Failed, Cancelled };
        State state = State::Idle;
        uint64_t world = 0, authorization = 0;
        std::string worldId;
        uint32_t rate = 20;
        size_t offset = 0, total = 0;
        std::vector<building::Placement> placements;
        std::vector<std::string> plan, originalArguments;
        std::string error;
    };
    struct UndoPlan {
        bool ready = false;
        uint64_t world = 0;
        std::string worldId;
        std::vector<std::string> commands;
    };
    struct StreamingBuild {
        bool active = false;
        bool lastFinished = false;
        uint64_t lastTotalBlocks = 0;
        size_t lastRegionCount = 0;
        BuildingCommands::Scope scope{};
        std::shared_ptr<const building::StreamingImport> plan;
        size_t currentRegion = 0;
        uint64_t completedBlocks = 0;
        uint64_t currentRegionBlocks = 0;
        uint32_t rate = 20;
        std::future<std::vector<std::string>> prefetched;
        size_t prefetchedRegion = SIZE_MAX;
    };
    uint64_t lastImportTotalBlocks = 0;
    struct WorldExport {
        enum class State { Idle, Capturing, Ready, Failed, Cancelled };
        State state = State::Idle;
        uint64_t world = 0, authorization = 0;
        std::array<int32_t, 3> minimum{}, maximum{}, dimensions{};
        uint64_t scanned = 0, total = 0, nonAirCount = 0;
        int32_t minRx = 0, maxRx = 0, minRz = 0, maxRz = 0;
        int32_t curRx = 0, curRz = 0, curCx = 0, curCy = 0, curCz = 0;
        int32_t minCx = 0, maxCx = 0, minCy = 0, maxCy = 0, minCz = 0, maxCz = 0;
        bool regionTickingSent = false;
        bool tickingUsed = false;
        std::chrono::steady_clock::time_point settleUntil{};
        std::string format = "ibuild";
        std::string error;
        std::unique_ptr<building::ChunkedBlueprintBuilder> builder;
        std::shared_ptr<const building::ChunkedBlueprint> result;
    };
    struct PrinterPending {
        InventoryTransactions::Ticket ticket;
        uint64_t world = 0;
        bool isTransfer = false;
        uint8_t targetSlot = 0;
    };
    struct PrinterRuntime {
        bool enabled = false;
        ProjectionPrinter::State state = ProjectionPrinter::State::Off;
        ProjectionPrinter::Counters counters{};
        std::string statusText;
        std::string missingKey;
        std::string missingBedrockId;
        uint16_t missingAux = 0;
        std::optional<PrinterPending> pending;
        std::optional<uint8_t> movedSlot;
        ProjectionPrinter::Time nextStep{};
        ProjectionPrinter::Time nextStats{};
        std::unordered_map<uint64_t, ProjectionPrinter::Time> cellCooldowns;
    };

    std::filesystem::path spoolDir;
    BuildingUndoStore undoStore;
    BuildingExecutionStore executionStore;
    BuildingCommands commands;
    mutable std::mutex mutex;
    mutable std::mutex checkpointMutex;
    mutable std::mutex checkpointIoMutex;
    std::condition_variable checkpointWake;
    std::thread checkpointWriter;
    std::optional<BuildingCommands::Checkpoint> checkpointPending;
    std::optional<BuildingUndoRecord> undoPending;
    uint64_t checkpointGeneration = 0, undoGeneration = 0;
    bool checkpointStopping = false;
    bool checkpointLoaded = false;
    bool checkpointPersisted = false;
    bool undoLoaded = false;
    bool undoPersisted = false;
    std::string checkpointError, undoError;
    std::shared_ptr<const building::ChunkedBlueprint> blueprint;
    std::string loadedName;
    std::shared_ptr<building::ChunkedProjection> projection;
    std::shared_ptr<const render::ProjectionTexturePack> projectionTextures;
    uint64_t revision = 0, documentRevision = 0, world = 0;
    uint64_t projectionTextureRevision = 0, projectionTextureIconRevision = 0, projectionTextureVersion = 0;
    uint64_t projectionRenderId = 0;
    uint64_t loadSequence = 0, spoolSequence = 0;
    uint64_t executionRevision = 0;
    building::Document::Position origin{};
    bool projecting = false;
    building::ProjectionSettings settings;
    size_t projectionMatchChunkCursor = 0;
    size_t projectionMatchCellCursor = 0;
    PrinterRuntime printer;
    UndoCapture undoCapture;
    UndoPlan undoPlan;
    StreamingBuild streamingBuild;
    BuildingCommandWriter commandWriter;
    BuildingMapMaker mapMaker;
    bool importFeedbackMuted = false;
    bool pendingImportCleanup = false;
    bool pendingImportMute = false;
    uint64_t controlCommandSequence = 0;
    std::string executionKind = "build";
    bool parsing = false;
    std::string parsingFileName;
    WorldExport worldExport;
    std::shared_ptr<const building::CommandMusicPlan> musicPlan;
    std::shared_ptr<const std::string> musicOutput;
    Json musicStatus{nullptr, cJSON_Delete};
    MusicPlayback playback;
    std::chrono::steady_clock::time_point sampled{};
};

}
