#pragma once

#include <chrono>
#include <compare>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <variant>

namespace infinite {

class InventoryTransactions {
public:
    using Clock = std::chrono::steady_clock;
    using Time = Clock::time_point;

    enum class Owner { PlayerActions, HotbarRefill, ChestPager, Fishing, AutoTool, AutoFarmer, AutoBreed, Building, CommandMusic, Script };

    struct Session {
        // Connection generations identify a new peer even when its engine address is reused.
        uint64_t world, connection;
        bool operator==(const Session&) const = default;
    };
    struct Position {
        // Nonzero tokens identify individual stock container openings.
        static constexpr uint64_t playerInventory = 0;
        static constexpr uint16_t playerSlots = 36;
        static constexpr uint16_t hotbarSlots = 9;
        uint64_t container;
        uint16_t slot;
        bool operator==(const Position&) const = default;
    };
    struct Slot {
        Position position;
        int32_t stackId;
        uint16_t count;
        bool operator==(const Slot&) const = default;
    };
    struct Select {
        uint8_t hotbarSlot;
        uint64_t userSequence = 0;
        bool operator==(const Select&) const = default;
    };
    struct Transfer {
        enum class Kind { Move, WholeMove, Swap, Refill };
        Kind kind;
        Slot source, destination;
        uint16_t quantity;
    };
    using Operation = std::variant<Select, Transfer>;
    struct Ticket {
        Owner owner;
        uint64_t sequence;
        bool operator==(const Ticket&) const = default;
    };
    struct Receipt {
        int32_t id;
        auto operator<=>(const Receipt&) const = default;
    };
    struct SlotPair {
        Slot source, destination;
        bool operator==(const SlotPair&) const = default;
    };
    using Evidence = std::variant<Select, SlotPair>;
    enum class ServerOutcome { Accepted, Rejected, Uncertain };
    struct Acknowledgement {
        Session session;
        Receipt receipt;
        ServerOutcome outcome;
        std::optional<Evidence> evidence;
    };
    enum class Admission { Queued, Busy, Unavailable, Invalid, Fenced };
    struct EnqueueResult {
        Admission admission;
        std::optional<Ticket> ticket;
    };
    enum class State {
        Queued, Preparing, WaitingForAck, WaitingForReadback, Confirmed, Rejected, Ambiguous, Cancelled, NotSubmitted, Fenced
    };
    struct Result {
        State state;
        std::optional<Evidence> evidence;
        std::string error{};
    };
    struct PendingStackRequest {
        Receipt receipt;
        SlotPair slots;
    };
    struct Readback {
        Ticket ticket;
        Evidence expected;
    };

    class Submission {
    public:
        Submission(const Submission&) = delete;
        Submission& operator=(const Submission&) = delete;

        // Arm immediately before the stock call. A successful arm commits the single dispatch.
        bool arm(Receipt receipt, Time now) const;
        void refuse(std::string error) const;
        bool beginSelection(Time now) const;
        Ticket identity() const { return ticket; }

    private:
        friend class InventoryTransactions;
        Submission(InventoryTransactions& transactions, Ticket ticket) : transactions(transactions), ticket(ticket) {}

        InventoryTransactions& transactions;
        Ticket ticket;
    };

    using Dispatch = std::function<void(const Operation&, const Submission&)>;
    enum class DispatchKind { Any, Selection, Transfer };

    // Game-thread entry points. Dispatch checks the live pre-image and borrows its arguments for that call.
    void observeSession(Session session);
    void tick(Time now, const Dispatch& dispatch, DispatchKind kind = DispatchKind::Any) noexcept;
    std::optional<Readback> pendingReadback() const;
    void reconcile(Ticket ticket, const Evidence& observed, Time now);
    void interruptSelection(Ticket ticket);
    void selectionObserved(Ticket ticket, const Select& actual);

    EnqueueResult enqueue(Session session, Owner owner, const Operation& operation,
        std::optional<Time> deadline = std::nullopt);
    bool acquire(Session session, Owner owner);
    void release(Owner owner);
    std::optional<State> state(Ticket ticket) const;
    std::optional<Result> takeResult(Ticket ticket);
    // An armed operation remains owned until its response, timeout or loss of observation.
    void cancel(Ticket ticket);

    // Ingress supplies copied values from the stock server response on the corresponding connection.
    std::optional<PendingStackRequest> pendingStackRequest(Session session) const;
    void acknowledge(const Acknowledgement& acknowledgement, Time now);
    void observationLost(Session session);
    bool hasWork(Session session, DispatchKind kind = DispatchKind::Any) const;
    std::set<int32_t> stackFences() const;

private:
    struct Request {
        Ticket ticket;
        Operation operation;
        State state = State::Queued;
        std::optional<Evidence> evidence;
        std::string error{};
        std::optional<Time> deadline{};
    };
    struct PendingResponse {
        std::optional<Receipt> receipt;
        Time deadline;
        std::optional<Evidence> evidence;
    };

    bool arm(Ticket ticket, Receipt receipt, Time now);
    bool beginSelection(Ticket ticket, Time now);
    void refuse(Ticket ticket, std::string error);
    bool fenced(const Operation& operation) const;
    void fenceStacks(const Slot& source, const Slot& destination);
    void finish(State state, const std::optional<Evidence>& evidence = std::nullopt);
    void cancelUnconfirmed();
    void expire(Time now);

    mutable std::mutex mutex;
    std::optional<Session> session;
    bool observing = false;
    bool dispatching = false;
    uint64_t sequence = 0;
    std::map<Owner, Request> requests;
    std::optional<Owner> active;
    std::optional<Owner> lease;
    std::optional<PendingResponse> waiting;
    std::set<Receipt> usedReceipts;
    std::set<int32_t> uncertainStacks;
    std::optional<Ticket> uncertainSelection;
};

}
