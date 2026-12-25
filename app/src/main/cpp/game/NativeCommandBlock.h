#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

namespace infinite::game {

class Signatures;
class NativeInventoryRequest;

class NativeCommandBlock {
public:
    struct Targets {
        uintptr_t table = 0;
        uintptr_t ctor = 0;
        uintptr_t dtor = 0;
        uintptr_t stringCtor = 0;
    };
    struct Record {
        std::array<int32_t, 3> position{};
        uint16_t mode = 0;
        bool needRedstone = true;
        bool conditional = false;
        bool trackOutput = true;
        bool executeFirst = false;
        int32_t tickDelay = 0;
        std::string command;
        std::string lastOutput;
        std::string name;
        std::string filteredName;
    };

    explicit NativeCommandBlock(NativeInventoryRequest& sender) : sender(sender) {}
    static Targets resolve(Signatures& signatures);
    void install(Signatures& signatures);
    bool ready() const { return installed.load(std::memory_order_acquire); }
    bool send(const Record& record, const std::function<bool(const std::function<void()>&)>& submit);

private:
    NativeInventoryRequest& sender;
    Targets targets{};
    std::atomic<bool> installed{false};
};

} // namespace infinite::game
