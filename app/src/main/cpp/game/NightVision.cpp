#include "NightVision.h"
#include "ActorComponents.h"

namespace infinite::game {

void NightVision::install(Signatures& signatures) {
    if (installed.load(std::memory_order_acquire)) return;
    construct = signatures.resolve("MobEffectInstance");
    add = signatures.resolve("Actor_addEffect");
    // The constructor keeps its owned-any empty. These call relationships establish
    // that contract once before any engine call uses the 128-byte carrier.
    if (signatures.image().branch(construct + abi::NightVision_flagsCallOffset) !=
            signatures.resolve("NightVision_ctorFlagsWitness") ||
        signatures.image().branch(add + abi::NightVision_componentCallOffset) !=
            signatures.resolve("NightVision_componentWitness"))
        throw Error("game_signature", "夜视效果构造调用关系已变化");
    signatures.resolve("NightVision_canApplyWitness");
    clients.install(signatures);
    installed.store(true, std::memory_order_release);
}

void NightVision::setEnabled(bool value) {
    if (value && !installed.load(std::memory_order_acquire))
        throw Error("feature_unavailable", "夜视效果入口不可用");
    if (enabled.exchange(value, std::memory_order_acq_rel) != value)
        refresh.store(true, std::memory_order_release);
}

void NightVision::tick(void* game) {
    if (!enabled.load(std::memory_order_acquire) || !authentication.authorized()) return;
    const auto revision = worlds.revision();
    const auto now = std::chrono::steady_clock::now();
    const auto changed = refresh.exchange(false, std::memory_order_acq_rel);
    if (changed) nextApply = {};
    if (!changed && revision == worldRevision && now < nextApply) return;
    auto* player = clients.player(clients.primary(game));
    if (!player || !hasActorComponent(player, abi::ActorComponent_mobEffectsHash)) return;
    alignas(16) std::array<unsigned char, abi::NightVision_effectBytes> effect{};
    reinterpret_cast<void(*)(void*, int, int, int, bool, bool, bool)>(construct)(
        effect.data(), 16, 400, 4, false, false, false);
    reinterpret_cast<void(*)(void*, const void*)>(add)(player, effect.data());
    worldRevision = revision;
    nextApply = now + std::chrono::seconds(1);
}

Json NightVision::status() const {
    auto result = object();
    cJSON_AddBoolToObject(result.get(), "installed", installed.load(std::memory_order_acquire));
    cJSON_AddBoolToObject(result.get(), "enabled", enabled.load(std::memory_order_acquire) && authentication.authorized());
    return result;
}

}
