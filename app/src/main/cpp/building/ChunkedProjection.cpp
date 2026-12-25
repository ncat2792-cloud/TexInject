#include "ChunkedProjection.h"
#include <algorithm>
#include <cassert>

namespace infinite::building {
namespace {

constexpr int32_t chunkEdge = ChunkedBlueprint::subchunkEdge;
constexpr std::array<std::array<int32_t, 3>, 6> faceNormals{{{0, 0, -1}, {0, 0, 1}, {-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}}};

bool isMismatch(MatchState state) {
    return state == MatchState::WrongBlock || state == MatchState::WrongState;
}

} // namespace

ChunkedProjection::ChunkedProjection(std::shared_ptr<const ChunkedBlueprint> blueprint)
    : blueprint_(std::move(blueprint)), palettePlaced_(blueprint_->palette().size(), 0ULL) {
    assert(blueprint_ != nullptr);
    loader_ = std::thread([this] { loaderMain(); });
}

ChunkedProjection::~ChunkedProjection() {
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_all();
    if (loader_.joinable()) loader_.join();
}

Json ChunkedProjection::materialList() const {
    Json array(cJSON_CreateArray(), cJSON_Delete);
    const auto& pal = blueprint_->palette();
    for (size_t i = 0; i < pal.size(); ++i) {
        const ChunkedBlueprint::PaletteEntry& m = pal[i];
        cJSON* item = cJSON_CreateObject();
        cJSON_AddNumberToObject(item, "index", static_cast<double>(i));
        setString(item, "name", m.bedrockId);
        cJSON_AddNumberToObject(item, "aux", m.bedrockAux);
        setString(item, "states", m.states);
        cJSON_AddItemToArray(array.get(), item);
    }
    return array;
}

std::shared_ptr<const ChunkedProjection::SubchunkData> ChunkedProjection::loadSubchunkFromDisk(uint32_t dirIndex) const {
    auto data = std::make_shared<SubchunkData>();
    data->dirIndex = dirIndex;
    data->coord = blueprint_->chunks()[dirIndex].coord;
    blueprint_->readSubchunkDense(dirIndex, data->grid);
    data->nonAirIndices.reserve(blueprint_->chunks()[dirIndex].blockCount);
    for (uint16_t idx = 0; idx < ChunkedBlueprint::subchunkVolume; ++idx) {
        if (data->grid[idx] != 0u) data->nonAirIndices.push_back(idx);
    }
    return data;
}

void ChunkedProjection::touchLruLocked(ChunkEntry& entry) {
    lru_.splice(lru_.begin(), lru_, entry.lruIt);
}

void ChunkedProjection::bumpNeighborVersionsLocked(const std::array<int32_t, 3>& coord) {
    for (const std::array<int32_t, 3>& n : faceNormals) {
        const std::optional<uint32_t> nDir = blueprint_->findChunk(coord[0] + n[0], coord[1] + n[1], coord[2] + n[2]);
        if (!nDir) continue;
        const auto it = resident_.find(*nDir);
        if (it != resident_.end()) ++it->second.matchVersion;
    }
}

ChunkedProjection::ChunkEntry& ChunkedProjection::insertResidentLocked(uint32_t dirIndex,
    std::shared_ptr<const SubchunkData> data) {
    const auto existing = resident_.find(dirIndex);
    if (existing != resident_.end()) {
        touchLruLocked(existing->second);
        return existing->second;
    }
    while (resident_.size() >= maxResidentChunks && !lru_.empty()) {
        const uint32_t victimDir = lru_.back();
        lru_.pop_back();
        const auto vit = resident_.find(victimDir);
        if (vit == resident_.end()) continue;
        std::vector<std::pair<uint16_t, MatchState>> nonPending;
        for (uint16_t idx : vit->second.data->nonAirIndices) {
            const MatchState st = vit->second.matches[idx];
            if (st != MatchState::Pending) nonPending.emplace_back(idx, st);
        }
        if (nonPending.empty()) persistedMatches_.erase(victimDir);
        else persistedMatches_[victimDir] = std::move(nonPending);
        resident_.erase(vit);
    }
    lru_.push_front(dirIndex);
    ChunkEntry entry;
    entry.data = std::move(data);
    entry.matches.fill(MatchState::Pending);
    entry.matchVersion = 1u;
    entry.lruIt = lru_.begin();
    const auto pit = persistedMatches_.find(dirIndex);
    if (pit != persistedMatches_.end()) {
        for (const auto& [idx, st] : pit->second) entry.matches[idx] = st;
        persistedMatches_.erase(pit);
    }
    const std::array<int32_t, 3> coord = entry.data->coord;
    auto [insertedIt, _] = resident_.emplace(dirIndex, std::move(entry));
    bumpNeighborVersionsLocked(coord);
    return insertedIt->second;
}

void ChunkedProjection::loaderMain() {
    for (;;) {
        uint32_t dirIndex = 0;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
            if (stopping_) return;
            dirIndex = queue_.front();
            queue_.pop_front();
            queuedSet_.erase(dirIndex);
            if (resident_.contains(dirIndex)) continue;
        }
        std::shared_ptr<const SubchunkData> loaded;
        try {
            loaded = loadSubchunkFromDisk(dirIndex);
        } catch (const Error&) {
            continue;
        }
        std::lock_guard lock(mutex_);
        if (stopping_) return;
        insertResidentLocked(dirIndex, std::move(loaded));
    }
}

