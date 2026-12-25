#include "CameraSnapshot.h"
#include "generated/Layout.h"
#include <cassert>
#include <cmath>
#include <cstring>
#include <dobby.h>

namespace infinite::game {
namespace {

constexpr size_t cameraComponentBytes = 0x118;
constexpr size_t componentQuatOffset = 0x28;
constexpr size_t contextSpecialEyeOffset = 0x345;
constexpr size_t contextOverrideModeOffset = 0x348;
constexpr size_t alternateFlagOffset = 0x42e;
constexpr uintptr_t secondaryCallInstructionOffset = 12;
constexpr uintptr_t secondaryReturnOffset = 16;

struct Quat {
    float x = 0.0f, y = 0.0f, z = 0.0f, w = 1.0f;
};

bool normalizeQuat(Quat& q) {
    const float n = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
    if (!std::isfinite(n) || n < 0.8f || n > 1.2f) return false;
    const float inv = 1.0f / std::sqrt(n);
    q = {q.x * inv, q.y * inv, q.z * inv, q.w * inv};
    return true;
}

Quat multiplyQuat(Quat a, Quat b) {
    return {
        a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
        a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z
    };
}

Quat rollQuat(float radians) {
    return {0.0f, 0.0f, std::sin(radians * 0.5f), std::cos(radians * 0.5f)};
}

bool hasRoll(Quat q) {
    return q.x * q.x + q.y * q.y + q.z * q.z > 1e-7f;
}

CameraSnapshot* camera = nullptr;
struct Capture {
    void* state = nullptr;
    void* context = nullptr;
    bool copied = false;
    bool primarySeen = false;
    bool secondarySeen = false;
    uint64_t world = 0;
    Quat attitudeDelta{};
    alignas(16) std::array<uint8_t, cameraComponentBytes> primary{};
    alignas(16) std::array<uint8_t, cameraComponentBytes> secondary{};
};
thread_local Capture* current = nullptr;

std::optional<std::array<float, 3>> normalized(std::array<float, 3> vector) {
    const double length = std::hypot(vector[0], vector[1], vector[2]);
    if (!std::isfinite(length) || length <= 0.0) return std::nullopt;
    for (float& value : vector) value = static_cast<float>(value / length);
    return vector;
}

__attribute__((noinline)) void setupHook(void* state, void* context, float partialTick) {
    camera->setup(state, context, partialTick, reinterpret_cast<uintptr_t>(__builtin_return_address(0)));
}

void copyHook(void*, DobbyRegisterContext* registers) {
    camera->copied(registers->general.regs.x19, registers->general.regs.x22);
}

void primaryReadHook(void*, DobbyRegisterContext* registers) {
    uintptr_t component = registers->general.regs.x27;
    camera->onPrimaryRead(registers->general.regs.x19, registers->general.regs.x22, component);
    registers->general.regs.x27 = component;
}

void secondaryReadHook(void*, DobbyRegisterContext* registers) {
    uintptr_t owner = registers->general.regs.x0;
    camera->onSecondaryRead(owner, registers->general.regs.x19, registers->sp, owner);
    registers->general.regs.x0 = owner;
}

} // namespace

CameraSnapshot::Targets CameraSnapshot::resolve(Signatures& signatures) {
    Targets resolved{};
    resolved.setup = signatures.resolve("NativeCamera_setup");
    resolved.caller = signatures.resolve("NativeCamera_setupWorldCallsite");
    resolved.copy = signatures.resolve("CameraSnapshot_completeCopy");
    signatures.resolve("CameraSnapshot_worldArguments");
    signatures.resolve("CameraSnapshot_levelEye");
    const auto getter = signatures.resolve("CameraSnapshot_stateGetter");
    const auto& image = signatures.image();
    if (resolved.copy != resolved.setup + abi::CameraSnapshot_copy ||
        image.branch(resolved.caller) != resolved.setup || image.branch(resolved.caller - 12) != getter)
        throw Error("game_signature", "相机初始化、世界调用和矩阵复制的关系已变化");
    try {
        const uintptr_t primaryRead = signatures.resolve("NativeCamera_componentReadCallsite");
        const uintptr_t secondaryCallsite = signatures.resolve("NativeCamera_secondaryCallsite");
        const uintptr_t secondaryRead = signatures.resolve("NativeCamera_secondaryReadCallsite");
        const uintptr_t buildDerived = signatures.resolve("NativeCamera_buildDerived");
        const uintptr_t globalSlot = signatures.resolve("NativeCamera_overrideGlobalPointer");
        if (image.branch(secondaryCallsite + secondaryCallInstructionOffset) == buildDerived) {
            resolved.primaryRead = primaryRead;
            resolved.secondaryCallsite = secondaryCallsite;
            resolved.secondaryRead = secondaryRead;
            resolved.overrideGlobalSlot = globalSlot;
        }
    } catch (const Error&) {}
    return resolved;
}

void CameraSnapshot::install(Signatures& signatures, HookManager& hooks) {
    if (ready()) return;
    targets = resolve(signatures);
    camera = this;
    hooks.instrument(targets.copy, reinterpret_cast<void*>(copyHook));
    if (targets.primaryRead && targets.secondaryRead && targets.secondaryCallsite && targets.overrideGlobalSlot) {
        hooks.instrument(targets.primaryRead, reinterpret_cast<void*>(primaryReadHook));
        hooks.instrument(targets.secondaryRead, reinterpret_cast<void*>(secondaryReadHook));
        rollInstalled.store(true, std::memory_order_release);
    }
    hooks.install(targets.setup, reinterpret_cast<void*>(setupHook), &original);
    installed.store(true, std::memory_order_release);
}

bool CameraSnapshot::normalContext(const void* context) const {
    if (!context || !targets.overrideGlobalSlot) return false;
    if (field<uint8_t>(context, contextSpecialEyeOffset) != 0) return false;
    if (field<uint32_t>(context, contextOverrideModeOffset) != 0) return false;
    const uintptr_t global = field<uintptr_t>(reinterpret_cast<const void*>(targets.overrideGlobalSlot), 0);
    if (global <= 4096U) return false;
    return field<uint8_t>(reinterpret_cast<const void*>(global), alternateFlagOffset) == 0;
}

void CameraSnapshot::onPrimaryRead(uintptr_t state, uintptr_t context, uintptr_t& componentReg) {
    if (!current || current->primarySeen || !rollAngle) return;
    if (state != reinterpret_cast<uintptr_t>(current->state) ||
        context != reinterpret_cast<uintptr_t>(current->context) || componentReg <= 4096U) return;
    current->primarySeen = true;
    if (!normalContext(current->context)) return;
    const float roll = rollAngle(current->world);
    if (!std::isfinite(roll) || std::fabs(roll) < 0.0005f) return;
    std::memcpy(current->primary.data(), reinterpret_cast<const void*>(componentReg), cameraComponentBytes);
    Quat q{};
    std::memcpy(&q, current->primary.data() + componentQuatOffset, sizeof(q));
    if (!normalizeQuat(q)) return;
    const Quat delta = rollQuat(roll);
    if (!hasRoll(delta)) return;
    q = multiplyQuat(q, delta);
    std::memcpy(current->primary.data() + componentQuatOffset, &q, sizeof(q));
    current->attitudeDelta = delta;
    componentReg = reinterpret_cast<uintptr_t>(current->primary.data());
}

void CameraSnapshot::onSecondaryRead(uintptr_t ownerReg, uintptr_t receiverReg, uintptr_t sp, uintptr_t& readReg) {
    if (!current || current->secondarySeen || !hasRoll(current->attitudeDelta)) return;
    if (ownerReg != receiverReg || ownerReg <= 4096U || sp < sizeof(uintptr_t) || (sp & 0xFU) != 0U) return;
    // Bundled Dobby preserves original x30 at [original SP - 8] before replacing lr.
    const uintptr_t originalReturn = *reinterpret_cast<const uintptr_t*>(sp - sizeof(uintptr_t));
    if (originalReturn != targets.secondaryCallsite + secondaryReturnOffset) return;
    if (!normalContext(current->context)) return;
    std::memcpy(current->secondary.data(), reinterpret_cast<const void*>(ownerReg), cameraComponentBytes);
    Quat q{};
    std::memcpy(&q, current->secondary.data() + componentQuatOffset, sizeof(q));
    if (!normalizeQuat(q)) return;
    q = multiplyQuat(q, current->attitudeDelta);
    std::memcpy(current->secondary.data() + componentQuatOffset, &q, sizeof(q));
    current->secondarySeen = true;
    readReg = reinterpret_cast<uintptr_t>(current->secondary.data());
}

void CameraSnapshot::copied(uintptr_t state, uintptr_t context) {
    if (current && state == reinterpret_cast<uintptr_t>(current->state) &&
        context == reinterpret_cast<uintptr_t>(current->context)) current->copied = true;
}

void CameraSnapshot::setup(void* state, void* context, float partialTick, uintptr_t caller) {
    const auto native = reinterpret_cast<void(*)(void*, void*, float)>(__atomic_load_n(&original, __ATOMIC_ACQUIRE));
    const auto revision = worlds.revision();
    Capture capture{state, context, false, false, false, revision, {}, {}, {}};
    struct Scope {
        Capture* previous = current;
        explicit Scope(Capture* value) { current = value; }
        ~Scope() { current = previous; }
    } scope(ready() && caller == targets.caller + 4 && !current ? &capture : nullptr);
    if (current) {
        std::lock_guard lock(mutex);
        latest.reset();
    }
    native(state, context, partialTick);
    if (!capture.copied || revision != worlds.revision()) return;
    const auto eye = field<std::array<float, 3>>(state, abi::CameraSnapshot_eye);
    for (const auto value : eye) if (!std::isfinite(value)) return;
    using Matrix = std::array<float, 16>;
    const Matrix view = field<Matrix>(state, abi::CameraSnapshot_view);
    const Matrix projection = field<Matrix>(state, abi::CameraSnapshot_projection);
    const std::optional<std::array<float, 3>> right = normalized({view[0], view[4], view[8]});
    const std::optional<std::array<float, 3>> up = normalized({view[1], view[5], view[9]});
    const float forwardSign = projection[11] < 0.0f ? -1.0f : 1.0f;
    const std::optional<std::array<float, 3>> forward =
        normalized({view[2] * forwardSign, view[6] * forwardSign, view[10] * forwardSign});
    if (!right || !up || !forward) return;
    Matrix product{};
    constexpr size_t side = 4;
    for (size_t column = 0; column < side; ++column) {
        const size_t first = column * side;
        for (size_t row = 0; row < side; ++row) {
            for (size_t axis = 0; axis < side; ++axis)
                product[first + row] += projection[axis * side + row] * view[first + axis];
        }
    }
    std::lock_guard lock(mutex);
    latest = Sample{{eye, product, *right, *up, *forward}, std::this_thread::get_id(), revision, Clock::now()};
}

bool CameraSnapshot::currentWorld(uint64_t worldRevision) const {
    constexpr std::chrono::milliseconds expiry(400);
    return latest && latest->worldRevision == worldRevision && Clock::now() - latest->time <= expiry;
}

std::optional<CameraSnapshot::View> CameraSnapshot::frame(uint64_t worldRevision) const {
    std::lock_guard lock(mutex);
    if (!currentWorld(worldRevision) || latest->renderer != std::this_thread::get_id()) return {};
    return latest->view;
}

std::optional<CameraSnapshot::View> CameraSnapshot::snapshot(uint64_t worldRevision) const {
    std::lock_guard lock(mutex);
    if (!currentWorld(worldRevision)) return {};
    return latest->view;
}

std::optional<CameraSnapshot::View> CameraSnapshot::presentedView(uint64_t revision) {
    constexpr std::chrono::milliseconds activeFor(350), maxAge(250);
    std::lock_guard lock(mutex);
    const Clock::time_point now = Clock::now();
    // Keep Startup::drawWorld publishing the completed rendered camera so overlays never hit setup()'s latest.reset() gap.
    requestedUntil.store(now + activeFor);
    if (presented && presented->revision == revision && now - presented->time <= maxAge) {
        return presented->view;
    }
    if (currentWorld(revision)) return latest->view;
    return {};
}

bool CameraSnapshot::projectionRequested() const {
    return Clock::now() < requestedUntil.load();
}

void CameraSnapshot::present(const View& view, uint64_t revision, uint64_t frame, int width, int height) {
    std::lock_guard lock(mutex);
    presented = Projection{view, revision, frame, width, height, Clock::now()};
}

void CameraSnapshot::pause() {
    std::lock_guard lock(mutex);
    presented.reset();
    requestedUntil.store(Clock::time_point{});
}

Json CameraSnapshot::projection(uint64_t revision) {
    constexpr std::chrono::milliseconds activeFor(350), maxAge(250);
    std::unique_lock lock(mutex);
    const Clock::time_point now = Clock::now();
    requestedUntil.store(now + activeFor);
    if (!presented || presented->revision != revision || now - presented->time > maxAge)
        return Json(cJSON_CreateNull(), cJSON_Delete);
    const Projection sample = *presented;
    lock.unlock();
    const std::chrono::milliseconds age = std::chrono::duration_cast<std::chrono::milliseconds>(now - sample.time);
    Json result = object();
    cJSON_AddNumberToObject(result.get(), "width", sample.width);
    cJSON_AddNumberToObject(result.get(), "height", sample.height);
    cJSON_AddNumberToObject(result.get(), "worldDrawCount", sample.frame);
    cJSON_AddNumberToObject(result.get(), "ageMs", age.count());
    cJSON_AddItemToObject(result.get(), "matrix", cJSON_CreateFloatArray(sample.view.matrix.data(), sample.view.matrix.size()));
    cJSON_AddItemToObject(result.get(), "eye", cJSON_CreateFloatArray(sample.view.eye.data(), sample.view.eye.size()));
    return result;
}

Json CameraSnapshot::position(uint64_t worldRevision) const {
    std::lock_guard lock(mutex);
    if (!currentWorld(worldRevision)) return Json(nullptr, cJSON_Delete);
    auto result = object();
    constexpr const char* axes[] = {"x", "y", "z"};
    for (size_t index = 0; index < latest->view.eye.size(); ++index)
        cJSON_AddNumberToObject(result.get(), axes[index], latest->view.eye[index]);
    return result;
}

}
