#include "PlayerActionPort.h"
#include "PlayerEnvironment.h"
#include "ActorComponents.h"
#include <cassert>
#include <cmath>

namespace infinite::game {

PlayerActionPort::Result PlayerActionPort::interactEntity(const Context& context, const Request& request) {
    using State = PlayerActions::State;
    assert(request.entity);
    if (!environment.ready(PlayerEnvironment::Kind::Spatial)) return {State::Rejected, "player_action_entity_unavailable"};
    const std::optional<Mode> current = mode(context.player);
    if (!current) return {State::Rejected, "player_action_mode_unavailable"};
    void* target = context.player;
    if (*request.entity != 0) {
        if (!actorMap::isRemoteKey(*request.entity)) return {State::Rejected, "player_action_target_unavailable"};
        void* currentDimension = reinterpret_cast<void*(*)(void*)>(dimension)(context.player);
        if (!currentDimension) return {State::Rejected, "player_action_target_unavailable"};
        target = environment.remoteActor(context.player, currentDimension, *request.entity);
    }
    if (!target) return {State::Rejected, "player_action_target_unavailable"};
    const std::optional<PlayerEnvironment::Location> location = environment.actorLocation(target);
    const std::optional<PlayerEnvironment::Location> origin = environment.actorLocation(context.player);
    if (!location || !origin) return {State::Rejected, "player_action_target_unavailable"};
    const float distance = std::hypot(location->point.x - origin->point.x, location->point.y - origin->point.y,
        location->point.z - origin->point.z);
    if (distance > reinterpret_cast<float(*)(void*)>(reach)(context.player))
        return {State::Rejected, "player_action_out_of_reach"};
    const Vec3 point{request.click[0], request.click[1], request.click[2]};
    return entityAction(context, *current, request.kind, target, point);
}

PlayerActionPort::Result PlayerActionPort::entityAction(const Context& context, const Mode& mode,
    Kind kind, void* target, const Vec3& point) {
    using State = PlayerActions::State;
    std::optional<PlayerEnvironment::Location> attackLocation;
    if (kind == Kind::Attack && attackSubmitted) attackLocation = environment.actorLocation(target);
    bool accepted;
    if (kind == Kind::Attack) {
        using Health = int32_t(*)(const void*);
        const Health getHealth = reinterpret_cast<Health>(health);
        if (getHealth(context.player) <= 0 || (target != context.player && getHealth(target) <= 0))
            return {State::Rejected, "player_action_target_unavailable"};
        const uintptr_t entry = mode.survival ? survivalAttack : attack;
        const DirectAttackScope scope;
        accepted = reinterpret_cast<bool(*)(void*, const void*)>(entry)(mode.value, target);
    } else {
        const uintptr_t entry = mode.survival ? survivalInteract : entityInteract;
        accepted = reinterpret_cast<bool(*)(void*, const void*, const Vec3*)>(entry)(mode.value, target, &point);
    }
    if (accepted) {
        if (attackLocation) attackSubmitted({attackLocation->point.x, attackLocation->point.y, attackLocation->point.z});
        return {State::Submitted};
    }
    return {State::Uncertain, "player_action_result_unconfirmed"};
}

}
