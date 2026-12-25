#include "ToolGlowFeature.h"
#include "Startup.h"
#include <algorithm>
#include <array>

namespace infinite::game {
namespace {
Json withToolAppearance(const Startup& game, Json result) {
    game.renderAppearance.appendEffectStatus(*result, RenderAppearance::Effect::ToolGlow);
    return result;
}
} // namespace

bool ToolGlowFeature::ready(const Startup& game) {
    return game.inventoryReader.ready() && game.itemRenderAnimation.ready() &&
        game.render.ready() && game.updateError.empty();
}

bool ToolGlowFeature::isTool(std::string_view identifier) {
    constexpr std::array<std::string_view, 8> suffixes{
        "_pickaxe", "_axe", "_shovel", "_hoe", "_sword", ":bow", ":crossbow", ":trident"};
    constexpr std::array<std::string_view, 9> exact{
        "minecraft:shears", "minecraft:fishing_rod", "minecraft:flint_and_steel", "minecraft:shield",
        "minecraft:mace", "minecraft:brush", "minecraft:spyglass",
        "minecraft:carrot_on_a_stick", "minecraft:warped_fungus_on_a_stick"};
    for (const std::string_view suffix : suffixes)
        if (identifier.ends_with(suffix)) return true;
    for (const std::string_view name : exact)
        if (identifier == name) return true;
    return false;
}

void ToolGlowFeature::attach(Startup& game) {
    game.itemRenderAnimation.beforeHandRender = [&game](std::array<int, 4>& viewport) -> bool {
        if (!game.visibleWorld || !game.authentication.authorized()) return false;
        if (!game.toolGlow.glow(ToolGlow::Clock::now()).has_value()) return false;
        const std::optional<render::WorldBatch::Viewport> bounds = render::WorldBatch::viewport();
        if (!bounds) return false;
        try {
            if (!game.worldBatch.beginToolCapture(*bounds)) return false;
            viewport = *bounds;
            return true;
        } catch (const Error& error) {
            game.toolGlow.fail(error);
            return false;
        }
    };
    game.itemRenderAnimation.afterHandRender = [&game](const std::array<int, 4>& viewport) {
        const std::optional<ToolGlow::Glow> glow = game.toolGlow.glow(ToolGlow::Clock::now());
        if (!glow) return;
        const RenderAppearance::Value appearance = game.renderAppearance.applied(RenderAppearance::Effect::ToolGlow);
        const float lineWidth = std::clamp(1.2f + glow->radius * 4.5f, 1.4f, 5.5f) *
            static_cast<float>(appearance.scale);
        const float glowIntensity = glow->intensity * static_cast<float>(appearance.glow);
        if (lineWidth <= 0.0f) return;
        const uint32_t color = 0xff000000U | (appearance.color & 0x00ffffffU);
        try {
            game.worldBatch.endToolOutline(viewport, color, lineWidth, glowIntensity);
        } catch (const Error& error) {
            game.toolGlow.fail(error);
        }
    };
}

Feature ToolGlowFeature::descriptor() {
    Feature feature{"toolGlow", "工具描边", "视觉",
        {{"status", ControlAccess::Authorized, [](const FeatureCall& call) {
            return withToolAppearance(call.game, call.game.toolGlow.status(ToolGlowFeature::ready(call.game)));
        }}},
        {{"toggle", ControlAccess::Authorized, [](const FeatureCall& call) {
            return withToolAppearance(call.game, call.game.toolGlow.toggle(ToolGlowFeature::ready(call.game)));
        }}, {"setEnabled", ControlAccess::Authorized, [](const FeatureCall& call) {
            const cJSON* value = cJSON_GetObjectItemCaseSensitive(call.args, "enabled");
            if (!cJSON_IsBool(value)) throw Error("invalid_argument", "enabled 必须为布尔值");
            return withToolAppearance(call.game,
                call.game.toolGlow.setEnabled(ToolGlowFeature::ready(call.game), cJSON_IsTrue(value)));
        }}, {"configure", ControlAccess::Authorized, [](const FeatureCall& call) {
            const RenderAppearance::EffectPatch patch = RenderAppearance::parseEffect(*call.args);
            call.game.toolGlow.configure(*call.args);
            call.game.renderAppearance.applyEffect(RenderAppearance::Effect::ToolGlow, patch);
            return withToolAppearance(call.game, call.game.toolGlow.status(ToolGlowFeature::ready(call.game)));
        }}}};
    feature.settings = [] {
        Json fields = ToolGlow::schema();
        RenderAppearance::appendEffectSchema(*fields, RenderAppearance::Effect::ToolGlow);
        return fields;
    };
    feature.scriptToggle = "toggleToolGlow";
    feature.tick = [](Startup& game, void* client) {
        if (!game.toolGlow.enabled()) return;
        if (!game.visibleWorld || !game.authentication.authorized() || !ToolGlowFeature::ready(game) ||
            !game.inventoryReader.ready()) {
            game.toolGlow.reset(false);
            return;
        }
        void* player = game.clients.player(game.clients.primary(client));
        if (!player) {
            game.toolGlow.reset(false);
            return;
        }
        try {
            const bool holdsTool = game.inventoryReader.selectedItemMatches(player, &ToolGlowFeature::isTool);
            game.toolGlow.observe(holdsTool, ToolGlow::Clock::now());
        } catch (const Error& error) {
            game.toolGlow.fail(error);
            game.toolGlow.reset(false);
        }
    };
    feature.reset = [](Startup& game, FeatureReset reason) {
        game.toolGlow.reset(reason == FeatureReset::Session);
    };
    return feature;
}

}
