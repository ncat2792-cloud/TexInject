#pragma once

#include "core/Json.h"
#include <atomic>
#include <chrono>
#include <deque>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>

namespace infinite {

class Crafting;

// The Android owner commits the batch to the host application's SQLite database.
Json chestStorage(const cJSON& command);

class ChestMemory {
public:
    static constexpr uint32_t disconnect = 0x05, startGame = 0x0b, dimensionChange = 0x3d;
    static constexpr uint32_t open = 0x2e, close = 0x2f, content = 0x31, slot = 0x32, registry = 0xa2;
    static bool accepts(uint32_t packet);
    static bool validPage(const cJSON* arguments) {
        constexpr int maxOffset = 4095, maxPage = 4;
        constexpr size_t maxQuery = 100;
        const cJSON* query = cJSON_GetArrayItem(arguments, 1);
        const cJSON* offset = cJSON_GetArrayItem(arguments, 2);
        const cJSON* limit = cJSON_GetArrayItem(arguments, 3);
        if (cJSON_GetArraySize(arguments) != 4) return false;
        if (!cJSON_IsString(query) || !cJSON_IsNumber(offset) || !cJSON_IsNumber(limit)) return false;
        if (offset->valuedouble != offset->valueint || limit->valuedouble != limit->valueint) return false;
        return textLength(query->valuestring) <= maxQuery && offset->valueint >= 0 && offset->valueint <= maxOffset &&
            limit->valueint >= 1 && limit->valueint <= maxPage;
    }
    void configure(bool active);
    void leave();
    bool enabled() const { return active.load(); }
    void enter(uint64_t revision, const std::string& id, int dimension);
    void receive(uint64_t revision, uint32_t packet, std::string_view body);
    Json page(uint64_t revision, const cJSON& arguments);
    void locate(cJSON& checklist, const Crafting& crafting);
    Json toggle();
    void commit(bool requested = false);

private:
    using Clock = std::chrono::steady_clock;
    using Registry = std::unordered_map<int32_t, std::string>;
    struct Stack {
        std::string id;
        uint32_t count = 0, aux = 0;
    };
    struct Snapshot {
        std::string world;
        int dimension;
        int32_t x, y, z;
        std::vector<Stack> slots;
    };
    struct Window {
        uint8_t id;
        Clock::time_point opened;
        Snapshot contents;
    };
    static Registry itemRegistry(std::string_view body);
    static Json search(const std::string& id, const std::string& query, int offset, int limit);
    static Json serialize(const Snapshot& snapshot);
    void observe(uint32_t packet, std::string_view body);
    void reset(bool clearItems);
    std::atomic<bool> active{false};
    std::mutex storage, state;
    std::string world, lastSave, problem;
    uint64_t session = 0;
    int dimension = 0;
    Registry items;
    std::optional<Window> window;
    std::deque<Snapshot> pending;
    uint64_t registryGeneration = 0;
    uint64_t sequence = 0;
    bool writeFailed = false;
};

}