void ChunkedProjection::queryVisibleVersions(std::span<const uint32_t> dirIndices,
    std::vector<uint32_t>& outVersions, std::vector<uint32_t>& outMissing) {
    outVersions.resize(dirIndices.size());
    outMissing.clear();
    std::lock_guard lock(mutex_);
    for (size_t i = 0; i < dirIndices.size(); ++i) {
        const uint32_t dir = dirIndices[i];
        const auto it = resident_.find(dir);
        if (it != resident_.end()) {
            touchLruLocked(it->second);
            outVersions[i] = it->second.matchVersion;
        } else {
            outVersions[i] = 0u;
            outMissing.push_back(dir);
        }
    }
}

void ChunkedProjection::requestChunks(std::span<const uint32_t> dirIndices) {
    if (dirIndices.empty()) return;
    bool notify = false;
    {
        std::lock_guard lock(mutex_);
        for (uint32_t dir : dirIndices) {
            if (queue_.size() >= maxPendingRequests) break;
            if (dir >= blueprint_->chunks().size()) continue;
            if (resident_.contains(dir) || queuedSet_.contains(dir)) continue;
            queue_.push_back(dir);
            queuedSet_.insert(dir);
            notify = true;
        }
    }
    if (notify) wake_.notify_one();
}

std::shared_ptr<const ChunkedProjection::SubchunkData> ChunkedProjection::getResident(uint32_t dirIndex) {
    std::lock_guard lock(mutex_);
    const auto it = resident_.find(dirIndex);
    if (it == resident_.end()) return nullptr;
    touchLruLocked(it->second);
    return it->second.data;
}

std::shared_ptr<const ChunkedProjection::SubchunkData> ChunkedProjection::ensureResidentSync(uint32_t dirIndex) {
    {
        std::lock_guard lock(mutex_);
        const auto it = resident_.find(dirIndex);
        if (it != resident_.end()) {
            touchLruLocked(it->second);
            return it->second.data;
        }
    }
    std::shared_ptr<const SubchunkData> loaded = loadSubchunkFromDisk(dirIndex);
    std::lock_guard lock(mutex_);
    return insertResidentLocked(dirIndex, std::move(loaded)).data;
}

std::optional<ChunkedProjection::ResidentSnapshot> ChunkedProjection::snapshotChunk(
    uint32_t dirIndex, bool loadIfMissing) {
    {
        std::lock_guard lock(mutex_);
        const auto it = resident_.find(dirIndex);
        if (it != resident_.end()) {
            touchLruLocked(it->second);
            return ResidentSnapshot{it->second.data, it->second.matches, it->second.matchVersion};
        }
    }
    if (!loadIfMissing) return std::nullopt;
    std::shared_ptr<const SubchunkData> loaded = loadSubchunkFromDisk(dirIndex);
    std::lock_guard lock(mutex_);
    ChunkEntry& entry = insertResidentLocked(dirIndex, std::move(loaded));
    return ResidentSnapshot{entry.data, entry.matches, entry.matchVersion};
}

