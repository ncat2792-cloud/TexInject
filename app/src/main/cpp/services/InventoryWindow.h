#pragma once

#include "InventoryTransactions.h"
#include <optional>

namespace infinite {

class InventoryWindow {
public:
    using Time = InventoryTransactions::Time;
    enum class Phase { Idle, Opening, Opened, Ready, Closing, Fenced };
    enum class Command { None, Open, Close };
    void enter(InventoryTransactions::Session session);
    Command advance(Time now, bool needed, bool admitted, bool sender);
    bool opened(uint8_t window, bool playerInventory, Time now);
    void content();
    bool present(uint8_t window);
    void closed(uint8_t window);
    bool ready() const { return phase == Phase::Ready; }
    Phase state() const { return phase; }
    bool stopped() const { return stopping; }
    uint8_t id() const;
    void stop();
    void openNotSent();
private:
    std::optional<InventoryTransactions::Session> session;
    Phase phase = Phase::Idle;
    std::optional<uint8_t> window;
    std::optional<uint8_t> presentationWindow;
    Time deadline{};
    Time openedAt{};
    bool contents = false;
    bool presented = false;
    bool stopping = false;
};

}
