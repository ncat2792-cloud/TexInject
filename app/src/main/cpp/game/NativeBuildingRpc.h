#pragma once

#include <atomic>
#include <functional>
#include <span>
#include <string_view>
#include <cstdint>

namespace infinite::game {

class Signatures;
class NativeInventoryRequest;

class NativeBuildingRpc {
public:
    struct Targets {
        uintptr_t base, payload, destroy, table;
    };
    explicit NativeBuildingRpc(NativeInventoryRequest& sender) : sender(sender) {}
    static Targets resolve(Signatures& signatures);
    void install(Signatures& signatures);
    bool ready() const { return installed.load(std::memory_order_acquire); }
    bool send(void* player, std::span<const std::string> commands, std::string_view uuid,
        const std::function<bool(size_t, const std::function<void()>&)>& submit);

private:
    NativeInventoryRequest& sender;
    Targets targets{};
    std::atomic<bool> installed{false};
};

}
