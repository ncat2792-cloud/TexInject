#pragma once

#include "core/Json.h"
#include <array>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string_view>

namespace infinite {

class RenderAppearance {
public:
    enum class Effect { PlayerRender, ToolGlow };
    struct Value { double scale; double glow; uint32_t color; };
    struct EffectPatch {
        std::optional<int> scale;
        std::optional<double> glow;
        std::optional<uint32_t> color;
    };

    static Json schema();
    static void appendEffectSchema(cJSON& fields, Effect effect);
    static EffectPatch parseEffect(const cJSON& request);
    void appendEffectStatus(cJSON& target, Effect effect) const;
    void applyEffect(Effect effect, const EffectPatch& patch);
    Json status() const;
    Json settings() const;
    Json configure(const cJSON& request);
    Json configureScale(std::string_view name, double percent);
    Json configureStyle(std::string_view name, std::string_view color, double glowPercent);
    int scalePercent(std::string_view name) const;
    Json style(std::string_view name) const;
    Value applied(Effect effect) const;

private:
    struct Entry {
        const char* name;
        const char* scaleKey;
        const char* glowKey;
        const char* colorKey;
        uint32_t defaultColor;
        int scale;
        double glow;
        uint32_t color;
    };
    static Effect effect(std::string_view name);
    static std::string canonical(Effect effect);
    static uint32_t colorValue(std::string_view text);
    static std::string colorText(uint32_t color);
    static double numberValue(const cJSON& request, const char* key, double minimum, double maximum);
    Json settingsLocked() const;
    Json styleLocked(const Entry& entry) const;

    mutable std::mutex mutex;
    std::array<Entry, 2> entries{{
        {"playerRender", "playerScale", "playerGlow", "playerColor", 0xffffffU, 100, 100.0, 0xffffffU},
        {"toolGlow", "toolScale", "toolGlow", "toolColor", 0xffffffU, 100, 100.0, 0xffffffU}}};
};

}