std::vector<uint32_t> ChunkedProjection::residentDirIndices() const {
    std::lock_guard lock(mutex_);
    std::vector<uint32_t> out;
    out.reserve(resident_.size());
    for (const auto& [dir, _] : resident_) out.push_back(dir);
    return out;
}

size_t ChunkedProjection::residentCount() const {
    std::lock_guard lock(mutex_);
    return resident_.size();
}

void ChunkedProjection::resetMatches() {
    std::lock_guard lock(mutex_);
    persistedMatches_.clear();
    matchedBlocks_ = 0;
    wrongBlocks_ = 0;
    std::fill(palettePlaced_.begin(), palettePlaced_.end(), 0ULL);
    layerPlaceablePlaced_.clear();
    for (auto& [_, entry] : resident_) {
        entry.matches.fill(MatchState::Pending);
        ++entry.matchVersion;
    }
}

void ChunkedProjection::applyMatchUpdates(std::span<const MatchUpdate> updates) {
    if (updates.empty()) return;
    const auto& palette = blueprint_->palette();
    std::lock_guard lock(mutex_);
    for (const MatchUpdate& u : updates) {
        const auto it = resident_.find(u.dirIndex);
        if (it == resident_.end()) continue;
        ChunkEntry& entry = it->second;
        const MatchState prev = entry.matches[u.localIdx];
        if (prev == u.state) continue;
        const uint32_t palId = entry.data->grid[u.localIdx];
        if (palId == 0u) continue;
        const ChunkedBlueprint::PaletteEntry& pe = palette[palId - 1u];
        const int32_t relY = entry.data->coord[1] * chunkEdge + static_cast<int32_t>((u.localIdx >> 8) & 15u);

        if (prev == MatchState::Exact) {
            --matchedBlocks_;
            --palettePlaced_[palId - 1u];
            if (pe.placeable) --layerPlaceablePlaced_[relY];
        } else if (isMismatch(prev)) {
            --wrongBlocks_;
        }
        if (u.state == MatchState::Exact) {
            ++matchedBlocks_;
            ++palettePlaced_[palId - 1u];
            if (pe.placeable) ++layerPlaceablePlaced_[relY];
        } else if (isMismatch(u.state)) {
            ++wrongBlocks_;
        }

        entry.matches[u.localIdx] = u.state;
        ++entry.matchVersion;

        if (isMismatch(prev) != isMismatch(u.state)) {
            const int32_t lx = u.localIdx & 15;
            const int32_t ly = (u.localIdx >> 8) & 15;
            const int32_t lz = (u.localIdx >> 4) & 15;
            const auto bumpAdj = [&](int32_t dx, int32_t dy, int32_t dz) {
                const std::optional<uint32_t> nDir = blueprint_->findChunk(
                    entry.data->coord[0] + dx, entry.data->coord[1] + dy, entry.data->coord[2] + dz);
                if (!nDir) return;
                const auto nit = resident_.find(*nDir);
                if (nit != resident_.end()) ++nit->second.matchVersion;
            };
            if (lx == 0) bumpAdj(-1, 0, 0);
            else if (lx == 15) bumpAdj(1, 0, 0);
            if (ly == 0) bumpAdj(0, -1, 0);
            else if (ly == 15) bumpAdj(0, 1, 0);
            if (lz == 0) bumpAdj(0, 0, -1);
            else if (lz == 15) bumpAdj(0, 0, 1);
        }
    }
}

void ChunkedProjection::matchStats(uint64_t& matched, uint64_t& wrong) const {
    std::lock_guard lock(mutex_);
    matched = matchedBlocks_;
    wrong = wrongBlocks_;
}

std::vector<uint64_t> ChunkedProjection::palettePlacedCounts() const {
    std::lock_guard lock(mutex_);
    return palettePlaced_;
}

