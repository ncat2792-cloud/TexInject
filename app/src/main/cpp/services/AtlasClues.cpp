#include "Atlas.h"
#include "infinite_rust_wire.h"
#include <algorithm>
#include <utility>

namespace infinite::atlas {
namespace {

constexpr size_t maximumMaps = 48;
constexpr unsigned requiredTicks = 15;

struct Objective { int32_t kind; const char* name; };
constexpr Objective objectives[] = {
    {14, "林地府邸"}, {15, "海底神殿"}, {17, "沙漠村庄"}, {18, "平原村庄"}, {19, "热带草原村庄"},
    {20, "雪原村庄"}, {21, "针叶林村庄"}, {22, "丛林神庙"}, {23, "沼泽小屋"}, {24, "试炼密室"}
};

}

const char* clueName(int32_t kind) {
    for (const Objective& objective : objectives) {
        if (kind == objective.kind) return objective.name;
    }
    return nullptr;
}

void MapTracker::listen(uint64_t next) {
    std::lock_guard lock(mutex);
    if (next == session) return;
    session = next;
    maps.clear();
    held.reset();
    findings = {};
    tracking.store(false, std::memory_order_release);
}

void MapTracker::receive(uint64_t source, std::string_view body) {
    std::lock_guard lock(mutex);
    if (source != session) return;
    struct Guard {
        IrMapUpdate raw{};
        ~Guard() { ir_bedrock_map_update_free(&raw); }
    } guard;
    IrError err{};
    if (!ir_bedrock_parse_map_packet(reinterpret_cast<const uint8_t*>(body.data()), body.size(),
                                     &guard.raw, &err)) {
        findings.problem = "探索地图数据格式错误";
        return;
    }
    if (!guard.raw.has_update) return;
    MapUpdate update{guard.raw.id, {}};
    update.objectives.reserve(guard.raw.objectives_len);
    for (size_t i = 0; i < guard.raw.objectives_len; ++i) {
        const IrMapObjective& item = guard.raw.objectives_ptr[i];
        update.objectives.push_back({item.x, item.z, item.dimension, item.radius, item.kind});
    }
    const std::deque<MapUpdate>::iterator prior = std::find_if(maps.begin(), maps.end(),
        [&update](const MapUpdate& map) { return map.id == update.id; });
    if (prior != maps.end()) {
        if (prior->objectives == update.objectives) return;
        if (held && held->id == prior->id) held.reset();
        maps.erase(prior);
    }
    if (!update.objectives.empty()) {
        if (maps.size() == maximumMaps) {
            if (held && held->id == maps.front().id) held.reset();
            maps.pop_front();
        }
        maps.push_back(std::move(update));
    }
    tracking.store(!maps.empty(), std::memory_order_release);
}

void MapTracker::interrupted(uint64_t source, std::string problem) {
    std::lock_guard lock(mutex);
    if (source != session) return;
    held.reset();
    findings.problem = std::move(problem);
}

void MapTracker::observe(uint64_t source, std::optional<HeldMap> selected) {
    std::lock_guard lock(mutex);
    if (source != session) return;
    if (selected != held) {
        held = selected;
        heldTicks = 0;
    }
    if (!selected) return;
    const std::deque<MapUpdate>::iterator found = std::find_if(maps.begin(), maps.end(),
        [&selected](const MapUpdate& map) { return map.id == selected->id; });
    if (found == maps.end()) {
        held.reset();
        return;
    }
    ++heldTicks;
    if (heldTicks < requiredTicks) return;
    findings.clues.insert(findings.clues.end(), found->objectives.begin(), found->objectives.end());
    maps.erase(found);
    held.reset();
    tracking.store(!maps.empty(), std::memory_order_release);
}

Findings MapTracker::collect(uint64_t source) {
    std::lock_guard lock(mutex);
    if (source != session) return {};
    return std::exchange(findings, Findings{});
}

}
