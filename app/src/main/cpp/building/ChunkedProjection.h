#pragma once

#include "ChunkedBlueprint.h"
#include "Projection.h"
#include "services/ProjectionPrinter.h"
#include <array>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace infinite::building {

class ChunkedProjection {
public:
    static constexpr size_t maxResidentChunks = 2048;
    static constexpr size_t maxPendingRequests = 128;

    struct SubchunkData {
        uint32_t dirIndex = 0;
        std::array<int32_t, 3> coord{};
        std::array<uint32_t, ChunkedBlueprint::subchunkVolume> grid{};
        std::vector<uint16_t> nonAirIndices;
    };

    struct ResidentSnapshot {
        std::shared_ptr<const SubchunkData> data;
        std::array<MatchState, ChunkedBlueprint::subchunkVolume> matches{};
        uint32_t matchVersion = 1;
    };

    struct MatchUpdate {
        uint32_t dirIndex = 0;
        uint16_t localIdx = 0;
        MatchState state = MatchState::Pending;
    };

    explicit ChunkedProjection(std::shared_ptr<const ChunkedBlueprint> blueprint);
    ~ChunkedProjection();
    ChunkedProjection(const ChunkedProjection&) = delete;
    ChunkedProjection& operator=(const ChunkedProjection&) = delete;

    const ChunkedBlueprint& blueprint() const { return *blueprint_; }
    uint64_t count() const { return blueprint_->count(); }
    int32_t minRelativeY() const { return blueprint_->minimum()[1]; }
    Json materialList() const;

    // Non-blocking batch query: fills outVersions[i] (>0 if resident, 0 if missing) and appends missing dirIndices.
    void queryVisibleVersions(std::span<const uint32_t> dirIndices,
        std::vector<uint32_t>& outVersions, std::vector<uint32_t>& outMissing);
    void requestChunks(std::span<const uint32_t> dirIndices);

    std::shared_ptr<const SubchunkData> getResident(uint32_t dirIndex);
    std::shared_ptr<const SubchunkData> ensureResidentSync(uint32_t dirIndex);
    std::optional<ResidentSnapshot> snapshotChunk(uint32_t dirIndex, bool loadIfMissing = false);
    std::vector<uint32_t> residentDirIndices() const;
    size_t residentCount() const;

    bool buildChunkMesh(uint32_t dirIndex, Document::Position origin, const ProjectionSettings& settings,
        const render::ProjectionTexturePack* textures, render::ProjectionChunkMesh& out,
        uint32_t& outMatchVersion);

    void resetMatches();
    void applyMatchUpdates(std::span<const MatchUpdate> updates);
    void matchStats(uint64_t& matched, uint64_t& wrong) const;
    std::vector<uint64_t> palettePlacedCounts() const;
    ProjectionPrinter::Counters printerCounters(Document::Position origin,
        const ProjectionSettings& settings) const;

    Json targets(Document::Position origin, Document::Position minimum, Document::Position maximum,
        size_t cursor, size_t limit) const;

private:
    struct ChunkEntry {
        std::shared_ptr<const SubchunkData> data;
        std::array<MatchState, ChunkedBlueprint::subchunkVolume> matches{};
        uint32_t matchVersion = 1;
        std::list<uint32_t>::iterator lruIt;
    };

    std::shared_ptr<const SubchunkData> loadSubchunkFromDisk(uint32_t dirIndex) const;
    ChunkEntry& insertResidentLocked(uint32_t dirIndex, std::shared_ptr<const SubchunkData> data);
    void touchLruLocked(ChunkEntry& entry);
    void bumpNeighborVersionsLocked(const std::array<int32_t, 3>& coord);
    void loaderMain();

    std::shared_ptr<const ChunkedBlueprint> blueprint_;
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::thread loader_;
    bool stopping_ = false;

    std::deque<uint32_t> queue_;
    std::unordered_set<uint32_t> queuedSet_;
    std::list<uint32_t> lru_;
    std::unordered_map<uint32_t, ChunkEntry> resident_;
    std::unordered_map<uint32_t, std::vector<std::pair<uint16_t, MatchState>>> persistedMatches_;

    uint64_t matchedBlocks_ = 0;
    uint64_t wrongBlocks_ = 0;
    std::vector<uint64_t> palettePlaced_;
    std::unordered_map<int32_t, uint64_t> layerPlaceablePlaced_;
};

}
