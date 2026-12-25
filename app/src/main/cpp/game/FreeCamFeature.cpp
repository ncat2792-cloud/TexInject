#include "FreeCamFeature.h"
#include "EngineTypes.h"
#include "Signatures.h"
#include "Startup.h"
#include "generated/Layout.h"
#include <cmath>
#include <cstring>

namespace infinite::game {
namespace {

constexpr int32_t thirdPersonBackView = 1;
constexpr size_t clientStateOffset = 0x320;
constexpr size_t stateCurrentPosOffset = 0x298;
constexpr size_t statePreviousPosOffset = 0x2A4;
constexpr size_t stateOverridePosOffset = 0x2B0;
constexpr size_t stateOverrideFlagOffset = 0x345;
constexpr size_t stateModeOffset = abi::ClientInstance_freeCameraModeOffset;
constexpr size_t actorRotationPointerOffset = 0x298;
constexpr float maxWorldCoordinate = 30000000.0f;
constexpr float manualDeadZone = 0.001f;

using Getter = void*(*)(void*);
using VoidCall = void(*)(void*);
using VecWriter = void(*)(void*, const float*);
using PerspectiveGetter = int32_t(*)(void*);
using PerspectiveSetter = void(*)(void*, int32_t);
using Predicate = bool(*)(void*);

// Non-trivial destructor enforces AArch64 indirect x8 return matching ClientInstance::getFreeCameraRotation.
struct RotationResult {
    float pitch = 0.0f;
    float yaw = 0.0f;
    ~RotationResult() noexcept {}
};
static_assert(sizeof(RotationResult) == 8 && alignof(RotationResult) == 4);
using RotationGetter = RotationResult(*)(void*);

void requireSlot(const Image& image, uintptr_t table, size_t slot, uintptr_t expected) {
    if (image.pointer(table + slot * sizeof(uintptr_t)) != expected)
        throw Error("game_signature", "自由视角虚表槽位不匹配");
}

bool validCoord(const std::array<float, 3>& pos) {
    for (const float value : pos) {
        if (!std::isfinite(value) || std::fabs(value) > maxWorldCoordinate) return false;
    }
    return true;
}

std::array<float, 3> horizontalForward(const CameraSnapshot::View& view) {
    const float len = std::hypot(view.forward[0], view.forward[2]);
    if (len > 1e-4f) return {view.forward[0] / len, 0.0f, view.forward[2] / len};
    const float rx = view.right[0];
    const float rz = view.right[2];
    const float rlen = std::hypot(rx, rz);
    if (rlen > 1e-4f) return {rz / rlen, 0.0f, -rx / rlen};
    return {0.0f, 0.0f, -1.0f};
}

std::array<float, 3> horizontalRight(const std::array<float, 3>& forward) {
    return {-forward[2], 0.0f, forward[0]};
}

} // namespace

void FreeCamFeature::install(Signatures& signatures) {
    if (nativeReady()) return;
    const Image& image = signatures.image();
    Targets resolved{};
    resolved.clientTable = signatures.resolve("ClientInstance_fishingAddressPoint");
    resolved.optionsTable = signatures.resolve("Options_freeCameraAddressPoint");
    resolved.getState = signatures.resolve("ClientInstance_getFreeCameraState");
    resolved.getOptions = signatures.resolve("ClientInstance_getFreeCameraOptions");
    resolved.hasRotation = signatures.resolve("ClientInstance_freeCameraHasRotation");
    resolved.getRotation = image.pointer(
        resolved.clientTable + abi::ClientInstance_freeCameraRotationVirtualSlot * sizeof(uintptr_t));
    resolved.getPerspective = signatures.resolve("Options_getFreeCameraPerspective");
    resolved.setPerspective = signatures.resolve("Options_setFreeCameraPerspective");
    resolved.depart = signatures.resolve("NativeFreeCamera_departWitness");
    resolved.clearMode = signatures.resolve("NativeFreeCamera_clearMode");
    resolved.restoreRotation = signatures.resolve("Actor_restoreFreeCameraRotation");
    resolved.setPosOverride = signatures.resolve("NativeFreeCamera_setPositionOverride");
    resolved.setPosCurrent = signatures.resolve("NativeFreeCamera_setPositionCurrent");
    resolved.setPosPrevious = signatures.resolve("NativeFreeCamera_setPositionPrevious");
    resolved.enablePosOverride = signatures.resolve("NativeFreeCamera_enablePositionOverride");
    resolved.disablePosOverride = signatures.resolve("NativeFreeCamera_disablePositionOverride");

    requireSlot(image, resolved.clientTable, abi::ClientInstance_freeCameraStateVirtualSlot, resolved.getState);
    requireSlot(image, resolved.clientTable, abi::ClientInstance_freeCameraOptionsVirtualSlot, resolved.getOptions);
    requireSlot(image, resolved.clientTable, abi::ClientInstance_freeCameraHasRotationVirtualSlot, resolved.hasRotation);
    requireSlot(image, resolved.optionsTable, abi::Options_freeCameraGetPerspectiveVirtualSlot, resolved.getPerspective);
    requireSlot(image, resolved.optionsTable, abi::Options_freeCameraSetPerspectiveVirtualSlot, resolved.setPerspective);
    if (!image.contains(resolved.getRotation, 4))
        throw Error("game_signature", "自由视角旋转读取入口无效");

    targets = resolved;
    installed.store(true, std::memory_order_release);
}

bool FreeCamFeature::ready(const Startup& game) {
    return game.freeCamNative.nativeReady() && game.camera.ready() && game.render.ready() &&
        game.clients.ready() && game.worlds.ready() && game.updateError.empty();
}

bool FreeCamFeature::resolveContext(void* client, void*& state, void*& options) const {
    if (!client || field<uintptr_t>(client, 0) != targets.clientTable) return false;
    state = reinterpret_cast<Getter>(targets.getState)(client);
    if (reinterpret_cast<uintptr_t>(state) != reinterpret_cast<uintptr_t>(client) + clientStateOffset) return false;
    options = reinterpret_cast<Getter>(targets.getOptions)(client);
    if (!options || field<uintptr_t>(options, 0) != targets.optionsTable) return false;
    return true;
}

FreeCamFeature::Ownership FreeCamFeature::checkOwnership(
    uint64_t world, void* actor, void* client, void* state, void* options) const {
    if (!lease.valid || lease.world != world || lease.actor != actor ||
        lease.client != client || lease.state != state || lease.options != options)
        return Ownership::Displaced;
    const uint32_t mode = field<uint32_t>(state, stateModeOffset);
    const uint8_t overridden = field<uint8_t>(state, stateOverrideFlagOffset);
    const bool modeCleared = lease.modeOwned && mode == 0;
    if (mode != (lease.modeOwned ? 2U : 0U) && !modeCleared) return Ownership::Displaced;
    const Ownership ours = modeCleared ? Ownership::ModeCleared : Ownership::Owned;
    if (!lease.positionOwned) return overridden == 0 ? ours : Ownership::Displaced;
    if (overridden == 0) return ours;
    if (overridden != 1) return Ownership::Displaced;
    const auto target = field<std::array<float, 3>>(state, stateOverridePosOffset);
    if (target == lease.position) return ours;
    // The engine camera update zeroes 0x2B0 without clearing 0x345 while keeping 0x298/0x2A4 intact.
    if (target == std::array<float, 3>{}) {
        const auto current = field<std::array<float, 3>>(state, stateCurrentPosOffset);
        const auto previous = field<std::array<float, 3>>(state, statePreviousPosOffset);
        if (current == lease.position && previous == lease.position) return ours;
    }
    return Ownership::Displaced;
}

void FreeCamFeature::retireLease() {
    lease = {};
}

bool FreeCamFeature::startLease(Startup& game, uint64_t world, void* actor, void* client) {
    void* state = nullptr;
    void* options = nullptr;
    if (!resolveContext(client, state, options)) return false;
    if (field<uint32_t>(state, stateModeOffset) != 0 || field<uint8_t>(state, stateOverrideFlagOffset) != 0)
        return false;
    const auto initialPos = field<std::array<float, 3>>(state, stateCurrentPosOffset);
    if (!validCoord(initialPos)) return false;
    const int32_t view = reinterpret_cast<PerspectiveGetter>(targets.getPerspective)(options);
    if (view < 0 || view > 2) return false;
    lease = {true, false, view != thirdPersonBackView, false, world, view, actor, client, state, options, initialPos};
    if (view != thirdPersonBackView)
        reinterpret_cast<PerspectiveSetter>(targets.setPerspective)(options, thirdPersonBackView);
    reinterpret_cast<VoidCall>(targets.depart)(state);
    lease.modeOwned = true;
    const std::optional<CameraSnapshot::View> cam = game.camera.snapshot(world);
    const std::array<float, 3> fwd = cam ? horizontalForward(*cam) : std::array<float, 3>{0.0f, 0.0f, -1.0f};
    game.freeCamera.observe(world, initialPos, horizontalRight(fwd), fwd, 0.0f, 0.0f, false, FreeCam::Clock::now(), 0.0f);
    return true;
}

void FreeCamFeature::restoreLease(uint64_t world, void* actor, void* client) {
    if (!lease.valid) return;
    if (lease.world != world) {
        retireLease();
        return;
    }
    void* state = nullptr;
    void* options = nullptr;
    if (!actor || !resolveContext(client, state, options)) return;
    const Ownership owner = checkOwnership(world, actor, client, state, options);
    if (owner == Ownership::Displaced) {
        retireLease();
        return;
    }
    if (owner == Ownership::ModeCleared) lease.modeOwned = false;
    if (lease.modeOwned) {
        reinterpret_cast<VoidCall>(targets.clearMode)(state);
        lease.modeOwned = false;
        if (reinterpret_cast<Predicate>(targets.hasRotation)(client)) {
            const RotationResult rot = reinterpret_cast<RotationGetter>(targets.getRotation)(client);
            if (std::isfinite(rot.pitch) && std::isfinite(rot.yaw) &&
                std::fabs(rot.pitch) <= 90.1f && std::fabs(rot.yaw) <= 36000.0f &&
                field<uintptr_t>(actor, actorRotationPointerOffset) > 4096U) {
                const float values[2] = {rot.pitch, rot.yaw};
                reinterpret_cast<VecWriter>(targets.restoreRotation)(actor, values);
            }
        }
    }
    if (lease.positionOwned) {
        reinterpret_cast<VoidCall>(targets.disablePosOverride)(state);
        lease.positionOwned = false;
    }
    if (lease.viewOwned &&
        reinterpret_cast<PerspectiveGetter>(targets.getPerspective)(options) == thirdPersonBackView) {
        reinterpret_cast<PerspectiveSetter>(targets.setPerspective)(options, lease.previousView);
    }
    retireLease();
}

void FreeCamFeature::applyPosition(void* state, const std::array<float, 3>& position) {
    reinterpret_cast<VecWriter>(targets.setPosOverride)(state, position.data());
    reinterpret_cast<VecWriter>(targets.setPosCurrent)(state, position.data());
    reinterpret_cast<VecWriter>(targets.setPosPrevious)(state, position.data());
    reinterpret_cast<VoidCall>(targets.enablePosOverride)(state);
    lease.position = position;
    lease.positionOwned = true;
}

void FreeCamFeature::tick(Startup& game, void* gameObject) {
    const uint64_t world = game.worlds.revision();
    void* client = game.clients.ready() ? game.clients.primary(gameObject) : nullptr;
    void* actor = client ? game.clients.player(client) : nullptr;
    const bool allowed = game.freeCamera.active() && game.visibleWorld && game.authentication.authorized() &&
        ready(game) && client && actor;
    if (!allowed) {
        restoreLease(world, actor, client);
        if (game.freeCamera.active() && (!game.visibleWorld || !game.authentication.authorized()))
            game.freeCamera.reset(false);
        return;
    }
    if (!lease.valid) {
        startLease(game, world, actor, client);
        return;
    }
    void* state = nullptr;
    void* options = nullptr;
    if (!resolveContext(client, state, options)) return;
    if (checkOwnership(world, actor, client, state, options) != Ownership::Owned) {
        restoreLease(world, actor, client);
        game.freeCamera.reset(false);
        return;
    }
    const std::optional<CameraSnapshot::View> cam = game.camera.snapshot(world);
    if (!cam) return;
    const FreeCam::Clock::time_point now = FreeCam::Clock::now();
    const FreeCam::ManualInput hud = game.freeCamera.manualInput(now);
    float advance = hud.forward;
    float strafe = hud.right;
    float vertical = hud.up;
    const bool hasHud = std::fabs(advance) > manualDeadZone || std::fabs(strafe) > manualDeadZone ||
        std::fabs(vertical) > manualDeadZone;
    if (!hasHud) {
        const PlayerActionPort::RawInput raw = game.playerActionPort.capturedInput();
        strafe = raw.strafe;
        advance = raw.advance;
        vertical = (raw.jump ? 1.0f : 0.0f) - (raw.sneak ? 1.0f : 0.0f);
    }
    const std::array<float, 3> fwd = horizontalForward(*cam);
    const std::array<float, 3> right = horizontalRight(fwd);
    game.freeCamera.observe(world, lease.position, right, fwd, strafe, advance, false, now, vertical);
    const std::optional<std::array<float, 3>> next = game.freeCamera.position(world, now);
    if (!next || !validCoord(*next)) return;
    if (!lease.positionOwned || *next != lease.position) applyPosition(state, *next);
}

void FreeCamFeature::reset(Startup& game, FeatureReset reason) {
    if (reason == FeatureReset::World) retireLease();
    game.freeCamera.reset(reason == FeatureReset::Session || reason == FeatureReset::World);
}

Feature FreeCamFeature::descriptor() {
    Feature feature{"freeCam", "自由视角", "相机",
        {{"status", ControlAccess::Authorized, [](const FeatureCall& call) {
            return call.game.freeCamera.status(FreeCamFeature::ready(call.game));
        }}},
        {{"toggle", ControlAccess::Authorized, [](const FeatureCall& call) {
            return call.game.freeCamera.toggle(FreeCamFeature::ready(call.game));
        }}, {"setEnabled", ControlAccess::Authorized, [](const FeatureCall& call) {
            const cJSON* value = cJSON_GetObjectItemCaseSensitive(call.args, "enabled");
            if (!cJSON_IsBool(value)) throw Error("invalid_argument", "enabled 必须为布尔值");
            return call.game.freeCamera.setEnabled(FreeCamFeature::ready(call.game), cJSON_IsTrue(value));
        }}, {"configure", ControlAccess::Authorized, [](const FeatureCall& call) {
            call.game.freeCamera.configure(*call.args);
            return call.game.freeCamera.status(FreeCamFeature::ready(call.game));
        }}, {"setInput", ControlAccess::Authorized, [](const FeatureCall& call) {
            const cJSON* forward = cJSON_GetObjectItemCaseSensitive(call.args, "forward");
            const cJSON* right = cJSON_GetObjectItemCaseSensitive(call.args, "right");
            const cJSON* up = cJSON_GetObjectItemCaseSensitive(call.args, "up");
            if (!cJSON_IsNumber(forward) || !cJSON_IsNumber(right) || !cJSON_IsNumber(up))
                throw Error("invalid_argument", "forward/right/up 必须为数值");
            call.game.freeCamera.setManualInput(static_cast<float>(forward->valuedouble),
                static_cast<float>(right->valuedouble), static_cast<float>(up->valuedouble),
                FreeCam::Clock::now());
            Json out = object();
            cJSON_AddBoolToObject(out.get(), "enabled", call.game.freeCamera.active());
            return out;
        }}}};
    feature.settings = FreeCam::schema;
    feature.scriptToggle = "toggleFreeCam";
    feature.tick = [](Startup& game, void* gameObject) { game.freeCamNative.tick(game, gameObject); };
    feature.reset = [](Startup& game, FeatureReset reason) { game.freeCamNative.reset(game, reason); };
    return feature;
}

}
