#include "InventoryWindow.h"
#include <cassert>

namespace infinite {
namespace {
constexpr std::chrono::seconds responseTime{8};
constexpr std::chrono::milliseconds settleDelay{10};
}

void InventoryWindow::enter(InventoryTransactions::Session next) {
    if (session == next) return;
    session = next;
    phase = Phase::Idle;
    window.reset();
    presentationWindow.reset();
    openedAt = {};
    contents = presented = stopping = false;
}

InventoryWindow::Command InventoryWindow::advance(Time now, bool needed, bool admitted, bool sender) {
    assert(session);
    if (phase == Phase::Idle) {
        if (!needed || !admitted || !sender) return Command::None;
        contents = presented = stopping = false;
        phase = Phase::Opening;
        deadline = now + responseTime;
        return Command::Open;
    }
    if (phase == Phase::Opening || phase == Phase::Opened || phase == Phase::Ready) {
        if (!needed || !admitted) stopping = true;
        if (phase != Phase::Ready && now >= deadline) stopping = true;
        if (phase == Phase::Opened && presented && !stopping &&
            (contents || now >= openedAt + settleDelay)) phase = Phase::Ready;
        if (!stopping || !window || !presented) return Command::None;
        // Local player inventory (window id 0) is retired locally; Bedrock does not ack ContainerClose(0).
        if (*window == 0) {
            phase = Phase::Idle;
            window.reset();
            presentationWindow.reset();
            contents = presented = stopping = false;
            return Command::None;
        }
        if (!sender) return Command::None;
        phase = Phase::Closing;
        deadline = now + responseTime;
        return Command::Close;
    }
    if (phase == Phase::Closing && now >= deadline) phase = Phase::Fenced;
    return Command::None;
}

bool InventoryWindow::opened(uint8_t id, bool playerInventory, Time now) {
    if (!playerInventory || phase != Phase::Opening) return false;
    window = id;
    presentationWindow = id;
    openedAt = now;
    phase = Phase::Opened;
    if (now >= deadline) stopping = true;
    return true;
}

void InventoryWindow::content() {
    if (phase != Phase::Opened) return;
    contents = true;
}

bool InventoryWindow::present(uint8_t id) {
    if (presentationWindow != id) return false;
    presentationWindow.reset();
    presented = true;
    return true;
}

void InventoryWindow::closed(uint8_t id) {
    if (window != id) return;
    window.reset();
    if (phase == Phase::Closing || id == 0) {
        phase = Phase::Idle;
        stopping = contents = presented = false;
    } else {
        phase = Phase::Fenced;
    }
}

void InventoryWindow::stop() {
    if (phase != Phase::Idle) stopping = true;
}

void InventoryWindow::openNotSent() {
    assert(phase == Phase::Opening && !window);
    phase = Phase::Idle;
    stopping = false;
}

uint8_t InventoryWindow::id() const {
    assert(window);
    return *window;
}

}
