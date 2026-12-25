#pragma once

#include "services/InventoryTransactions.h"
#include "core/Json.h"
#include <atomic>
#include <functional>

namespace infinite::game {

class HookManager;
class Signatures;

class NativeHotbarSelection {
public:
    struct Targets {
        uintptr_t tick, construct, destroy, hudSelect, modelSelect, hudTable, modelTable;
    };
    static Targets resolve(Signatures& signatures);
    void install(Signatures& signatures, HookManager& hooks);
    bool ready() const { return installed.load(std::memory_order_acquire); }
    uint64_t userSequence() const { return sequence.load(std::memory_order_acquire); }
    void changed();
    void manual(int32_t slot, int32_t container);
    void beginFrame(uint64_t world, const std::function<bool()>& admitted, InventoryTransactions& transactions,
        bool watch = false);
    void endFrame(uint64_t world, const std::function<uint8_t()>& selected, InventoryTransactions& transactions);
    uintptr_t tick(void* hud);
    std::function<void(uint64_t, uint8_t, uint8_t, bool)> selected;

private:
    struct Issued {
        InventoryTransactions::Ticket ticket;
        InventoryTransactions::Select selection;
        uint64_t world, frame;
    };
    void dispatch(void* hud);
    void reconcile(uint64_t world, std::optional<uint8_t> actual, InventoryTransactions& transactions);
    void observeSelection(uint64_t world, std::optional<uint8_t> actual);
    Targets targets{};
    void* original = nullptr;
    std::atomic<bool> installed{false};
    std::atomic<uint64_t> sequence{0};
    uint64_t frames = 0;
    std::optional<Issued> issued;
    struct Notice {
        uint64_t world, sequence, frame;
        uint8_t slot;
        bool manual;
        InventoryTransactions::Time at;
    };
    std::optional<Notice> notice;
    std::optional<uint8_t> previous;
    uint64_t observedWorld = 0;
    bool watching = false;
};

}
