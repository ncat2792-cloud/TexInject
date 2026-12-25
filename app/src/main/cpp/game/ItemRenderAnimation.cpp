#include "ItemRenderAnimation.h"
#include "ActorComponents.h"
#include "HookManager.h"
#include "Signatures.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstring>
#include <numbers>
#include <unordered_map>

namespace infinite::game {
namespace {

std::atomic<ItemRenderAnimation*> owner{nullptr};
thread_local bool inFirstPerson = false;
thread_local bool suppressVanillaSwing = false;

struct DroppedScope {
    bool valid = false;
    const void* actor = nullptr;
    bool onGround = false;
    bool isBlock = false;
    double ageSeconds = 0.0;
    double phaseOffset = 0.0;
    double settleProgress = 1.0;
    std::array<double, 3> airAngles{};
};
thread_local DroppedScope droppedScope{};

struct DroppedActorLanding {
    bool hasPos = false;
    float lastY = 0.0f;
    bool wasOnGround = false;
    std::array<double, 3> airAngles{};
    ItemRenderAnimation::Clock::time_point steadySince{};
    ItemRenderAnimation::Clock::time_point landedAt{};
    ItemRenderAnimation::Clock::time_point seenAt{};
};
thread_local uint64_t localDroppedEpoch = 0;
thread_local std::unordered_map<const void*, DroppedActorLanding> droppedActors;

struct RenderHandState {
    bool hasAngles = false;
    float prevYaw = 0.0f;
    float prevPitch = 0.0f;
    float swayYaw = 0.0f;
    float swayPitch = 0.0f;
    float prevSwing = 0.0f;
    ItemRenderAnimation::Clock::time_point lastTime{};
};
thread_local RenderHandState handState{};

// Verified 3.10.5 DroppedItemRenderer_render & getBob callsites.
constexpr ptrdiff_t droppedBlockCallOffset = 0x260;
constexpr ptrdiff_t droppedItemCallOffset = 0x558;
constexpr ptrdiff_t droppedBobCallOffset = 0x850;
constexpr ptrdiff_t droppedSpinCallOffset = 0x878;
constexpr ptrdiff_t droppedSpinScopeOffset = 0x884;
constexpr ptrdiff_t droppedBobFlatFlagOffset = 0x38;
constexpr ptrdiff_t droppedBobFlatCallOffset = 0x3c;
constexpr uint32_t expectedFlatFlagInsn = 0x52804001U; // mov w1, #0x200
constexpr uint32_t blockFlatPropertyBit = 0x200U;
constexpr size_t droppedBobOffsetField = 0x804;

// Verified 3.10.5 ItemInHandRenderer_render -> _applyFirstPersonTransform (+0x16c),
// Mob::getAttackAnim (+0x8c) and getItemUseDuration vtable slot (0x540).
constexpr ptrdiff_t handAnimCallOffset = 0x16c;
constexpr ptrdiff_t handAnimUseVtableLoadOffset = 0x5c;
constexpr uint32_t handAnimUseVtableInsn = 0xf942a108U; // ldr x8, [x8, #0x540]
constexpr size_t actorUseDurationVtableSlot = 0x540 / sizeof(uintptr_t);
constexpr ptrdiff_t handAnimAttackCallOffset = 0x8c;

constexpr float groundedFlatBobY = -0.105f;
constexpr float droppedSteadyEpsilon = 0.004f;
constexpr double droppedSteadySeconds = 0.11;
constexpr double droppedSettleSeconds = 0.15;
constexpr double minimumWalkStep = 0.012;
constexpr float walkingComfort = 0.85f;
constexpr float sprintingComfort = 1.3f;
constexpr float motionResponse = 0.08f;
constexpr float swayDecaySeconds = 0.085f;
constexpr float landDecaySeconds = 0.14f;
constexpr double attackDecaySeconds = 0.18;
constexpr double attackCutoff = 0.01;
constexpr size_t maxTrackedDroppedActors = 128;

double secondsSince(std::chrono::steady_clock::time_point now, std::chrono::steady_clock::time_point before) {
    return std::chrono::duration<double>(now - before).count();
}

float wrapPi(float angle) {
    constexpr float pi = static_cast<float>(std::numbers::pi);
    constexpr float twoPi = 2.0f * pi;
    float wrapped = std::fmod(angle, twoPi);
    if (wrapped > pi) wrapped -= twoPi;
    if (wrapped < -pi) wrapped += twoPi;
    return wrapped;
}

bool isDroppedGrounded(void* itemActor, uintptr_t actorPosition, DroppedActorLanding& tracked,
    ItemRenderAnimation::Clock::time_point now) {
    if (hasActorComponent(itemActor, abi::PlayerEnvironment_groundHash)) return true;
    if (!actorPosition) return false;
    using PositionRef = const float* (*)(void*);
    const float* pos = reinterpret_cast<PositionRef>(actorPosition)(itemActor);
    if (!pos || !std::isfinite(pos[1])) return false;
    if (!tracked.hasPos || std::fabs(pos[1] - tracked.lastY) > droppedSteadyEpsilon) {
        tracked.hasPos = true;
        tracked.lastY = pos[1];
        tracked.steadySince = now;
        return false;
    }
    return secondsSince(now, tracked.steadySince) >= droppedSteadySeconds;
}

double deterministicPhase(const void* itemActor) {
    const float bobOffset = field<float>(itemActor, droppedBobOffsetField);
    if (std::isfinite(bobOffset)) return static_cast<double>(bobOffset);
    uint64_t hash = reinterpret_cast<uintptr_t>(itemActor);
    hash = (hash ^ (hash >> 30)) * 0xbf58476d1ce4e5b9ULL;
    hash = (hash ^ (hash >> 27)) * 0x94d049bb133111ebULL;
    hash ^= (hash >> 31);
    return (static_cast<double>(hash & 0xffffU) / 65536.0) * 2.0 * std::numbers::pi;
}

} // namespace

void ItemRenderAnimation::install(Signatures& signatures, HookManager& hooks) {
    if (ready()) return;
    const uintptr_t dropped = signatures.resolve("DroppedItemRenderer_render");
    const uintptr_t hand = signatures.resolve("ItemInHandRenderer_render");
    const uintptr_t arm = signatures.resolve("ItemInHandRenderer_armRender");
    const uintptr_t scope = signatures.resolve("MatrixStack_scopeTop");
    worldMatrixStack = signatures.resolve("RenderContext_getWorldMatrixStack");
    matrixTop = signatures.resolve("MatrixStack_top");
    actorPosition = signatures.resolve("Actor_getPositionRef");

    const Image& image = signatures.image();
    if (image.branch(dropped + droppedBlockCallOffset) != scope ||
        image.branch(dropped + droppedItemCallOffset) != scope ||
        image.branch(dropped + droppedSpinScopeOffset) != scope) {
        throw Error("game_signature", "掉落物渲染矩阵调用点已变化");
    }
    const uintptr_t droppedBobTarget = image.branch(dropped + droppedBobCallOffset);
    const uintptr_t droppedSpinTarget = image.branch(dropped + droppedSpinCallOffset);
    const uintptr_t handAnimTarget = image.branch(hand + handAnimCallOffset);
    if (!droppedBobTarget || !droppedSpinTarget || !handAnimTarget) {
        throw Error("game_signature", "物品动作辅助入口已变化");
    }
    if (image.instruction(droppedBobTarget + droppedBobFlatFlagOffset) != expectedFlatFlagInsn) {
        throw Error("game_signature", "掉落物方块平面属性判断已变化");
    }
    blockFlatPropFn = image.branch(droppedBobTarget + droppedBobFlatCallOffset);
    if (!blockFlatPropFn) {
        throw Error("game_signature", "掉落物方块属性查询函数已变化");
    }
    if (image.instruction(handAnimTarget + handAnimUseVtableLoadOffset) != handAnimUseVtableInsn) {
        throw Error("game_signature", "第一人称物品使用状态虚表偏移已变化");
    }
    const uintptr_t attackAnimTarget = image.branch(handAnimTarget + handAnimAttackCallOffset);
    if (!attackAnimTarget) {
        throw Error("game_signature", "第一人称挥手进度函数已变化");
    }

    droppedBlockCaller = dropped + droppedBlockCallOffset + 4;
    droppedItemCaller = dropped + droppedItemCallOffset + 4;
    droppedSpinCaller = dropped + droppedSpinScopeOffset + 4;

    ItemRenderAnimation* expected = nullptr;
    if (!owner.compare_exchange_strong(expected, this, std::memory_order_acq_rel) && expected != this)
        throw Error("hook_conflict", "物品渲染矩阵 Hook 已有其他所有者");

    hooks.install(scope, reinterpret_cast<void*>(&ItemRenderAnimation::hookScopeTop), &originalScope);
    hooks.install(droppedBobTarget, reinterpret_cast<void*>(&ItemRenderAnimation::hookDroppedBob), &originalDroppedBob);
    hooks.install(droppedSpinTarget, reinterpret_cast<void*>(&ItemRenderAnimation::hookDroppedSpin), &originalDroppedSpin);
    hooks.install(attackAnimTarget, reinterpret_cast<void*>(&ItemRenderAnimation::hookAttackAnim), &originalAttackAnim);
    hooks.install(hand, reinterpret_cast<void*>(&ItemRenderAnimation::hookHandRender), &originalHand);
    hooks.install(handAnimTarget, reinterpret_cast<void*>(&ItemRenderAnimation::hookHandAnim), &originalHandAnim);
    hooks.install(arm, reinterpret_cast<void*>(&ItemRenderAnimation::hookArmRender), &originalArm);
    installTime = Clock::now();
    installed.store(true, std::memory_order_release);
}

void ItemRenderAnimation::fail(const Error& failure) {
    std::lock_guard lock(mutex);
    error = failure.what();
}

float ItemRenderAnimation::sampleSwing(void* actor) const {
    if (!actor || !ready()) return 0.0f;
    const AttackAnim native = reinterpret_cast<AttackAnim>(__atomic_load_n(&originalAttackAnim, __ATOMIC_ACQUIRE));
    if (!native) return 0.0f;
    const float value = native(actor, 1.0f);
    return std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) : 0.0f;
}

