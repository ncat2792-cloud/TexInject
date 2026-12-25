#pragma once

#include "services/RenderMatrix.h"
#include "core/Json.h"
#include <array>
#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <optional>
#include <string>

namespace infinite::game {

class HookManager;
class Signatures;

class ItemRenderAnimation {
public:
    using Clock = std::chrono::steady_clock;
    void install(Signatures& signatures, HookManager& hooks);
    void fail(const Error& error);
    bool ready() const { return installed.load(std::memory_order_acquire); }

    Json droppedStatus() const;
    Json firstPersonStatus() const;
    Json toggleDropped();
    Json setDropped(bool enabled);
    Json configureDropped(const cJSON& request);
    Json toggleFirstPerson();
    Json setFirstPerson(bool enabled);
    Json configureFirstPerson(const cJSON& request);
    static Json droppedSchema();
    static Json firstPersonSchema();

    void observe(uint64_t world, double x, double z, bool grounded, bool sprinting, Clock::time_point now);
    void attack();
    void reset(bool session);
    float sampleSwing(void* actor) const;

    std::function<bool(std::array<int, 4>& viewport)> beforeHandRender;
    std::function<void(const std::array<int, 4>& viewport)> afterHandRender;
    std::function<std::optional<std::array<float, 3>>()> readCameraForward;
    std::function<void(void* actor)> onSwingStart;

private:
    struct Field { const char* key; const char* label; const char* unit; int minimum, maximum, initial; };
    using ScopeTop = void* (*)(void*);
    using HandRender = void (*)(void*, void*, void*, int);
    using HandAnim = void (*)(void*, void*, void*, void*, int, int, float);
    using ArmRender = void (*)(void*, void*, void*);
    using DroppedBob = float (*)(void*, const void*, float);
    using DroppedSpin = float (*)(void*, float);
    using AttackAnim = float (*)(void*, float);
    using BlockFlatProp = uint8_t (*)(const void*, uint32_t);
    using PositionRef = const float* (*)(void*);
    using MatrixStackGetter = void* (*)(void*);
    using MatrixTopGetter = void* (*)(void*);

    static void* hookScopeTop(void* stack);
    static float hookDroppedBob(void* itemActor, const void* block, float age);
    static float hookDroppedSpin(void* itemActor, float age);
    static float hookAttackAnim(void* actor, float frameAlpha);
    static void hookHandRender(void* self, void* context, void* actor, int flags);
    static void hookHandAnim(void* self, void* context, void* actor, void* matrixScope,
        int flag4, int flag5, float frameAlpha);
    static void hookArmRender(void* self, void* context, void* actor);

    void transformDropped(void* matrix, uintptr_t caller);
    void applyHandAnimation(void* actor, void* matrix, float realSwing, bool usingItem);
    bool applyArmAnimation(void* context, void* actor, RenderMatrix& saved, void*& target);
    float currentAttackPulse(Clock::time_point now);
    void updateLookSway(Clock::time_point now, float& outYaw, float& outPitch);
    Json droppedStatusLocked(bool readyValue) const;
    Json firstPersonStatusLocked(bool readyValue) const;
    static int setting(const cJSON& request, const Field& field);

    std::atomic<bool> installed{false};
    std::atomic<bool> droppedActive{false};
    std::atomic<bool> firstActive{false};
    std::atomic<uint64_t> droppedResetEpoch{0};
    std::atomic<int> droppedScale{125};
    std::atomic<int> droppedSpin{100};
    std::atomic<int> droppedTilt{18};
    std::atomic<int> attackPercent{100};
    std::atomic<int> swayDegrees{4};
    std::atomic<float> walkPhase{0};
    std::atomic<float> motion{0};
    std::atomic<float> sprintBlend{0};
    std::atomic<float> landingDip{0};
    std::atomic<int64_t> attackStartNanos{0};
    std::atomic<int> comboCount{0};
    uintptr_t droppedBlockCaller = 0;
    uintptr_t droppedItemCaller = 0;
    uintptr_t droppedSpinCaller = 0;
    uintptr_t worldMatrixStack = 0;
    uintptr_t matrixTop = 0;
    uintptr_t blockFlatPropFn = 0;
    uintptr_t actorPosition = 0;
    void* originalScope = nullptr;
    void* originalDroppedBob = nullptr;
    void* originalDroppedSpin = nullptr;
    void* originalAttackAnim = nullptr;
    void* originalHand = nullptr;
    void* originalHandAnim = nullptr;
    void* originalArm = nullptr;
    Clock::time_point installTime{Clock::now()};
    mutable std::mutex mutex;
    bool hasPosition = false;
    bool wasGrounded = true;
    uint64_t revision = 0;
    double lastX = 0;
    double lastZ = 0;
    Clock::time_point updated{};
    std::string error;
};

}
