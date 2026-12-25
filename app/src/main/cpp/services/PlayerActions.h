#pragma once

#include <atomic>
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>

namespace infinite {

class PlayerActions {
public:
    enum class Kind { Look, Move, Jump, Mine, Place, Use, Attack, Interact, Count };
    enum class State { Queued, Active, Applied, Submitted, Observed, Rejected, Cancelled, Uncertain };
    enum class Phase { Before, After, Cleanup };
    enum class Targeting { Crosshair, ExplicitBlock, ExplicitEntity };
    struct Angles {
        float pitch = 0, yaw = 0;
    };
    struct Block {
        int32_t x, y, z;
        uint8_t face;
        bool operator==(const Block&) const = default;
    };
    struct Request {
        uint64_t world;
        Kind kind;
        unsigned frames = 1;
        Angles angles{};
        float strafe = 0, forward = 0;
        std::optional<Block> block{};
        std::optional<uint64_t> entity{};
        bool restoreView = false;
        // The engine arguments are borrowed for this game-thread call.
        std::function<bool(void* player, void* client)> permit{};
        Targeting targeting = Targeting::Crosshair;
        struct HeldStack {
            uint8_t slot;
            int32_t networkId;
        };
        std::optional<HeldStack> held{};
        std::array<float, 3> click{0.5f, 0.5f, 0.5f};
    };
    struct Result {
        State state;
        const char* reason = nullptr;
    };
    class Ticket {
    public:
        Result status() const;
        void cancel();

    private:
        friend class PlayerActions;
        mutable std::mutex mutex;
        Result result{State::Queued};
        std::atomic<bool> cancelled{false};
    };
    using Handle = std::shared_ptr<Ticket>;
    using Dispatch = std::function<Result(const Request&, Phase, unsigned)>;

    Handle submit(Request request);
    void cancelAll();
    void update(Phase phase, uint64_t world, bool admitted, const Dispatch& dispatch);
    static bool terminal(State state);

private:
    struct Work {
        Request request;
        Handle ticket;
        unsigned frames = 0;
        bool started = false;
    };
    std::mutex mutex;
    std::shared_ptr<Work> active;
};

}