float ItemRenderAnimation::hookAttackAnim(void* actor, float frameAlpha) {
    if (suppressVanillaSwing) return 0.0f;
    ItemRenderAnimation* active = owner.load(std::memory_order_acquire);
    assert(active != nullptr);
    const AttackAnim native = reinterpret_cast<AttackAnim>(__atomic_load_n(&active->originalAttackAnim, __ATOMIC_ACQUIRE));
    return native(actor, frameAlpha);
}

float ItemRenderAnimation::hookDroppedBob(void* itemActor, const void* block, float age) {
    ItemRenderAnimation* active = owner.load(std::memory_order_acquire);
    assert(active != nullptr);
    const DroppedBob native = reinterpret_cast<DroppedBob>(__atomic_load_n(&active->originalDroppedBob, __ATOMIC_ACQUIRE));
    if (!active->droppedActive.load(std::memory_order_acquire) || !itemActor) {
        droppedScope.valid = false;
        return native(itemActor, block, age);
    }

    const uint64_t epoch = active->droppedResetEpoch.load(std::memory_order_acquire);
    if (localDroppedEpoch != epoch) {
        droppedActors.clear();
        localDroppedEpoch = epoch;
    }

    const Clock::time_point now = Clock::now();
    if (droppedActors.size() > maxTrackedDroppedActors) {
        std::erase_if(droppedActors, [now](const auto& item) {
            return secondsSince(now, item.second.seenAt) > 2.0;
        });
    }

    const double ageSeconds = std::isfinite(age) ? static_cast<double>(age) : 0.0;
    const double phase = deterministicPhase(itemActor);
    const bool flatBlock = block != nullptr &&
        (reinterpret_cast<BlockFlatProp>(active->blockFlatPropFn)(block, blockFlatPropertyBit) & 1U) != 0;
    const bool is3DBlock = block != nullptr && !flatBlock;

    DroppedActorLanding& tracked = droppedActors[itemActor];
    tracked.seenAt = now;
    const bool grounded = isDroppedGrounded(itemActor, active->actorPosition, tracked, now);

    double settleProgress = 0.0;
    if (!grounded) {
        tracked.wasOnGround = false;
        tracked.airAngles = droppedAirborneAngles(ageSeconds, phase,
            active->droppedSpin.load(std::memory_order_acquire),
            active->droppedTilt.load(std::memory_order_acquire));
    } else {
        if (!tracked.wasOnGround) {
            tracked.wasOnGround = true;
            tracked.landedAt = now;
        }
        const double landedElapsed = tracked.landedAt == Clock::time_point{} ?
            droppedSettleSeconds : secondsSince(now, tracked.landedAt);
        settleProgress = std::clamp(landedElapsed / droppedSettleSeconds, 0.0, 1.0);
    }

    droppedScope = {true, itemActor, grounded, is3DBlock, ageSeconds, phase, settleProgress, tracked.airAngles};
    if (!grounded) return 0.0f;
    const float inv = 1.0f - static_cast<float>(settleProgress);
    const float ease = 1.0f - inv * inv * inv;
    if (!is3DBlock) return groundedFlatBobY * ease;
    const float scale = static_cast<float>(active->droppedScale.load(std::memory_order_acquire)) / 100.0f;
    return (0.125f * (scale - 1.0f) + 0.015f) * ease;
}

