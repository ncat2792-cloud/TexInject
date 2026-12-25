#pragma once

#include "EngineTypes.h"
#include "Signatures.h"
#include <atomic>
#include <functional>

namespace infinite::game {

class ContainerReader {
public:
    struct Targets {
        uintptr_t weakGet, weakLock, weakRelease, sharedRelease;
        uintptr_t managerTable, window, type, member;
        uintptr_t levelTable, cursorTable, capacity, slot;
    };
    struct Borrowed {
        const void* model;
        const void* cursor;
        uint16_t capacity;
        uintptr_t getSlot;
        const void* slot(uint16_t index) const;
        const void* cursorStack() const;
    };

    ContainerReader() = default;
    ~ContainerReader();
    ContainerReader(const ContainerReader&) = delete;
    ContainerReader& operator=(const ContainerReader&) = delete;
    static Targets resolve(Signatures& signatures);
    void install(Signatures& signatures);
    bool ready() const { return installed.load(std::memory_order_acquire); }
    // Native models and stacks are borrowed exclusively inside this game-thread visitor.
    bool visit(void* player, uint64_t opening, uint8_t window, uint16_t capacity,
        const std::function<void(const Borrowed&)>& visitor);
    void reset();

private:
    Targets targets{};
    std::atomic<bool> installed{false};
    uint64_t opening = 0;
    void* retainedWeak = nullptr;
};

}