ProjectionPrinter::Counters ChunkedProjection::printerCounters(Document::Position origin,
    const ProjectionSettings& settings) const {
    ProjectionPrinter::Counters out{};
    const int64_t bottom = int64_t{origin[1]} + blueprint_->minimum()[1];
    for (const auto& [relY, cnt] : blueprint_->layerPlaceableCounts()) {
        if (settings.layer(int64_t{origin[1]} + relY, bottom)) out.total += cnt;
    }
    for (const auto& [relY, cnt] : blueprint_->layerSkippedCounts()) {
        if (settings.layer(int64_t{origin[1]} + relY, bottom)) out.skipped += cnt;
    }
    std::lock_guard lock(mutex_);
    for (const auto& [relY, cnt] : layerPlaceablePlaced_) {
        if (settings.layer(int64_t{origin[1]} + relY, bottom)) out.placed += cnt;
    }
    return out;
}

Json ChunkedProjection::targets(Document::Position origin, Document::Position minimum,
    Document::Position maximum, size_t cursor, size_t limit) const {
    assert(limit > 0 && limit <= 64);
    std::array<size_t, 3> dims{};
    size_t volume = 1;
    for (size_t axis = 0; axis < 3; ++axis) {
        const int64_t extent = int64_t{maximum[axis]} - minimum[axis] + 1;
        assert(extent >= 1 && extent <= 32);
        dims[axis] = static_cast<size_t>(extent);
        volume *= dims[axis];
    }
    if (cursor > volume) throw Error("building_cursor", "投影目标游标越界");

    std::unordered_map<uint32_t, std::shared_ptr<const SubchunkData>> localCache;
    const auto& palette = blueprint_->palette();
    Json result = object();
    cJSON* rows = cJSON_AddArrayToObject(result.get(), "targets");
    size_t emitted = 0;

    while (cursor < volume) {
        const std::array<size_t, 3> local{cursor % dims[0], cursor / dims[0] / dims[2], cursor / dims[0] % dims[2]};
        ++cursor;
        std::array<int64_t, 3> world{};
        Document::Position rel{};
        bool ok = true;
        for (size_t axis = 0; axis < 3; ++axis) {
            world[axis] = int64_t{minimum[axis]} + static_cast<int64_t>(local[axis]);
            const int64_t diff = world[axis] - origin[axis];
            if (diff < INT32_MIN || diff > INT32_MAX) ok = false;
            else rel[axis] = static_cast<int32_t>(diff);
        }
        if (!ok) continue;
        const int32_t cx = ChunkedBlueprint::floorDiv16(rel[0]);
        const int32_t cy = ChunkedBlueprint::floorDiv16(rel[1]);
        const int32_t cz = ChunkedBlueprint::floorDiv16(rel[2]);
        const std::optional<uint32_t> dir = blueprint_->findChunk(cx, cy, cz);
        if (!dir) continue;
        auto it = localCache.find(*dir);
        if (it == localCache.end()) it = localCache.emplace(*dir, loadSubchunkFromDisk(*dir)).first;
        const uint16_t lidx = ChunkedBlueprint::coordsToLocal(rel[0] - cx * 16, rel[1] - cy * 16, rel[2] - cz * 16);
        const uint32_t palId = it->second->grid[lidx];
        if (palId == 0u) continue;
        const ChunkedBlueprint::PaletteEntry& pe = palette[palId - 1u];
        if (pe.unsupported) throw Error("building_mapping", "方块映射缺失：" + pe.identifier);
        if (pe.skipped || pe.phase == BlockMapper::Phase::Clear) continue;

        cJSON* row = cJSON_CreateObject();
        cJSON_AddItemToArray(rows, row);
        cJSON_AddNumberToObject(row, "x", static_cast<double>(world[0]));
        cJSON_AddNumberToObject(row, "y", static_cast<double>(world[1]));
        cJSON_AddNumberToObject(row, "z", static_cast<double>(world[2]));
        setString(row, "id", pe.bedrockId);
        cJSON_AddNumberToObject(row, "aux", pe.bedrockAux);
        cJSON_AddNumberToObject(row, "phase", static_cast<unsigned>(pe.phase));
        cJSON_AddBoolToObject(row, "stateful", pe.stateful);
        if (++emitted == limit) break;
    }

    const bool complete = cursor == volume;
    setString(result.get(), "state", complete ? "complete" : "page");
    if (complete) cJSON_AddNullToObject(result.get(), "nextCursor");
    else setString(result.get(), "nextCursor", std::to_string(cursor));
    return result;
}

}