float ItemRenderAnimation::hookDroppedSpin(void* itemActor, float age) {
    ItemRenderAnimation* active = owner.load(std::memory_order_acquire);
    assert(active != nullptr);
    if (active->droppedActive.load(std::memory_order_acquire)) return 0.0f;
    const DroppedSpin native = reinterpret_cast<DroppedSpin>(__atomic_load_n(&active->originalDroppedSpin, __ATOMIC_ACQUIRE));
    return native(itemActor, age);
}

void* ItemRenderAnimation::hookScopeTop(void* stack) {
    ItemRenderAnimation* active = owner.load(std::memory_order_acquire);
    assert(active != nullptr);
    const ScopeTop native = reinterpret_cast<ScopeTop>(__atomic_load_n(&active->originalScope, __ATOMIC_ACQUIRE));
    void* matrix = native(stack);
    const uintptr_t caller = reinterpret_cast<uintptr_t>(__builtin_return_address(0));
    active->transformDropped(matrix, caller);
    return matrix;
}

void ItemRenderAnimation::transformDropped(void* matrix, uintptr_t caller) {
    assert(matrix != nullptr);
    if (!droppedActive.load(std::memory_order_acquire)) return;
    const bool isStandard = caller == droppedSpinCaller;
    const bool isCustom = caller == droppedBlockCaller || caller == droppedItemCaller;
    if (!isStandard && !isCustom) return;

    const uint64_t epoch = droppedResetEpoch.load(std::memory_order_acquire);
    if (localDroppedEpoch != epoch) {
        droppedActors.clear();
        localDroppedEpoch = epoch;
    }

    const int scaleValue = droppedScale.load(std::memory_order_acquire);
    const int spinValue = droppedSpin.load(std::memory_order_acquire);
    const int tiltValue = droppedTilt.load(std::memory_order_acquire);
    const Clock::time_point now = Clock::now();
    Dropped3DState state{};

    if (isStandard && droppedScope.valid) {
        state.ageSeconds = droppedScope.ageSeconds;
        state.phaseOffset = droppedScope.phaseOffset;
        state.onGround = droppedScope.onGround;
        state.isBlock = droppedScope.isBlock;
        state.settleProgress = droppedScope.settleProgress;
        state.airYaw = droppedScope.airAngles[0];
        state.airPitch = droppedScope.airAngles[1];
        state.airRoll = droppedScope.airAngles[2];
        droppedScope.valid = false;
    } else {
        state.ageSeconds = secondsSince(now, installTime);
        state.onGround = true;
        state.isBlock = caller == droppedBlockCaller;
        state.settleProgress = 1.0;
    }

    RenderMatrix values{};
    std::memcpy(values.data(), matrix, sizeof(values));
    values = appendDropped3DTransform(values, state, scaleValue, spinValue, tiltValue);
    std::memcpy(matrix, values.data(), sizeof(values));
}

