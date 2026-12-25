#include "ChestPlan.h"
#include <algorithm>
#include <cassert>
#include <tuple>

namespace infinite::chest {
namespace {

struct Cell { Address address; Stock item; };

bool before(const Stock& first, const Stock& second) {
    if (first.count == 0 || second.count == 0) return first.count > second.count;
    const std::tuple left{first.id, first.numericId, first.aux, first.identity};
    const std::tuple right{second.id, second.numericId, second.aux, second.identity};
    if (left == right) return first.count > second.count;
    return left < right;
}

void relocate(Plan& plan, const Cell& source, const Cell& destination, uint16_t quantity,
    bool swap, std::optional<uint16_t> transit) {
    if (source.address.page == destination.address.page) {
        plan.moves.push_back({source.address, destination.address, quantity, swap});
        return;
    }
    if (!transit) {
        plan.error = "跨箱搬运需要一个空背包格";
        return;
    }
    const Address through{-1, *transit};
    plan.moves.push_back({source.address, through, quantity, false});
    plan.moves.push_back({through, destination.address, quantity, swap});
    if (swap) plan.moves.push_back({through, source.address, destination.item.count, false});
}

void sortCells(Plan& plan, std::vector<Cell>& cells, std::optional<uint16_t> transit) {
    for (size_t destination = 0; destination < cells.size(); ++destination) {
        Stock& target = cells[destination].item;
        if (!target.count || !target.stackable) continue;
        for (size_t source = cells.size(); source > destination + 1 && target.count < target.limit;) {
            Stock& item = cells[--source].item;
            if (!sameItem(target, item) || !item.stackable) continue;
            const uint16_t quantity = std::min<uint16_t>(item.count, target.limit - target.count);
            relocate(plan, cells[source], cells[destination], quantity, false, transit);
            target.count += quantity;
            item.count -= quantity;
            if (!item.count) item = {};
        }
    }
    for (size_t destination = 0; destination < cells.size(); ++destination) {
        const std::vector<Cell>::iterator first = cells.begin() + static_cast<ptrdiff_t>(destination);
        const std::vector<Cell>::iterator source = std::min_element(first, cells.end(), [](const Cell& a, const Cell& b) {
            return before(a.item, b.item);
        });
        if (source == first || source->item.count == 0) continue;
        const bool swap = first->item.count != 0;
        relocate(plan, *source, *first, source->item.count, swap, transit);
        std::swap(source->item, first->item);
    }
}

std::optional<uint16_t> emptySlot(const Slots& slots) {
    for (uint16_t index = 0; index < slots.size(); ++index) {
        if (slots[index].count == 0) return index;
    }
    return std::nullopt;
}

void assertSlots(const Slots& slots) {
    (void)slots;
    for (const Stock& item : slots) {
        (void)item;
        assert(item.count == 0 || (!item.id.empty() && item.limit != 0 && item.count <= item.limit));
    }
}

void assertInputs(const std::vector<Page>& pages, const Slots& backpack) {
    [[maybe_unused]] constexpr size_t playerSlots = 36, singleChest = 27, doubleChest = 54;
    assert(backpack.size() == playerSlots && !pages.empty());
    assertSlots(backpack);
    for (const Page& page : pages) {
        (void)page;
        assert(page.index >= 0 && (page.slots.size() == singleChest || page.slots.size() == doubleChest));
        assertSlots(page.slots);
    }
}

void collect(Plan& plan, Slots& backpack, const Page& page, uint16_t source, const Stock& selected,
    uint32_t quantity) {
    const Stock& item = page.slots[source];
    if (!sameItem(item, selected)) return;
    uint16_t available = item.count;
    for (bool empty : {false, true}) {
        for (uint16_t destination = 0; destination < backpack.size() && available && plan.quantity < quantity; ++destination) {
            Stock& target = backpack[destination];
            if ((target.count == 0) != empty) continue;
            if (!empty && (!sameItem(item, target) || !item.stackable || !target.stackable)) continue;
            uint16_t room = item.limit;
            if (!empty) room = target.limit - target.count;
            const uint16_t count = static_cast<uint16_t>(std::min<uint32_t>({room, available, quantity - plan.quantity}));
            if (!count) continue;
            plan.moves.push_back({{page.index, source}, {-1, destination}, count, false});
            if (empty) { target = item; target.count = 0; }
            target.count += count;
            available -= count;
            plan.quantity += count;
        }
    }
}

}

bool sameItem(const Stock& first, const Stock& second) {
    return first.count != 0 && second.count != 0 && first.numericId == second.numericId &&
        first.aux == second.aux && first.identity == second.identity;
}

Plan sort(const std::vector<Page>& pages, const Slots& backpack, bool crossChest) {
    assertInputs(pages, backpack);
    Plan plan;
    const std::optional<uint16_t> transit = emptySlot(backpack);
    std::vector<Cell> cells;
    for (const Page& page : pages) {
        for (uint16_t slot = 0; slot < page.slots.size(); ++slot) cells.push_back({{page.index, slot}, page.slots[slot]});
        if (crossChest) continue;
        sortCells(plan, cells, transit);
        cells.clear();
    }
    if (crossChest) sortCells(plan, cells, transit);
    if (!plan.error.empty()) plan.moves.clear();
    return plan;
}

Plan fetch(const std::vector<Page>& pages, const Slots& backpack, const Stock& selected, uint32_t quantity,
    std::optional<Address> source) {
    assertInputs(pages, backpack);
    assert(selected.count != 0 && quantity > 0);
    Plan plan;
    Slots destinations = backpack;
    for (const Page& page : pages) {
        for (uint16_t slot = 0; slot < page.slots.size() && plan.quantity < quantity; ++slot) {
            if (source && *source != Address{page.index, slot}) continue;
            collect(plan, destinations, page, slot, selected, quantity);
        }
    }
    if (plan.quantity != quantity) plan.error = "已确认的来源库存或背包空间不足";
    return plan;
}

}
