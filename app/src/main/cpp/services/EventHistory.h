#pragma once

#include "core/Json.h"
#include <deque>
#include <mutex>

namespace infinite {

class EventHistory {
public:
    void record(uint64_t world, Json fields);
    Json read(uint64_t currentWorld, std::string_view expectedWorld, std::string_view cursor);

private:
    void resetWorld(uint64_t value);
    std::mutex mutex;
    uint64_t world = 0, sequence = 0;
    std::deque<Json> rows;
};

}