float ItemRenderAnimation::currentAttackPulse(Clock::time_point now) {
    const int64_t started = attackStartNanos.load(std::memory_order_acquire);
    if (started <= 0) return 0.0f;
    const int64_t elapsedNanos = std::chrono::duration_cast<std::chrono::nanoseconds>(
        now.time_since_epoch()).count() - started;
    if (elapsedNanos < 0) return 0.0f;
    const double elapsedSeconds = static_cast<double>(elapsedNanos) * 1e-9;
    const double pulse = std::exp(-elapsedSeconds / attackDecaySeconds);
    if (pulse < attackCutoff) {
        attackStartNanos.store(0, std::memory_order_release);
        return 0.0f;
    }
    return static_cast<float>(pulse);
}

void ItemRenderAnimation::updateLookSway(Clock::time_point now, float& outYaw, float& outPitch) {
    const double dt = handState.lastTime == Clock::time_point{} ? 0.016 :
        std::clamp(secondsSince(now, handState.lastTime), 0.0, 0.1);
    handState.lastTime = now;
    const float decay = std::exp(-static_cast<float>(dt) / swayDecaySeconds);
    handState.swayYaw *= decay;
    handState.swayPitch *= decay;
    if (readCameraForward) {
        const std::optional<std::array<float, 3>> forward = readCameraForward();
        if (forward) {
            const float yaw = std::atan2((*forward)[0], (*forward)[2]);
            const float pitch = std::asin(std::clamp((*forward)[1], -1.0f, 1.0f));
            if (handState.hasAngles) {
                const float dYaw = wrapPi(yaw - handState.prevYaw);
                const float dPitch = pitch - handState.prevPitch;
                handState.swayYaw = std::clamp(handState.swayYaw + dYaw * 0.55f, -0.45f, 0.45f);
                handState.swayPitch = std::clamp(handState.swayPitch + dPitch * 0.55f, -0.35f, 0.35f);
            }
            handState.prevYaw = yaw;
            handState.prevPitch = pitch;
            handState.hasAngles = true;
        }
    }
    outYaw = handState.swayYaw;
    outPitch = handState.swayPitch;
}

