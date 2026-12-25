#pragma once

#include "core/Json.h"
#include "AtlasClues.h"
#include <array>
#include <chrono>
#include <deque>
#include <filesystem>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <vector>

namespace infinite::atlas {

constexpr int32_t surface = 10000;
constexpr int32_t endIslands = 10002;
constexpr int32_t netherRoof = 10003;
constexpr int32_t cellWidth = 4;
constexpr int32_t bandHeight = 16;
constexpr int32_t noObject = std::numeric_limits<int32_t>::min();
constexpr int32_t worldLimit = 30'000'000;
constexpr int32_t heightLimit = 2048;
constexpr size_t layerLimit = 260;
constexpr size_t cellLimit = 262144;
constexpr size_t detailLimit = 1536;
constexpr size_t markerLimit = 512;

enum class Terrain : uint8_t {
    Unknown, Grass, Soil, Rock, Sand, Water, Lava, Snow, Wood, Masonry, DeepStone,
    Netherrack, SoulSand, EndStone, Void, CaveWall, Wetland, Basalt, Crimson, Warped, Ice
};

enum Feature : uint32_t {
    Tree = 1, SnowTree = 2, Road = 4, Field = 8, Roof = 16, Bridge = 32,
    Passage = 64, Footprint = 128, Shrub = 256, Pillar = 512,
    Cherry = 1U << 10, Flower = 1U << 11, Birch = 1U << 12, DarkOak = 1U << 13,
    Spruce = 1U << 14, Jungle = 1U << 15, Bamboo = 1U << 16, Mangrove = 1U << 17,
    Cactus = 1U << 18, Clay = 1U << 19, BlueIce = 1U << 20, Coral = 1U << 21,
    Moss = 1U << 22, Dripstone = 1U << 23, SoulFire = 1U << 24, Chorus = 1U << 25,
    Flowing = 1U << 26, CrimsonGrowth = 1U << 27, WarpedGrowth = 1U << 28, Resurveyed = 1U << 31
};

struct Point {
    int32_t x, z;
    auto operator<=>(const Point&) const = default;
};

struct Tile {
    int32_t y = 0;
    int32_t object = noObject;
    uint32_t flags = 0;
    Terrain material = Terrain::Unknown;
    uint64_t seen = 0;
};

struct Detail { int32_t y; Terrain material; };
using Quarters = std::array<Detail, 4>;

struct Layer {
    uint64_t ticks = 0;
    std::deque<Point> order, walk, detailOrder;
    std::map<Point, Tile> tiles;
    std::map<Point, int32_t> steps;
    std::map<Point, Quarters> details;
};

struct Marker {
    std::string id, name, icon;
    uint64_t version;
    int32_t x, y, z, layer;
};

struct Notes {
    uint64_t revision = 0;
    std::vector<Marker> markers;
};

using History = std::map<int32_t, Layer>;
History readHistory(const std::filesystem::path& path);
void writeHistory(const std::filesystem::path& path, const History& history);
Notes readNotes(const std::filesystem::path& path, int dimension);
void writeNotes(const std::filesystem::path& path, const Notes& notes);
void editNote(Notes& notes, const std::string& action, const cJSON& input, int dimension, int32_t layer);
Json iconLibrary(const std::filesystem::path& path);
Json saveIcon(const std::filesystem::path& path, const cJSON& input);

struct Observation {
    Point cell;
    Tile tile;
    std::optional<Quarters> detail;
};

const char* mountName(const cJSON& observation);

enum class Sky { Unknown, Clear, Dawn, Dusk, Stars, Rain, Snow };

struct Survey {
    std::string world;
    int32_t dimension = 0;
    uint64_t session = 0;
    uint64_t tick = 0;
    int32_t layer = surface;
    int32_t minY = 0, maxY = 0;
    double x = 0, y = 0, z = 0, yaw = 0;
    std::optional<int32_t> footprint;
    bool viewing = false;
    Sky sky = Sky::Unknown;
    std::chrono::steady_clock::time_point sampledAt{};
    const char* mount = "unknown";
    std::optional<bool> night;
    std::optional<bool> hudVisible;
    std::vector<Observation> cells;
    Findings findings;
    int32_t cursor = 0;
    Point center{};
};

struct SurveyPlan {
    uint64_t session = 0;
    int32_t layer = surface;
    int32_t cursor = 0;
    Point center{};
};

class Scenery {
public:
    using Time = std::chrono::steady_clock::time_point;
    void observe(const Survey& sample, Time now);
    const char* line(Time now) const;

private:
    struct Recent { Tile tile; Time seen; };
    std::map<Point, Recent> nearby;
    using Line = std::array<const char*, 3>;
    std::map<const Line*, size_t> variants;
    const Line* candidate = nullptr;
    const Line* previous = nullptr;
    Time evaluateAt{}, showingUntil{}, quietUntil{};
    const char* text = "";
};

class Journal {
public:
    explicit Journal(std::filesystem::path root);
    void enable(bool value);
    bool isEnabled() const { return enabled; }
    void leave();
    void flush();
    void observe(Survey survey);
    void edit(const std::string& action, const cJSON& input, uint64_t session);
    Json icons() const;
    Json addIcon(const cJSON& input);
    SurveyPlan plan() const;
    Json status(uint64_t session) const;
    Json page(const cJSON& request, uint64_t session) const;
    struct WorldMarkers {
        bool ready = false;
        bool hudVisible = true;
        uint64_t session = 0;
        std::vector<Marker> markers;
    };
    Json renderRaster(const cJSON& request, uint64_t session, std::string& rgbaOut) const;
    Json pick(const cJSON& request, uint64_t session) const;
    WorldMarkers worldMarkerSnapshot(uint64_t session) const;

private:
    bool editable(int32_t layer) const;
    void enter(const Survey& survey);
    void mergeClues(const Findings& findings);
    void syncMarkerCache();
    std::filesystem::path root, terrainFile, notesFile, cluesFile;
    bool enabled = false;
    uint64_t revision = 0;
    uint64_t savedRevision = 0;
    Survey current;
    History history;
    Notes notes;
    std::vector<Clue> clues;
    std::string clueProblem;
    Scenery scenery;
    mutable std::mutex markerCacheMutex;
    WorldMarkers markerCache;
};

}
