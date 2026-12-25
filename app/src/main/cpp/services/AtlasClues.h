#pragma once

#include <atomic>
#include <deque>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string_view>
#include <vector>

namespace infinite::atlas {

constexpr size_t clueLimit = 512;
constexpr int32_t baseRadius = 64;
constexpr int32_t maximumScale = 4;
struct Clue {
    int32_t x, z, dimension, radius, kind;
    bool operator==(const Clue&) const = default;
};

const char* clueName(int32_t kind);
std::vector<Clue> readClues(const std::filesystem::path& path);
void writeClues(const std::filesystem::path& path, const std::vector<Clue>& clues);

struct HeldMap {
    int64_t id;
    int32_t slot, item, stack;
    bool operator==(const HeldMap&) const = default;
};

struct MapUpdate {
    int64_t id;
    std::vector<Clue> objectives;
};

struct Findings {
    std::vector<Clue> clues;
    std::string problem;
};

class MapTracker {
public:
    void listen(uint64_t session);
    void receive(uint64_t session, std::string_view body);
    bool pending() const { return tracking.load(std::memory_order_acquire); }
    void observe(uint64_t session, std::optional<HeldMap> selected);
    void interrupted(uint64_t session, std::string problem);
    Findings collect(uint64_t session);

private:
    std::mutex mutex;
    uint64_t session = 0;
    std::atomic<bool> tracking{false};
    std::deque<MapUpdate> maps;
    std::optional<HeldMap> held;
    unsigned heldTicks = 0;
    Findings findings;
};

}