void ItemRenderAnimation::applyHandAnimation(void*, void* matrix, float realSwing, bool usingItem) {
    assert(matrix != nullptr);
    const Clock::time_point now = Clock::now();
    float swing = realSwing;
    const float fallbackPulse = currentAttackPulse(now);
    if (swing <= 0.0f && fallbackPulse > 0.0f) swing = fallbackPulse;

    float swayYaw = 0.0f;
    float swayPitch = 0.0f;
    updateLookSway(now, swayYaw, swayPitch);

    FirstPersonMotion state{};
    state.idleSeconds = secondsSince(now, installTime);
    state.walkPhase = static_cast<double>(walkPhase.load(std::memory_order_acquire));
    state.moveBlend = motion.load(std::memory_order_acquire);
    state.sprintBlend = sprintBlend.load(std::memory_order_acquire);
    state.landingDip = landingDip.load(std::memory_order_acquire);
    state.swing = std::clamp(swing, 0.0f, 1.0f);
    state.lookSwayYaw = swayYaw;
    state.lookSwayPitch = swayPitch;
    state.comboParity = comboCount.load(std::memory_order_acquire);
    state.usingItem = usingItem;

    RenderMatrix values{};
    std::memcpy(values.data(), matrix, sizeof(values));
    values = appendFirstPersonHandTransform(values, state,
        attackPercent.load(std::memory_order_acquire),
        swayDegrees.load(std::memory_order_acquire));
    std::memcpy(matrix, values.data(), sizeof(values));
}

