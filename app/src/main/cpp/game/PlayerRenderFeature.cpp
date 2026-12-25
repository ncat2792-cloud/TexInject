#include "PlayerRenderFeature.h"
#include "ActorComponents.h"
#include "EngineTypes.h"
#include "Signatures.h"
#include "Startup.h"
#include <cstring>

namespace infinite::game {
namespace {

constexpr size_t authInputFlagsOffset = 0x98;
constexpr size_t authInputTickOffset = 0xb8;

Json withPlayerAppearance(const Startup& game, Json result) {
    game.renderAppearance.appendEffectStatus(*result, RenderAppearance::Effect::PlayerRender);
    return result;
}

} // namespace

void PlayerRenderFeature::install(Signatures& signatures) {
    if (authInputTable.load(std::memory_order_acquire) != 0) return;
    const uintptr_t table = signatures.resolve("BuildingPacket_AuthInputTable");
    authInputTable.store(table, std::memory_order_release);
}

void PlayerRenderFeature::observeOutgoingPacket(Startup& game, const void* packet) const {
    if (!packet || !game.playerRender.enabled()) return;
    const uintptr_t expected = authInputTable.load(std::memory_order_acquire);
    if (!expected) return;
    uintptr_t table = 0;
    std::memcpy(&table, packet, sizeof(table));
    if (table != expected) return;
    uint64_t flags = 0, tick = 0;
    std::memcpy(&flags, static_cast<const uint8_t*>(packet) + authInputFlagsOffset, sizeof(flags));
    std::memcpy(&tick, static_cast<const uint8_t*>(packet) + authInputTickOffset, sizeof(tick));
    game.playerRender.observeJumpPacket(flags, tick, PlayerRender::Clock::now());
}

bool PlayerRenderFeature::ready(const Startup& game) {
    using Kind = PlayerEnvironment::Kind;
    return game.clients.ready() && game.camera.ready() && game.render.ready() && game.actorModels.ready() &&
        game.updateError.empty() && game.playerEnvironment.ready(Kind::Spatial) &&
        game.playerEnvironment.ready(Kind::State) &&
        game.playerRenderNative.authInputTable.load(std::memory_order_acquire) != 0;
}

Feature PlayerRenderFeature::descriptor() {
    Feature feature{"playerRender", "玩家渲染", "视觉",
        {{"status", ControlAccess::Authorized, [](const FeatureCall& call) {
            return withPlayerAppearance(call.game, call.game.playerRender.status(PlayerRenderFeature::ready(call.game)));
        }}},
        {{"toggle", ControlAccess::Authorized, [](const FeatureCall& call) {
            return withPlayerAppearance(call.game, call.game.playerRender.toggle(PlayerRenderFeature::ready(call.game)));
        }}, {"setEnabled", ControlAccess::Authorized, [](const FeatureCall& call) {
            const cJSON* value = cJSON_GetObjectItemCaseSensitive(call.args, "enabled");
            if (!cJSON_IsBool(value)) throw Error("invalid_argument", "enabled 必须为布尔值");
            return withPlayerAppearance(call.game,
                call.game.playerRender.setEnabled(PlayerRenderFeature::ready(call.game), cJSON_IsTrue(value)));
        }}, {"configure", ControlAccess::Authorized, [](const FeatureCall& call) {
            const RenderAppearance::EffectPatch patch = RenderAppearance::parseEffect(*call.args);
            call.game.playerRender.configure(*call.args);
            call.game.renderAppearance.applyEffect(RenderAppearance::Effect::PlayerRender, patch);
            return withPlayerAppearance(call.game, call.game.playerRender.status(PlayerRenderFeature::ready(call.game)));
        }}}};
    feature.settings = [] {
        Json fields = PlayerRender::schema();
        RenderAppearance::appendEffectSchema(*fields, RenderAppearance::Effect::PlayerRender);
        return fields;
    };
    feature.scriptToggle = "togglePlayerRender";
    feature.tick = [](Startup& game, void* client) {
        if (!game.playerRender.enabled()) return;
        if (!game.visibleWorld || !game.authentication.authorized() || !PlayerRenderFeature::ready(game)) {
            game.playerRender.reset(false);
            return;
        }
        void* player = game.clients.player(game.clients.primary(client));
        if (!player) {
            game.playerRender.reset(false);
            return;
        }
        try {
            const PlayerEnvironment::Position position = game.playerEnvironment.playerPosition(player);
            const PlayerEnvironment::Locomotion locomotion = game.playerEnvironment.locomotion(player);
            uint64_t runtimeId = 0;
            if (const std::optional<ActorComponent> comp = actorComponent(player, abi::PlayerFacts_runtimeHash))
                runtimeId = field<uint64_t>(actorComponentData(*comp, sizeof(uint64_t)), 0);
            const auto now = PlayerRender::Clock::now();
            const uint64_t world = game.worlds.revision();
            game.playerRender.observe(world, {position.point[0], position.feetY, position.point[2]}, now);
            game.playerRender.observeMovement(world, locomotion.onGround,
                {position.point[0], position.feetY, position.point[2]}, runtimeId, now);
        } catch (const Error& error) {
            game.playerRender.fail(error);
            game.playerRender.reset(false);
        }
    };
    feature.renders = [](const Startup& game) { return game.playerRender.enabled(); };
    feature.render = [](Startup& game, const FeatureRender& frame) {
        game.playerRender.finishPoseCapture(game.actorModels.takeLocalPose(frame.view.eye));
        const auto now = PlayerRender::Clock::now();
        const RenderAppearance::Value appearance =
            game.renderAppearance.applied(RenderAppearance::Effect::PlayerRender);
        const std::optional<PlayerRender::RenderFrame> renderData = game.playerRender.renderFrame(
            frame.world, now, {appearance.scale, appearance.glow, appearance.color});
        if (!renderData) return;
        try {
            game.worldBatch.drawPlayerEffects(frame.view, *renderData, now, frame.viewport);
        } catch (const Error& error) {
            game.playerRender.fail(error);
        }
    };
    feature.reset = [](Startup& game, FeatureReset reason) {
        game.playerRender.reset(reason == FeatureReset::Session);
    };
    return feature;
}

}
