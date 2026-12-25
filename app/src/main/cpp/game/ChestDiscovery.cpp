#include "BlockEntities.h"
#include "NativeTag.h"
#include <cassert>
#include <cmath>

namespace infinite::game {

std::optional<chest::Pair> BlockEntities::chestPair(void* source, chest::Position position) const {
    assert(ready());
    const void* actor = reinterpret_cast<const void*(*)(void*, const void*)>(lookup)(source, position.data());
    if (!actor || field<uintptr_t>(actor, 0) != chestTable ||
        field<chest::Position>(actor, abi::BlockEntity_position) != position) return {};
    alignas(8) std::array<unsigned char, abi::BlockEntity_tagBytes> bytes{};
    reinterpret_cast<void(*)(void*)>(construct)(bytes.data());
    const std::unique_ptr<void, void(*)(void*)> retire(bytes.data(), reinterpret_cast<void(*)(void*)>(destroy));
    const uint8_t context = 1;
    if (!reinterpret_cast<bool(*)(const void*, void*, const uint8_t*)>(chestSave)(actor, bytes.data(), &context)) return {};
    const NativeTag root{bytes.data(), tags};
    if (root.member("id").text() != "Chest") return {};
    const std::optional<int64_t> unpair = root.member("forceunpair").integer();
    if (unpair && *unpair != 0) return {};
    const NativeTag x = root.member("pairx"), z = root.member("pairz"), lead = root.member("pairlead");
    if (!x.value && !z.value && !lead.value) return chest::Pair{false, {}};
    const std::optional<int64_t> px = x.integer(), pz = z.integer(), pl = lead.integer();
    if (!px || !pz || !pl || (*pl != 0 && *pl != 1) || *px < INT32_MIN || *px > INT32_MAX ||
        *pz < INT32_MIN || *pz > INT32_MAX || std::abs(*px - position[0]) + std::abs(*pz - position[2]) != 1) return {};
    return chest::Pair{*pl != 0, chest::Position{static_cast<int32_t>(*px), position[1], static_cast<int32_t>(*pz)}};
}

}