bool ItemRenderAnimation::applyArmAnimation(void* context, void* actor, RenderMatrix& saved, void*& target) {
    if (!context || !firstActive.load(std::memory_order_acquire)) return false;
    void* stack = reinterpret_cast<MatrixStackGetter>(worldMatrixStack)(context);
    if (!stack) return false;
    void* matrix = reinterpret_cast<MatrixTopGetter>(matrixTop)(stack);
    if (!matrix) return false;
    std::memcpy(saved.data(), matrix, sizeof(saved));
    const float swing = sampleSwing(actor);
    applyHandAnimation(actor, matrix, swing, false);
    target = matrix;
    return true;
}

void ItemRenderAnimation::hookHandRender(void* self, void* context, void* actor, int flags) {
    ItemRenderAnimation* active = owner.load(std::memory_order_acquire);
    assert(active != nullptr);
    const HandRender native = reinterpret_cast<HandRender>(__atomic_load_n(&active->originalHand, __ATOMIC_ACQUIRE));
    if (inFirstPerson) {
        native(self, context, actor, flags);
        return;
    }
    inFirstPerson = true;
    std::array<int, 4> viewport{};
    const bool captured = active->beforeHandRender && active->beforeHandRender(viewport);
    native(self, context, actor, flags);
    if (captured && active->afterHandRender) active->afterHandRender(viewport);
    inFirstPerson = false;
}

void ItemRenderAnimation::hookHandAnim(void* self, void* context, void* actor, void* matrixScope,
    int flag4, int flag5, float frameAlpha) {
    ItemRenderAnimation* active = owner.load(std::memory_order_acquire);
    assert(active != nullptr);
    const HandAnim native = reinterpret_cast<HandAnim>(__atomic_load_n(&active->originalHandAnim, __ATOMIC_ACQUIRE));

    float realSwing = 0.0f;
    bool usingItem = false;
    if (actor) {
        const AttackAnim nativeAttack = reinterpret_cast<AttackAnim>(
            __atomic_load_n(&active->originalAttackAnim, __ATOMIC_ACQUIRE));
        const float rawSwing = nativeAttack(actor, frameAlpha);
        if (std::isfinite(rawSwing)) realSwing = std::clamp(rawSwing, 0.0f, 1.0f);
        const uintptr_t* vtable = field<const uintptr_t*>(actor, 0);
        if (vtable) {
            const int useDuration = reinterpret_cast<int (*)(void*)>(vtable[actorUseDurationVtableSlot])(actor);
            usingItem = useDuration > 0;
        }
    }

    const bool swingStarted = realSwing > 0.0f &&
        (handState.prevSwing <= 0.0f || realSwing < handState.prevSwing - 0.15f);
    handState.prevSwing = realSwing;
    if (swingStarted) {
        active->comboCount.fetch_add(1, std::memory_order_relaxed);
        if (active->onSwingStart) active->onSwingStart(actor);
    }

    const bool firstEnabled = active->firstActive.load(std::memory_order_acquire);
    const bool prevSuppress = suppressVanillaSwing;
    // Suppress vanilla's stiff swing so our silky hand curve owns non-using melee animation cleanly.
    suppressVanillaSwing = firstEnabled && !usingItem;
    native(self, context, actor, matrixScope, flag4, flag5, frameAlpha);
    suppressVanillaSwing = prevSuppress;

    if (!firstEnabled || !matrixScope) return;
    const ScopeTop nativeScope = reinterpret_cast<ScopeTop>(__atomic_load_n(&active->originalScope, __ATOMIC_ACQUIRE));
    void* matrix = nativeScope(matrixScope);
    if (matrix) active->applyHandAnimation(actor, matrix, realSwing, usingItem);
}

