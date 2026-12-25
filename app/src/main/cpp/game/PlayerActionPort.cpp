#include "PlayerActionPort.h"
#include "ActorComponents.h"
#include "HookManager.h"
#include "PlayerEnvironment.h"
#include <cassert>
#include <cmath>

namespace infinite::game {
namespace {

using Kind = PlayerActions::Kind;
using State = PlayerActions::State;
using Result = PlayerActions::Result;
using Getter = void*(*)(void*);
using Borrow = const void*(*)(const void*);
using Predicate = bool(*)(const void*);
using VoidCall = void(*)(void*);
constexpr int jumpAction = 4;
constexpr uint16_t movementLock = 1U << 6;
constexpr uint32_t manualMovementFlags = 1U | (1U << 8);
constexpr uint8_t faceCount = 6;
constexpr size_t attackSlot = 16, interactSlot = 15, startBuildSlot = 6;
constexpr size_t hitOriginOffset = 0;
constexpr float inputTolerance = 0.025f;
enum class HitKind : int32_t { Block, Entity, Miss, MissWithLiquid };
using AttackImplMethod = bool(*)(void*, const void*, bool);

std::atomic<PlayerActionPort*> attackObserver{nullptr};
void* attackImplOriginal = nullptr;

bool virtualIs(const void* object, size_t slot, uintptr_t address) {
    return field<const uintptr_t*>(object, 0)[slot] == address;
}

void requireSlot(const Image& image, uintptr_t table, size_t slot, uintptr_t target) {
    if (image.pointer(table + slot * sizeof(uintptr_t)) != target)
        throw Error("game_signature", "玩家动作虚表槽不匹配");
}

}

thread_local unsigned PlayerActionPort::directAttackDepth = 0;

PlayerActionPort::DirectAttackScope::DirectAttackScope() { ++directAttackDepth; }

PlayerActionPort::DirectAttackScope::~DirectAttackScope() { --directAttackDepth; }

bool PlayerActionPort::ready(Kind kind) const {
    assert(kind < Kind::Count);
    return installed[static_cast<size_t>(kind)].load(std::memory_order_acquire);
}

bool PlayerActionPort::observationReady() const {
    return attackObserved.load(std::memory_order_acquire);
}

std::string PlayerActionPort::error(Kind kind) const {
    assert(kind < Kind::Count);
    std::lock_guard lock(installation);
    return errors[static_cast<size_t>(kind)];
}

void PlayerActionPort::installAttackObservation(Signatures& signatures, HookManager& hooks) {
    std::lock_guard lock(installation);
    if (!ready(Kind::Attack)) throw Error("player_action_unavailable", "原生攻击入口尚未解析");
    PlayerActionPort* owner = attackObserver.load(std::memory_order_acquire);
    if (owner && owner != this) throw Error("hook_conflict", "原生攻击观察器已有其他所有者");
    // GameMode_attackDispatch is an 8-byte tail-branch stub directly preceding GameMode::_attack;
    // hooking the shared 3-arg target avoids clobbering the adjacent prologue on ARM64.
    const Image& image = signatures.image();
    const uintptr_t attackImpl = image.branch(attack + 4, false);
    if (image.branch(survivalAttack + 0x20, false) != attackImpl)
        throw Error("game_signature", "原生攻击实现入口不匹配");
    hooks.install(attackImpl, reinterpret_cast<void*>(&PlayerActionPort::attackImplHook), &attackImplOriginal);
    attackObserver.store(this, std::memory_order_release);
    attackObserved.store(true, std::memory_order_release);
}

bool PlayerActionPort::attackImplHook(void* modeValue, const void* target, bool checkCooldown) {
    assert(attackImplOriginal);
    const auto original = reinterpret_cast<AttackImplMethod>(attackImplOriginal);
    const bool accepted = original(modeValue, target, checkCooldown);
    PlayerActionPort* observer = attackObserver.load(std::memory_order_acquire);
    if (accepted && observer) observer->observeAttack(modeValue, target);
    return accepted;
}

void PlayerActionPort::observeAttack(void* modeValue, const void* target) {
    if (directAttackDepth || !attackObserved.load(std::memory_order_acquire)) return;
    const uint64_t world = worlds.revision();
    if (!lastLocalPlayer || world != lastLocalWorld || !environment.ready(PlayerEnvironment::Kind::Spatial)) return;
    if (field<uint8_t>(lastLocalPlayer, abi::Actor_removedOffset)) return;
    const std::optional<Mode> current = mode(lastLocalPlayer);
    if (!current || current->value != modeValue) return;
    const std::optional<PlayerEnvironment::Location> location =
        environment.actorLocation(const_cast<void*>(target));
    if (!location) return;
    if (attackSubmitted) attackSubmitted({location->point.x, location->point.y, location->point.z});
}

void PlayerActionPort::install(Signatures& signatures) {
    std::lock_guard lock(installation);
    if (!freeCamera) {
        const uintptr_t state = signatures.resolve("ClientInstance_getFreeCameraState");
        const uintptr_t clientTable = signatures.resolve("ClientInstance_fishingAddressPoint");
        requireSlot(signatures.image(), clientTable, abi::ClientInstance_freeCameraStateVirtualSlot, state);
        freeCamera = state;
    }
    for (size_t index = 0; index < installed.size(); ++index) {
        if (installed[index] || !errors[index].empty()) continue;
        try {
            installKind(static_cast<Kind>(index), signatures);
            installed[index].store(true, std::memory_order_release);
        } catch (const Error& error) {
            if (error.code != "game_signature") throw;
            errors[index] = error.what();
        }
    }
}

void PlayerActionPort::installWorld(Signatures& signatures) {
    if (getMode) return;
    const uintptr_t getter = signatures.resolve("Player_getGameMode");
    baseTable = signatures.resolve("NavigationFood_gameModeTable");
    survivalTable = signatures.resolve("AutoBreed_survivalTable");
    level = signatures.resolve("Actor_getLevel");
    dimension = signatures.resolve("Actor_getDimension");
    hit = signatures.resolve("Level_getFishingHitResult");
    signatures.resolve("Level_getFishingHitResultLeafWitness");
    hitEntity = signatures.resolve("HitResult_getEntity");
    reach = signatures.resolve("ChestPager_pickRange");
    getMode = getter;
}

void PlayerActionPort::installKind(Kind kind, Signatures& signatures) {
    const Image& image = signatures.image();
    if (kind == Kind::Look) {
        installLook(signatures);
        return;
    }
    if (kind == Kind::Move) {
        signatures.resolve("NavigationMoveInput_componentWitness");
        setAxes = signatures.resolve("NavigationMoveInput_setAxes");
        setSneaking = signatures.resolve("NavigationMoveInput_setSneaking");
        return;
    }
    if (kind == Kind::Jump) {
        signatures.resolve("NavigationMoveInput_componentWitness");
        hasAction = signatures.resolve("MoveInput_hasAction");
        setAction = signatures.resolve("MoveInput_setAction");
        const uintptr_t jumpSystem = signatures.resolve("JumpInputSystem_update");
        const uintptr_t inputFlags = signatures.resolve("MoveInput_mapActionsToInputFlags");
        if (image.branch(jumpSystem + abi::NavigationJump_systemReadOffset) != hasAction ||
            image.branch(inputFlags + abi::NavigationJump_flagsReadOffset) != hasAction)
            throw Error("game_signature", "跳跃输入的游戏读取路径已变化");
        return;
    }
    installWorld(signatures);
    switch (kind) {
    case Kind::Mine:
        mineStart = signatures.resolve("NavigationMining_start");
        survivalMineStart = signatures.resolve("AutoFarmer_survivalStart");
        mineContinue = signatures.resolve("NavigationMining_advance");
        mineStop = signatures.resolve("NavigationMining_stop");
        mineMark = signatures.resolve("NavigationMining_markStarted");
        mineClear = signatures.resolve("NavigationMining_markStopped");
        destroyProgress = signatures.resolve("GameMode_getDestroyProgress");
        position = signatures.resolve("Actor_getPositionRef");
        requireSlot(image, survivalTable, abi::NavigationMining_startSlot, survivalMineStart);
        requireSlot(image, survivalTable, abi::NavigationMining_continueSlot, mineContinue);
        requireSlot(image, survivalTable, abi::NavigationMining_stopSlot, mineStop);
        break;
    case Kind::Place:
        placeStart = signatures.resolve("ScriptPlayerPlace_survivalStart");
        position = signatures.resolve("Actor_getPositionRef");
        requireSlot(image, survivalTable, startBuildSlot, placeStart);
        break;
    case Kind::Attack:
        health = signatures.resolve("Actor_getHealth");
        attack = signatures.resolve("GameMode_attackDispatch");
        survivalAttack = signatures.resolve("AutoBreed_survivalAttack");
        requireSlot(image, baseTable, attackSlot, attack);
        requireSlot(image, survivalTable, attackSlot, survivalAttack);
        break;
    case Kind::Interact:
        entityInteract = signatures.resolve("AutoBreed_interact");
        survivalInteract = signatures.resolve("AutoBreed_survivalInteract");
        requireSlot(image, baseTable, interactSlot, entityInteract);
        requireSlot(image, survivalTable, interactSlot, survivalInteract);
        break;
    case Kind::Use:
        canUse = signatures.resolve("ClientInstance_canUseItem");
        simulatedInput = signatures.resolve("ClientInstance_getSimulatedInput");
        setSimulatedInput = signatures.resolve("ClientInstance_setSimulatedInput");
        clearSimulatedInput = signatures.resolve("ClientInstance_clearSimulatedInput");
        liquidHit = signatures.resolve("Level_getFishingLiquidHitResult");
        signatures.resolve("Level_getFishingLiquidHitResultLeafWitness");
        useItem = signatures.resolve("AutoFishing_useItemDispatch");
        usingItem = signatures.resolve("NavigationFood_isUsing");
        releaseUse = signatures.resolve("NavigationFood_release");
        requireSlot(image, signatures.resolve("ClientInstance_fishingAddressPoint"), abi::ClientInstance_fishingCanUseVirtualSlot, canUse);
        requireSlot(image, signatures.resolve("ClientInstance_fishingAddressPoint"), abi::ClientInstance_fishingInputVirtualSlot, simulatedInput);
        requireSlot(image, signatures.resolve("ClientInstance_fishingAddressPoint"), abi::ClientInstance_fishingSetInputVirtualSlot, setSimulatedInput);
        requireSlot(image, signatures.resolve("ClientInstance_fishingAddressPoint"), abi::ClientInstance_fishingClearInputVirtualSlot, clearSimulatedInput);
        requireSlot(image, baseTable, abi::GameMode_fishingReleaseVirtualSlot, releaseUse);
        requireSlot(image, survivalTable, abi::GameMode_fishingReleaseVirtualSlot, releaseUse);
        break;
    case Kind::Look:
    case Kind::Move:
    case Kind::Jump:
    case Kind::Count:
        assert(false);
        break;
    }
}

void PlayerActionPort::before(void* game, PlayerActions& actions, bool admitted) {
    inputWorld = worlds.revision();
    inputPlayer = nullptr;
    if (admitted && clients.ready() && worlds.ready()) {
        void* client = clients.primary(game);
        inputPlayer = clients.player(client);
        lastLocalPlayer = inputPlayer;
        lastLocalWorld = inputWorld;
    } else if (!admitted) {
        lastLocalPlayer = nullptr;
        lastLocalWorld = 0;
    }
    const bool frozen = freezeInput && freezeInput();
    update(game, actions, admitted && !frozen, Phase::Before);
    if (frozen && inputPlayer) suppressInput();
}

void PlayerActionPort::after(void* game, PlayerActions& actions, bool admitted) {
    const bool frozen = suppressedAxes.has_value();
    rawInput = {};
    if (frozen && inputPlayer && worlds.revision() == inputWorld) {
        if (void* input = movementInput(inputPlayer)) {
            rawInput.strafe = field<float>(input, abi::MovementInput_axesOffset);
            rawInput.advance = field<float>(input, abi::MovementInput_axesOffset + sizeof(float));
            rawInput.jump = hasAction && reinterpret_cast<bool(*)(const void*, int)>(hasAction)(input, jumpAction);
            rawInput.sneak = (field<uint32_t>(input, abi::MovementInput_requestsOffset) & 1U) != 0;
        }
    }
    update(game, actions, admitted && !frozen, Phase::After);
    restoreInput();
    inputPlayer = nullptr;
    inputWorld = 0;
}

bool PlayerActionPort::jumpPressed(void* player) const {
    if (!player || !hasAction) return false;
    void* input = movementInput(player);
    if (!input) return false;
    return reinterpret_cast<bool(*)(const void*, int)>(hasAction)(input, jumpAction);
}

void PlayerActionPort::suppressInput() {
    assert(!suppressedAxes.has_value());
    void* input = movementInput(inputPlayer);
    assert(input != nullptr && setAxes && setSneaking && hasAction && setAction);
    suppressedAxes = std::array<float, 2>{
        field<float>(input, abi::MovementInput_axesOffset),
        field<float>(input, abi::MovementInput_axesOffset + sizeof(float))};
    using SetAxes = void(*)(void*, float, float);
    reinterpret_cast<SetAxes>(setAxes)(input, 0, 0);
    using HasAction = bool(*)(const void*, int);
    using SetAction = void(*)(void*, int, bool);
    suppressedJump = reinterpret_cast<HasAction>(hasAction)(input, jumpAction);
    if (suppressedJump) reinterpret_cast<SetAction>(setAction)(input, jumpAction, false);
    suppressedSneak = (field<uint32_t>(input, abi::MovementInput_requestsOffset) & 1U) != 0;
    if (suppressedSneak) reinterpret_cast<void(*)(void*, bool)>(setSneaking)(input, false);
}

void PlayerActionPort::restoreInput() {
    if (!suppressedAxes) return;
    if (worlds.revision() != inputWorld) {
        suppressedAxes.reset();
        suppressedJump = false;
        suppressedSneak = false;
        return;
    }
    void* input = movementInput(inputPlayer);
    assert(input != nullptr && setAxes && setSneaking && setAction);
    using SetAxes = void(*)(void*, float, float);
    using SetAction = void(*)(void*, int, bool);
    reinterpret_cast<SetAxes>(setAxes)(input, (*suppressedAxes)[0], (*suppressedAxes)[1]);
    if (suppressedJump) reinterpret_cast<SetAction>(setAction)(input, jumpAction, true);
    if (suppressedSneak) reinterpret_cast<void(*)(void*, bool)>(setSneaking)(input, true);
    suppressedAxes.reset();
    suppressedJump = false;
    suppressedSneak = false;
}

void PlayerActionPort::update(void* game, PlayerActions& actions, bool admitted, Phase phase) {
    const uint64_t world = worlds.revision();
    if (frame.world != world) frame = Frame{.world = world};
    actions.update(phase, world, admitted, [&](const Request& request, Phase stage, unsigned elapsed) -> Result {
        if (!ready(request.kind) || !clients.ready() || !worlds.ready())
            return {State::Rejected, "player_action_unavailable"};
        void* client = clients.primary(game);
        void* player = clients.player(client);
        if (!player || field<uint8_t>(player, abi::Actor_removedOffset) || worlds.revision() != world)
            return {stage == Phase::Before && elapsed == 0 ? State::Rejected : State::Uncertain, "player_action_world_changed"};
        const uint32_t actor = field<uint32_t>(player, abi::Actor_entityOffset);
        const Context context{client, player, world, actor};
        if (stage == Phase::Before && elapsed == 0) frame = Frame{.world = world, .actor = actor};
        if (frame.actor != actor) return {State::Uncertain, "player_action_player_changed"};
        if (stage == Phase::Cleanup) return run(context, request, stage, elapsed);
        if (!gameplay(context)) {
            if (stage == Phase::Before && elapsed == 0) return {State::Rejected, "player_action_input_unavailable"};
            return run(context, request, Phase::Cleanup, elapsed);
        }
        const bool deferredPlacement = request.kind == Kind::Place && request.targeting == PlayerActions::Targeting::ExplicitBlock;
        if (stage == Phase::Before && !deferredPlacement && request.permit && !request.permit(player, client)) {
            if (elapsed == 0) return {State::Rejected, "player_action_admission_changed"};
            return run(context, request, Phase::Cleanup, elapsed);
        }
        return run(context, request, stage, elapsed);
    });
}

bool PlayerActionPort::gameplay(const Context& context) const {
    if (!observation.controlAllowed(context.client) ||
        !virtualIs(context.client, abi::ClientInstance_freeCameraStateVirtualSlot, freeCamera)) return false;
    const void* state = reinterpret_cast<Borrow>(freeCamera)(context.client);
    return field<uint32_t>(state, abi::ClientInstance_freeCameraModeOffset) == 0 && worlds.revision() == context.world;
}

PlayerActionPort::Result PlayerActionPort::run(const Context& context, const Request& request, Phase phase, unsigned elapsed) {
    if (request.targeting == PlayerActions::Targeting::ExplicitBlock && request.kind == Kind::Place) {
        if (phase == Phase::Cleanup) return {State::Cancelled, "player_action_cancelled"};
        if (!blockUse.ready()) return {State::Rejected, "player_action_block_use_unavailable"};
        if (phase == Phase::Before) return {State::Active};
        assert(elapsed == 0);
        if (!inReach(context, request)) return {State::Rejected, "player_action_out_of_reach"};
        return blockUse.place(context.player, context.client, request, [&] {
            return worlds.revision() == context.world && gameplay(context) &&
                (!request.permit || request.permit(context.player, context.client));
        });
    }
    switch (request.kind) {
    case Kind::Look: return rotate(context, request, phase, elapsed);
    case Kind::Move: return move(context, request, phase, elapsed);
    case Kind::Jump: return jump(context, phase, elapsed);
    case Kind::Mine: return mine(context, request, phase, elapsed);
    case Kind::Use: return use(context, request, phase, elapsed);
    case Kind::Place:
    case Kind::Attack:
    case Kind::Interact:
        assert(phase == Phase::Before && elapsed == 0);
        if (request.targeting == PlayerActions::Targeting::ExplicitEntity) return interactEntity(context, request);
        return interact(context, request);
    case Kind::Count: break;
    }
    assert(false);
    std::abort();
}

void* PlayerActionPort::movementInput(void* player) const {
    const std::optional<ActorComponent> component = actorComponent(player, abi::ActorComponent_movementInputHash);
    if (!component) return nullptr;
    return const_cast<void*>(actorComponentData(*component, abi::MovementInput_recordBytes));
}

PlayerActionPort::Result PlayerActionPort::move(const Context& context, const Request& request, Phase phase, unsigned elapsed) {
    void* input = movementInput(context.player);
    if (!input) return {State::Rejected, "player_action_input_unavailable"};
    const float strafe = field<float>(input, abi::MovementInput_axesOffset);
    const float forward = field<float>(input, abi::MovementInput_axesOffset + sizeof(float));
    using SetAxes = void(*)(void*, float, float);
    if (phase != Phase::Before) {
        if (frame.previousAxes && strafe == request.strafe && forward == request.forward) {
            const std::array<float, 2>& axes = *frame.previousAxes;
            reinterpret_cast<SetAxes>(setAxes)(input, axes[0], axes[1]);
        }
        frame.previousAxes.reset();
        if (phase == Phase::Cleanup) return {State::Cancelled, "player_action_cancelled"};
        if (elapsed + 1 == request.frames) return {State::Applied};
        return {State::Active};
    }
    const uint16_t locks = field<uint16_t>(input, abi::MovementInput_lockOffset);
    const uint32_t requests = field<uint32_t>(input, abi::MovementInput_requestsOffset);
    if ((locks & movementLock) || (requests & manualMovementFlags) || std::hypot(strafe, forward) > inputTolerance)
        return {State::Rejected, "player_action_manual_movement"};
    frame.previousAxes = std::array<float, 2>{strafe, forward};
    reinterpret_cast<SetAxes>(setAxes)(input, request.strafe, request.forward);
    return {State::Active};
}

PlayerActionPort::Result PlayerActionPort::jump(const Context& context, Phase phase, unsigned elapsed) {
    void* input = movementInput(context.player);
    if (!input) return {State::Rejected, "player_action_input_unavailable"};
    using HasAction = bool(*)(const void*, int);
    using SetAction = void(*)(void*, int, bool);
    const bool pressed = reinterpret_cast<HasAction>(hasAction)(input, jumpAction);
    if (phase == Phase::Before) {
        assert(elapsed == 0);
        (void)elapsed;
        if (pressed || !hasActorComponent(context.player, abi::PlayerEnvironment_groundHash))
            return {State::Rejected, "player_action_jump_unavailable"};
        reinterpret_cast<SetAction>(setAction)(input, jumpAction, true);
        frame.jump = true;
        return {State::Active};
    }
    if (frame.jump && pressed) reinterpret_cast<SetAction>(setAction)(input, jumpAction, false);
    frame.jump = false;
    if (phase == Phase::Cleanup) return {State::Cancelled, "player_action_cancelled"};
    if (!hasActorComponent(context.player, abi::PlayerEnvironment_groundHash)) return {State::Observed};
    return {State::Uncertain, "player_action_jump_unconfirmed"};
}

std::optional<PlayerActionPort::Mode> PlayerActionPort::mode(void* player) const {
    void* value = reinterpret_cast<Getter>(getMode)(player);
    if (!value || field<void*>(value, abi::NavigationMining_modeActorOffset) != player) return {};
    const uintptr_t table = field<uintptr_t>(value, 0);
    if (table != baseTable && table != survivalTable) return {};
    return Mode{value, table == survivalTable};
}

std::optional<PlayerActionPort::Aim> PlayerActionPort::aim(const Context& context) const {
    const void* liveLevel = reinterpret_cast<Borrow>(level)(context.player);
    if (!liveLevel || !virtualIs(liveLevel, abi::Level_getFishingHitResultVirtualSlot, hit)) return {};
    const void* result = reinterpret_cast<Borrow>(hit)(liveLevel);
    const HitKind type = field<HitKind>(result, abi::Trajectory_hitTypeOffset);
    if (type != HitKind::Block && type != HitKind::Entity) return {};
    const Vec3 origin = field<Vec3>(result, hitOriginOffset);
    const Vec3 point = field<Vec3>(result, abi::Trajectory_hitPositionOffset);
    const float distance = std::hypot(point.x - origin.x, point.y - origin.y, point.z - origin.z);
    const float allowed = reinterpret_cast<float(*)(void*)>(reach)(context.player);
    if (!std::isfinite(distance) || !std::isfinite(allowed) || distance > allowed) return {};
    if (type == HitKind::Block) {
        const uint8_t face = field<uint8_t>(result, abi::Trajectory_hitFaceOffset);
        if (face >= faceCount) return {};
        const BlockPosition block = field<BlockPosition>(result, abi::Trajectory_hitBlockOffset);
        return Aim{Block{block.x, block.y, block.z, face}, nullptr, point};
    }
    const void* entity = reinterpret_cast<Borrow>(hitEntity)(result);
    if (!entity || entity == context.player || field<uint8_t>(entity, abi::Actor_removedOffset) ||
        field<const void*>(entity, abi::Actor_registryOffset) != field<const void*>(context.player, abi::Actor_registryOffset) ||
        reinterpret_cast<Borrow>(dimension)(entity) != reinterpret_cast<Borrow>(dimension)(context.player)) return {};
    return Aim{{}, const_cast<void*>(entity), point};
}

PlayerActionPort::Result PlayerActionPort::interact(const Context& context, const Request& request) {
    const std::optional<Mode> current = mode(context.player);
    if (!current) return {State::Rejected, "player_action_mode_unavailable"};
    const std::optional<Aim> target = aim(context);
    if (!target) return {State::Rejected, "player_action_target_unavailable"};
    if (request.kind == Kind::Place) {
        if (!current->survival || !target->block || (request.block && *request.block != *target->block))
            return {State::Rejected, "player_action_target_changed"};
        const Block& block = *target->block;
        const BlockPosition support{block.x, block.y, block.z};
        reinterpret_cast<void(*)(void*, const BlockPosition&, uint8_t)>(placeStart)(current->value, support, block.face);
        return {State::Submitted};
    }
    if (!target->entity || (request.entity && *request.entity != field<uint32_t>(target->entity, abi::Actor_entityOffset)))
        return {State::Rejected, "player_action_target_changed"};
    return entityAction(context, *current, request.kind, target->entity, target->point);
}

PlayerActionPort::Result PlayerActionPort::mine(const Context& context, const Request& request, Phase phase, unsigned elapsed) {
    if (request.targeting == PlayerActions::Targeting::ExplicitBlock) {
        if (phase == Phase::Cleanup) return {State::Cancelled, "player_action_cancelled"};
        assert(phase == Phase::Before && elapsed == 0);
        return harvest(context, request);
    }
    if (phase == Phase::After && elapsed + 1 < request.frames) return {State::Active};
    const std::optional<Mode> current = mode(context.player);
    if (!current) return {State::Rejected, "player_action_mode_unavailable"};
    const bool mining = field<uint8_t>(context.player, abi::NavigationMining_playerFlagOffset);
    const BlockPosition liveBlock = field<BlockPosition>(current->value, abi::NavigationMining_modeTargetOffset);
    using Progress = float(*)(void*);
    const Progress progress = reinterpret_cast<Progress>(destroyProgress);
    const float currentProgress = progress(current->value);
    const bool owned = mining && frame.mine && liveBlock.x == frame.mine->x && liveBlock.y == frame.mine->y &&
        liveBlock.z == frame.mine->z && currentProgress >= frame.mineProgress;
    if (phase != Phase::Before) {
        if (owned) {
            reinterpret_cast<VoidCall>(mineClear)(context.player);
            reinterpret_cast<void(*)(void*, const BlockPosition*)>(mineStop)(current->value, &liveBlock);
        }
        return {State::Uncertain, "player_action_mining_interrupted"};
    }
    const std::optional<Aim> target = aim(context);
    const bool matchesTarget = target && target->block && (!request.block || *request.block == *target->block) &&
        (!frame.mine || *frame.mine == *target->block);
    if (elapsed == 0 && (!matchesTarget || mining)) return {State::Rejected, "player_action_mining_unavailable"};
    if (elapsed != 0 && (!matchesTarget || !owned)) return mine(context, request, Phase::Cleanup, elapsed);
    assert(target && target->block);
    const Block& block = *target->block;
    const BlockPosition positionToMine{block.x, block.y, block.z};
    bool destroyed = false;
    bool accepted;
    if (elapsed == 0) {
        const uintptr_t entry = current->survival ? survivalMineStart : mineStart;
        accepted = reinterpret_cast<bool(*)(void*, const BlockPosition*, uint8_t, bool*)>(entry)(
            current->value, &positionToMine, block.face, &destroyed);
        if (worlds.revision() != context.world) return {State::Uncertain, "player_action_world_changed"};
        if (accepted) reinterpret_cast<VoidCall>(mineMark)(context.player);
        frame.mine = block;
    } else {
        const Vec3* origin = reinterpret_cast<const Vec3*(*)(const void*)>(position)(context.player);
        accepted = reinterpret_cast<bool(*)(void*, const BlockPosition*, uint8_t, const Vec3*, bool*)>(mineContinue)(
            current->value, &positionToMine, block.face, origin, &destroyed);
    }
    if (worlds.revision() != context.world) return {State::Uncertain, "player_action_world_changed"};
    if (destroyed) {
        reinterpret_cast<VoidCall>(mineClear)(context.player);
        reinterpret_cast<void(*)(void*, const BlockPosition*)>(mineStop)(current->value, &positionToMine);
        return {State::Submitted};
    }
    if (!accepted && elapsed == 0) return {State::Uncertain, "player_action_mining_unconfirmed"};
    frame.mineProgress = progress(current->value);
    return {State::Active};
}

PlayerActionPort::Result PlayerActionPort::use(const Context& context, const Request& request, Phase phase, unsigned elapsed) {
    if (phase != Phase::Before) {
        if (phase == Phase::After && elapsed + 1 < request.frames) return {State::Active};
        const std::optional<Mode> current = mode(context.player);
        if (current && frame.use && reinterpret_cast<Predicate>(usingItem)(context.player))
            reinterpret_cast<VoidCall>(releaseUse)(current->value);
        if (phase == Phase::Cleanup) return {State::Uncertain, "player_action_use_interrupted"};
        return {State::Submitted};
    }
    if (elapsed != 0) return {State::Active};
    const void* liveLevel = reinterpret_cast<Borrow>(level)(context.player);
    if (!mode(context.player) || !liveLevel ||
        !virtualIs(liveLevel, abi::Level_getFishingHitResultVirtualSlot, hit) ||
        !virtualIs(liveLevel, abi::Level_getFishingLiquidHitResultVirtualSlot, liquidHit) ||
        !reinterpret_cast<Predicate>(canUse)(context.client) ||
        reinterpret_cast<Predicate>(usingItem)(context.player) ||
        reinterpret_cast<Getter>(simulatedInput)(context.client))
        return {State::Rejected, "player_action_use_unavailable"};
    if (request.block) {
        const std::optional<Aim> target = aim(context);
        if (!target || !target->block || *request.block != *target->block)
            return {State::Rejected, "player_action_target_changed"};
    }
    reinterpret_cast<void(*)(void*, uint32_t)>(setSimulatedInput)(context.client, abi::AutoFishing_simulatedUseFlags);
    void* input = reinterpret_cast<Getter>(simulatedInput)(context.client);
    if (!input) return {State::Rejected, "player_action_input_unavailable"};
    {
        struct ClearInput {
            const WorldSession& worlds;
            uint64_t world;
            void* client;
            void* input;
            uintptr_t getter, clear;
            ~ClearInput() {
                if (worlds.revision() == world && reinterpret_cast<Getter>(getter)(client) == input)
                    reinterpret_cast<VoidCall>(clear)(client);
            }
        } clear{worlds, context.world, context.client, input, simulatedInput, clearSimulatedInput};
        reinterpret_cast<void(*)(void*, void*, const void*, const void*)>(useItem)(context.client, input,
            reinterpret_cast<Borrow>(hit)(liveLevel), reinterpret_cast<Borrow>(liquidHit)(liveLevel));
    }
    if (worlds.revision() != context.world) return {State::Uncertain, "player_action_world_changed"};
    frame.use = reinterpret_cast<Predicate>(usingItem)(context.player);
    if (!frame.use) return {State::Submitted};
    return {State::Active};
}

}
