#pragma once

#include "services/InventoryTransactions.h"
#include <atomic>
#include <dobby.h>

namespace infinite::game {

class HookManager;
class Signatures;

class NativeInventoryRequest {
public:
    struct Targets {
        uintptr_t send;
        uintptr_t allocate, deallocate;
        uintptr_t place, swap, destroyAction;
        uintptr_t makeData, destroyData, destroyBatch;
        uintptr_t makePacket, destroyPacket;
        uintptr_t advanceId, assignId, idTable, counter;
        uintptr_t open, close, runtimeId, uiCall, uiMethod;
    };

    static Targets resolve(Signatures& signatures);
    void install(Signatures& signatures, HookManager& hooks);
    bool ready() const { return installed.load(std::memory_order_acquire); }
    void beginFrame();
    bool hasSender() const;
    void sendPacket(const void* packet) const;
    bool open(void* player);
    void close(uint8_t window);
    void capture(void* sender, const void* packet);
    void submit(const InventoryTransactions::Transfer& transfer, const InventoryTransactions::Submission& submission,
        const std::function<bool()>& current);
    bool submitAnvilInput(uint16_t sourceSlot, uint8_t count, int32_t stackId, int32_t& requestIdOut);
    void endFrame();
    std::function<bool(uint8_t, const void*)> presentation;
    std::function<void(const void*)> packetObserver;
    void present(DobbyRegisterContext& context);

private:
    Targets targets{};
    void* original = nullptr;
    std::atomic<bool> installed{false};
};

}