void ItemRenderAnimation::hookArmRender(void* self, void* context, void* actor) {
    ItemRenderAnimation* active = owner.load(std::memory_order_acquire);
    assert(active != nullptr);
    const ArmRender native = reinterpret_cast<ArmRender>(__atomic_load_n(&active->originalArm, __ATOMIC_ACQUIRE));
    if (inFirstPerson) {
        native(self, context, actor);
        return;
    }
    inFirstPerson = true;
    RenderMatrix saved{};
    void* target = nullptr;
    const bool applied = active->applyArmAnimation(context, actor, saved, target);
    native(self, context, actor);
    if (applied) std::memcpy(target, saved.data(), sizeof(saved));
    inFirstPerson = false;
}

void ItemRenderAnimation::observe(uint64_t world, double x, double z, bool grounded, bool sprinting,
    Clock::time_point now) {
    if (!firstActive.load(std::memory_order_acquire)) return;
    std::lock_guard lock(mutex);
    if (revision != world) {
        revision = world;
        hasPosition = false;
        wasGrounded = true;
        walkPhase.store(0, std::memory_order_release);
        motion.store(0, std::memory_order_release);
        sprintBlend.store(0, std::memory_order_release);
        landingDip.store(0, std::memory_order_release);
        attackStartNanos.store(0, std::memory_order_release);
    }
    if (!hasPosition) {
        hasPosition = true;
        wasGrounded = grounded;
        lastX = x;
        lastZ = z;
        updated = now;
        return;
    }
    const double seconds = secondsSince(now, updated);
    if (seconds <= 0) return;
    const double distance = std::hypot(x - lastX, z - lastZ);
    const bool moving = grounded && distance >= minimumWalkStep;
    const float target = moving ? (sprinting ? sprintingComfort : walkingComfort) : 0.0f;
    const float current = motion.load(std::memory_order_acquire);
    const float alpha = 1.0f - std::exp(-static_cast<float>(seconds) / motionResponse);
    motion.store(std::clamp(current + (target - current) * alpha, 0.0f, sprintingComfort), std::memory_order_release);

    const float targetSprint = (moving && sprinting) ? 1.0f : 0.0f;
    const float curSprint = sprintBlend.load(std::memory_order_acquire);
    sprintBlend.store(std::clamp(curSprint + (targetSprint - curSprint) * alpha, 0.0f, 1.0f), std::memory_order_release);

    float dip = landingDip.load(std::memory_order_acquire) * std::exp(-static_cast<float>(seconds) / landDecaySeconds);
    if (!wasGrounded && grounded) dip = 1.0f;
    landingDip.store(dip < 0.01f ? 0.0f : dip, std::memory_order_release);
    wasGrounded = grounded;

    if (moving) {
        walkPhase.store(std::fmod(walkPhase.load(std::memory_order_acquire) +
            static_cast<float>(distance) * 4.5f, static_cast<float>(std::numbers::pi * 2.0)), std::memory_order_release);
    }
    lastX = x;
    lastZ = z;
    updated = now;
}

void ItemRenderAnimation::attack() {
    if (!firstActive.load(std::memory_order_acquire)) return;
    const int64_t nowNanos = std::chrono::duration_cast<std::chrono::nanoseconds>(
        Clock::now().time_since_epoch()).count();
    attackStartNanos.store(nowNanos, std::memory_order_release);
}

void ItemRenderAnimation::reset(bool session) {
    {
        std::lock_guard lock(mutex);
        hasPosition = false;
        wasGrounded = true;
        revision = 0;
        lastX = 0;
        lastZ = 0;
        updated = {};
        if (session) {
            droppedActive.store(false, std::memory_order_release);
            firstActive.store(false, std::memory_order_release);
            error.clear();
        }
    }
    droppedResetEpoch.fetch_add(1, std::memory_order_release);
    walkPhase.store(0, std::memory_order_release);
    motion.store(0, std::memory_order_release);
    sprintBlend.store(0, std::memory_order_release);
    landingDip.store(0, std::memory_order_release);
    attackStartNanos.store(0, std::memory_order_release);
}

}
