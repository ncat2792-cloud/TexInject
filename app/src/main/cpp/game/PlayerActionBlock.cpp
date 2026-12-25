#include "PlayerActionPort.h"
#include "generated/Layout.h"
#include <cassert>
#include <cmath>

namespace infinite::game {

bool PlayerActionPort::inReach(const Context& context, const Request& request) const {
    assert(request.block);
    const Vec3 origin = *reinterpret_cast<const Vec3*(*)(const void*)>(position)(context.player);
    const Block& block = *request.block;
    const float x = block.x + request.click[0] - origin.x;
    const float y = block.y + request.click[1] - origin.y;
    const float z = block.z + request.click[2] - origin.z;
    const float range = reinterpret_cast<float(*)(void*)>(reach)(context.player);
    return std::hypot(x, y, z) <= range;
}

PlayerActionPort::Result PlayerActionPort::harvest(const Context& context, const Request& request) {
    using State = PlayerActions::State;
    assert(request.block);
    const std::optional<Mode> current = mode(context.player);
    if (!current || !inReach(context, request)) return {State::Rejected, "player_action_mining_unavailable"};
    if (field<uint8_t>(context.player, abi::NavigationMining_playerFlagOffset))
        return {State::Rejected, "player_action_manual_mining"};
    const Block& block = *request.block;
    const BlockPosition target{block.x, block.y, block.z};
    bool destroyed = false;
    const uintptr_t entry = current->survival ? survivalMineStart : mineStart;
    reinterpret_cast<bool(*)(void*, const BlockPosition*, uint8_t, bool*)>(entry)(
        current->value, &target, block.face, &destroyed);
    if (worlds.revision() != context.world) return {State::Uncertain, "player_action_world_changed"};
    reinterpret_cast<void(*)(void*)>(mineClear)(context.player);
    reinterpret_cast<void(*)(void*, const BlockPosition*)>(mineStop)(current->value, &target);
    return {State::Submitted};
}

}
