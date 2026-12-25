#include "PlayerActionPort.h"
#include "ActorComponents.h"
#include <cmath>

namespace infinite::game {
namespace {

using Getter = void*(*)(void*);
using State = PlayerActions::State;
using Angles = PlayerActions::Angles;

// These carriers mirror the game's indirect result ABI. The game supplies the
// destructor for each owned result.
struct Shared {
    void* object;
    void* control;
    ~Shared() noexcept {}
};

struct LevelHandle {
    const uint8_t* alive;
    void* control;
    void* owner;
    ~LevelHandle() noexcept {}
};

static_assert(sizeof(Shared) == 16 && sizeof(LevelHandle) == 24);

struct Release {
    void* value;
    uintptr_t address;
    ~Release() { reinterpret_cast<void(*)(void*)>(address)(value); }
};

bool sameView(Angles left, Angles right) {
    constexpr float tolerance = 0.05f;
    return std::fabs(left.pitch - right.pitch) <= tolerance &&
        std::fabs(std::remainder(left.yaw - right.yaw, 360.0f)) <= tolerance;
}

}

void PlayerActionPort::installLook(Signatures& signatures) {
    turn.rotation = signatures.resolve("NavigationLook_current");
    turn.setRotation = signatures.resolve("NavigationLook_rotation");
    turn.head = signatures.resolve("NavigationLook_head");
    turn.body = signatures.resolve("NavigationLook_body");
    turn.levelTable = signatures.resolve("NavigationLook_levelTable");
    turn.minecraftTable = signatures.resolve("NavigationLook_minecraftTable");
    turn.levelHandle = signatures.resolve("NavigationLook_levelHandle");
    turn.registryCopy = signatures.resolve("NavigationLook_registryCopy");
    turn.registryGetter = signatures.resolve("NavigationLook_registryGetter");
    turn.dispatcherCopy = signatures.resolve("NavigationLook_dispatcherCopy");
    turn.sharedDestroy = signatures.resolve("NavigationLook_sharedDestroy");
    turn.applyDelta = signatures.resolve("NavigationLook_applyDelta");
    const uintptr_t actorLevel = signatures.resolve("Actor_getLevel");
    const uintptr_t tail = signatures.resolve("NavigationLook_rotationTail");
    const uintptr_t component = signatures.resolve("NavigationLook_bodyComponent");
    const uintptr_t queue = signatures.resolve("NavigationLook_queueDeltaWitness");
    const Image& image = signatures.image();
    constexpr size_t rotationTail = 16, bodyComponent = 16, queueCall = 92, registryCopySlot = 2;
    if (image.branch(turn.setRotation + rotationTail, false) != tail ||
        image.branch(turn.body + bodyComponent) != component ||
        image.branch(turn.applyDelta + queueCall) != queue ||
        image.pointer(turn.levelTable + abi::NavigationLook_levelHandleSlot * sizeof(uintptr_t)) != turn.levelHandle ||
        image.pointer(turn.minecraftTable + registryCopySlot * sizeof(uintptr_t)) != turn.registryCopy)
        throw Error("game_signature", "观察方向的游戏调用关系已变化");
    turn.actorLevel = actorLevel;
}

PlayerActionPort::Angles PlayerActionPort::view(void* player) const {
    const float* values = reinterpret_cast<const float*(*)(const void*)>(turn.rotation)(player);
    return {values[0], values[1]};
}

bool PlayerActionPort::look(const Context& context, Angles requested) const {
    if (!hasActorComponent(context.player, abi::NavigationLook_headHash) ||
        !hasActorComponent(context.player, abi::NavigationLook_bodyHash)) return false;
    void* currentLevel = reinterpret_cast<Getter>(turn.actorLevel)(context.player);
    if (!currentLevel || field<uintptr_t>(currentLevel, 0) != turn.levelTable) return false;
    const void* owner = field<const void*>(currentLevel, abi::NavigationLook_registryOwnerOffset);
    if (!owner || field<uintptr_t>(owner, 0) != turn.minecraftTable) return false;
    const Angles previous = view(context.player);
    if (!std::isfinite(previous.pitch) || !std::isfinite(previous.yaw)) return false;
    LevelHandle levelHandle = reinterpret_cast<LevelHandle(*)(void*)>(turn.levelHandle)(currentLevel);
    const Release releaseLevel{&levelHandle, turn.sharedDestroy};
    if (!levelHandle.alive || !*levelHandle.alive || !levelHandle.owner) return false;
    Shared dispatcher = reinterpret_cast<Shared(*)(void*)>(turn.dispatcherCopy)(levelHandle.owner);
    const Release releaseDispatcher{&dispatcher, turn.sharedDestroy};
    if (!dispatcher.object || !dispatcher.control) return false;
    Shared registry = reinterpret_cast<Shared(*)(void*)>(turn.registryGetter)(currentLevel);
    const Release releaseRegistry{&registry, turn.sharedDestroy};
    if (!registry.object || !registry.control || worlds.revision() != context.world) return false;
    const std::array<float, 2> desired{requested.pitch, std::remainder(requested.yaw, 360.0f)};
    reinterpret_cast<void(*)(void*, const float*)>(turn.setRotation)(context.player, desired.data());
    reinterpret_cast<void(*)(void*, float)>(turn.head)(context.player, desired[1]);
    reinterpret_cast<void(*)(void*, float)>(turn.body)(context.player, desired[1]);
    const std::array<float, 2> delta{previous.pitch - desired[0], desired[1] - previous.yaw};
    reinterpret_cast<void(*)(void*, const Shared*, const float*)>(turn.applyDelta)(dispatcher.object, &registry, delta.data());
    return worlds.revision() == context.world && sameView(view(context.player), requested);
}

PlayerActionPort::Result PlayerActionPort::rotate(const Context& context, const Request& request, Phase phase, unsigned elapsed) {
    const Angles current = view(context.player);
    if (phase == Phase::Before) {
        if (elapsed != 0) return {State::Active};
        if (sameView(current, request.angles)) return {State::Observed};
        if (!look(context, request.angles)) return {State::Uncertain, "player_action_view_unconfirmed"};
        if (!request.restoreView) return {State::Observed};
        frame.previousView = current;
        return {State::Active};
    }
    if (phase == Phase::After && elapsed + 1 < request.frames) return {State::Active};
    if (!sameView(current, request.angles)) return {State::Uncertain, "player_action_view_changed"};
    if (!look(context, *frame.previousView)) return {State::Uncertain, "player_action_view_unconfirmed"};
    if (phase == Phase::Cleanup) return {State::Cancelled, "player_action_cancelled"};
    return {State::Observed};
}

}
