#include "MiningObservation.h"
#include "HookManager.h"
#include "Signatures.h"
#include <cassert>
#include <dobby.h>

namespace infinite::game {
namespace {
MiningObservation* observation;
thread_local uint64_t frameWorld = 0;
thread_local void* inputGame = nullptr;
constexpr uint8_t faceCount = 6;
bool miningStarted(void* mode, const MiningObservation::Position* position, uint8_t face, bool* destroyed) {
    assert(position != nullptr && destroyed != nullptr);
    return observation->starting(mode, *position, face, *destroyed);
}
void miningContinued(void*, DobbyRegisterContext* context) {
    const void* mode = reinterpret_cast<const void*>(context->general.regs.x0);
    const MiningObservation::Position* position = reinterpret_cast<const MiningObservation::Position*>(context->general.regs.x1);
    assert(position != nullptr);
    const uint8_t face = static_cast<uint8_t>(context->general.regs.x2);
    if (face >= faceCount) return;
    observation->continued(mode, *position, face);
}
void miningStopped(void*, DobbyRegisterContext* context) {
    observation->stopped(reinterpret_cast<const void*>(context->general.regs.x0));
}
}

void MiningObservation::install(Signatures& signatures, HookManager& hooks) {
    if (ready()) return;
    const uintptr_t advance = signatures.resolve("NavigationMining_advance");
    const uintptr_t stop = signatures.resolve("NavigationMining_stop");
    const uintptr_t start = signatures.resolve("NavigationMining_start");
    gameMode = signatures.resolve("Player_getGameMode");
    observation = this;
    hooks.instrument(advance, reinterpret_cast<void*>(miningContinued));
    hooks.instrument(stop, reinterpret_cast<void*>(miningStopped));
    hooks.install(start, reinterpret_cast<void*>(miningStarted), &originalStart);
    installed.store(true, std::memory_order_release);
}

void MiningObservation::beginFrame(uint64_t world) { frameWorld = world; }
void MiningObservation::beginInput(void* game) { inputGame = game; }
void MiningObservation::endInput() { inputGame = nullptr; }
void MiningObservation::endFrame() { frameWorld = 0; inputGame = nullptr; }

bool MiningObservation::starting(void* mode, const Position& position, uint8_t face, bool& destroyed) {
    if (inputGame && face < faceCount && intercept && intercept(inputGame, mode, position, face)) {
        destroyed = false;
        return false;
    }
    using Start = bool(*)(void*, const Position*, uint8_t, bool*);
    const bool started = reinterpret_cast<Start>(__atomic_load_n(&originalStart, __ATOMIC_ACQUIRE))(mode, &position, face, &destroyed);
    if (started && !destroyed && frameWorld != 0 && face < faceCount)
        pulse = Pulse{frameWorld, reinterpret_cast<uintptr_t>(mode), position, face, std::chrono::steady_clock::now()};
    return started;
}

void MiningObservation::continued(const void* mode, const Position& position, uint8_t face) {
    if (frameWorld == 0) return;
    assert(face < faceCount);
    pulse = Pulse{frameWorld, reinterpret_cast<uintptr_t>(mode), position, face, std::chrono::steady_clock::now()};
}

void MiningObservation::stopped(const void* mode) {
    if (frameWorld == 0 || !pulse || pulse->mode != reinterpret_cast<uintptr_t>(mode)) return;
    pulse.reset();
}

MiningObservation::Sample MiningObservation::sample(uint64_t world, void* player) const {
    constexpr std::chrono::milliseconds lifetime{250};
    const void* mode = reinterpret_cast<void*(*)(void*)>(gameMode)(player);
    const uintptr_t token = reinterpret_cast<uintptr_t>(mode);
    if (!pulse || pulse->world != world || pulse->mode != token ||
        std::chrono::steady_clock::now() - pulse->at > lifetime) return {token, std::nullopt};
    return {token, pulse};
}

}
