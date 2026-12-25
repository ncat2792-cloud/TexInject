#include "NativeHotbarSelection.h"
#include "EngineTypes.h"
#include "HookManager.h"
#include "Signatures.h"
#include "generated/Layout.h"
#include <cassert>
#include <dobby.h>

namespace infinite::game {
namespace {
using Transactions = InventoryTransactions;
NativeHotbarSelection* selection;
struct Frame {
    uint64_t world = 0;
    std::function<bool()> admitted;
    Transactions* transactions = nullptr;
};
thread_local Frame current;
uintptr_t hudTick(void* hud) { return selection->tick(hud); }
void hudChanged(void*, DobbyRegisterContext*) { selection->changed(); }
void hudSelected(void*, DobbyRegisterContext* context) {
    selection->manual(static_cast<int32_t>(context->general.regs.x1), static_cast<int32_t>(context->general.regs.x2));
}
}

NativeHotbarSelection::Targets NativeHotbarSelection::resolve(Signatures& signatures) {
    const Targets targets{
        signatures.resolve("HudScreenController_tick"),
        signatures.resolve("HudScreenController_constructor"),
        signatures.resolve("HudScreenController_destructor"),
        signatures.resolve("HudScreenController_selectSlot"),
        signatures.resolve("ClientInstanceScreenModel_selectHotbarSlot"),
        signatures.resolve("HudScreenController_vtableAddressPoint"),
        signatures.resolve("ClientInstanceScreenModel_vtableAddressPoint")};
    const Image& image = signatures.image();
    if (image.pointer(targets.hudTable) != targets.destroy ||
        image.pointer(targets.hudTable + abi::HotbarSelection_tickVirtualSlot * sizeof(uintptr_t)) != targets.tick ||
        image.instruction(targets.modelSelect + abi::HotbarSelection_modelClientOffset) != abi::HotbarSelection_modelClientLoad)
        throw Error("game_signature", "快捷栏界面所有权或选槽路径已变化");
    return targets;
}

void NativeHotbarSelection::install(Signatures& signatures, HookManager& hooks) {
    if (ready()) return;
    targets = resolve(signatures);
    selection = this;
    hooks.install(targets.tick, reinterpret_cast<void*>(hudTick), &original);
    hooks.instrument(targets.construct, reinterpret_cast<void*>(hudChanged));
    hooks.instrument(targets.destroy, reinterpret_cast<void*>(hudChanged));
    hooks.instrument(targets.hudSelect, reinterpret_cast<void*>(hudSelected));
    installed.store(true, std::memory_order_release);
}

void NativeHotbarSelection::changed() { sequence.fetch_add(1, std::memory_order_acq_rel); }

void NativeHotbarSelection::manual(int32_t slot, int32_t container) {
    changed();
    if (!current.transactions || !watching || container != 0 || slot < 0 || slot >= Transactions::Position::hotbarSlots) return;
    notice = Notice{current.world, userSequence(), frames, static_cast<uint8_t>(slot), true, Transactions::Clock::now()};
}

void NativeHotbarSelection::beginFrame(uint64_t world, const std::function<bool()>& admitted, Transactions& transactions, bool watch) {
    ++frames;
    current = {world, admitted, &transactions};
    watching = watch;
    if (!watch) {
        notice.reset();
        previous.reset();
    }
}

uintptr_t NativeHotbarSelection::tick(void* hud) {
    if (ready() && current.transactions && current.admitted()) dispatch(hud);
    return reinterpret_cast<uintptr_t(*)(void*)>(__atomic_load_n(&original, __ATOMIC_ACQUIRE))(hud);
}

void NativeHotbarSelection::dispatch(void* hud) {
    const Transactions::Time now = Transactions::Clock::now();
    current.transactions->tick(now, [&](const Transactions::Operation& operation, const Transactions::Submission& submit) {
        const Transactions::Select& requested = std::get<Transactions::Select>(operation);
        if (requested.userSequence != userSequence()) {
            submit.refuse("hotbar_selection_superseded");
            return;
        }
        void* model = field<void*>(hud, abi::HotbarSelection_modelOffset);
        if (field<uintptr_t>(hud, 0) != targets.hudTable || !model || field<uintptr_t>(model, 0) != targets.modelTable) {
            submit.refuse("hotbar_selection_unavailable");
            return;
        }
        if (!current.admitted() || !submit.beginSelection(now)) return;
        issued = Issued{submit.identity(), requested, current.world, frames};
        if (watching) notice = Notice{current.world, requested.userSequence, frames, requested.hotbarSlot, false, now};
        try {
            reinterpret_cast<void(*)(void*, int32_t, int32_t)>(targets.modelSelect)(model, requested.hotbarSlot, 0);
        } catch (const std::bad_alloc&) {
            current.transactions->interruptSelection(submit.identity());
        }
    }, Transactions::DispatchKind::Selection);
}

void NativeHotbarSelection::endFrame(uint64_t world, const std::function<uint8_t()>& selected, Transactions& transactions) {
    current = {};
    std::optional<uint8_t> actual;
    if (selected && (watching || (issued && issued->frame < frames))) {
        try { actual = selected(); }
        catch (const Error& error) {
            if (error.code != "inventory_unavailable") throw;
        }
    }
    reconcile(world, actual, transactions);
    if (watching) observeSelection(world, actual);
}

void NativeHotbarSelection::reconcile(uint64_t world, std::optional<uint8_t> actual, Transactions& transactions) {
    if (!issued) return;
    if (issued->world != world) {
        transactions.interruptSelection(issued->ticket);
        issued.reset();
        return;
    }
    if (issued->selection.userSequence != userSequence()) transactions.interruptSelection(issued->ticket);
    const std::optional<Transactions::Readback> expected = transactions.pendingReadback();
    if (!expected || expected->ticket != issued->ticket) {
        if (!actual) return;
        transactions.selectionObserved(issued->ticket, {*actual, userSequence()});
        issued.reset();
        return;
    }
    if (issued->frame == frames || !actual) return;
    const Transactions::Select observed{*actual, issued->selection.userSequence};
    transactions.reconcile(issued->ticket, observed, Transactions::Clock::now());
}

void NativeHotbarSelection::observeSelection(uint64_t world, std::optional<uint8_t> actual) {
    if (observedWorld != world || !actual) {
        observedWorld = world;
        previous.reset();
        notice.reset();
    }
    if (!actual) return;
    constexpr std::chrono::milliseconds noticeAge{250};
    if (notice && (notice->world != world || notice->sequence != userSequence() ||
        Transactions::Clock::now() - notice->at > noticeAge)) notice.reset();
    if (notice && notice->frame == frames) return;
    if (notice && *actual == notice->slot) {
        if (previous && *previous != *actual) selected(world, *previous, *actual, notice->manual);
        notice.reset();
    }
    previous = *actual;
}

}
