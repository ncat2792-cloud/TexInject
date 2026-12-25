#include "RenderAppearance.h"
#include <cassert>
#include <cmath>
#include <cstdio>

namespace infinite {
namespace {
constexpr int minimumScale = 25;
constexpr int maximumScale = 400;
constexpr double minimumGlow = 0.0;
constexpr double maximumGlow = 200.0;
constexpr unsigned hexBase = 16;

int hexDigit(char value) {
    if (value >= '0' && value <= '9') return value - '0';
    if (value >= 'a' && value <= 'f') return value - 'a' + 10;
    if (value >= 'A' && value <= 'F') return value - 'A' + 10;
    return -1;
}
}

RenderAppearance::Effect RenderAppearance::effect(std::string_view name) {
    if (name == "playerRender" || name == "player") return Effect::PlayerRender;
    if (name == "toolGlow" || name == "tool") return Effect::ToolGlow;
    throw Error("invalid_argument", "未知渲染效果");
}

std::string RenderAppearance::canonical(Effect value) {
    if (value == Effect::PlayerRender) return "playerRender";
    return "toolGlow";
}

uint32_t RenderAppearance::colorValue(std::string_view text) {
    if (!text.empty() && text[0] == '#') text.remove_prefix(1);
    if (text.size() != 6) throw Error("invalid_argument", "颜色必须为 6 位 RGB 十六进制");
    uint32_t result = 0;
    for (char digit : text) {
        const int value = hexDigit(digit);
        if (value < 0) throw Error("invalid_argument", "颜色包含非十六进制字符");
        result = result * hexBase + static_cast<uint32_t>(value);
    }
    return result;
}

std::string RenderAppearance::colorText(uint32_t color) {
    char buffer[8];
    std::snprintf(buffer, sizeof(buffer), "#%06X", color & 0x00ffffffU);
    return buffer;
}

double RenderAppearance::numberValue(const cJSON& request, const char* key, double minimum, double maximum) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(&request, key);
    if (!cJSON_IsNumber(item) || !std::isfinite(item->valuedouble) || item->valuedouble < minimum ||
        item->valuedouble > maximum)
        throw Error("invalid_argument", std::string(key) + " 超出允许范围");
    return item->valuedouble;
}

Json RenderAppearance::settingsLocked() const {
    Json result = object();
    for (const Entry& entry : entries) {
        cJSON_AddNumberToObject(result.get(), entry.scaleKey, entry.scale);
        cJSON_AddNumberToObject(result.get(), entry.glowKey, entry.glow);
        setString(result.get(), entry.colorKey, colorText(entry.color));
    }
    return result;
}

Json RenderAppearance::styleLocked(const Entry& entry) const {
    Json result = object();
    setString(result.get(), "effect", entry.name);
    setString(result.get(), "color", colorText(entry.color));
    cJSON_AddNumberToObject(result.get(), "glowPercent", entry.glow);
    return result;
}

Json RenderAppearance::schema() {
    Json fields(cJSON_CreateArray(), cJSON_Delete);
    const auto integer = [&](const char* key, const char* label, int minimum, int maximum, int initial) {
        cJSON* row = cJSON_CreateObject();
        cJSON_AddItemToArray(fields.get(), row);
        setString(row, "key", key);
        setString(row, "label", label);
        setString(row, "type", "integer");
        setString(row, "unit", "%");
        cJSON_AddNumberToObject(row, "min", minimum);
        cJSON_AddNumberToObject(row, "max", maximum);
        cJSON_AddNumberToObject(row, "default", initial);
    };
    const auto color = [&](const char* key, const char* label, const char* initial) {
        cJSON* row = cJSON_CreateObject();
        cJSON_AddItemToArray(fields.get(), row);
        setString(row, "key", key);
        setString(row, "label", label);
        setString(row, "type", "text");
        setString(row, "default", initial);
    };
    integer("playerScale", "玩家光环缩放", minimumScale, maximumScale, 100);
    integer("playerGlow", "玩家光环亮度", 0, 200, 100);
    color("playerColor", "玩家光环颜色", "#FFFFFF");
    integer("toolScale", "工具光晕缩放", minimumScale, maximumScale, 100);
    integer("toolGlow", "工具光晕亮度", 0, 200, 100);
    color("toolColor", "工具光晕颜色", "#FFFFFF");
    return fields;
}

void RenderAppearance::appendEffectSchema(cJSON& fields, Effect selected) {
    const bool isPlayer = selected == Effect::PlayerRender;
    const auto addInteger = [&](const char* key, const char* label, int minimum, int maximum, int initial) {
        cJSON* row = cJSON_CreateObject();
        cJSON_AddItemToArray(&fields, row);
        setString(row, "key", key);
        setString(row, "label", label);
        setString(row, "type", "integer");
        setString(row, "unit", "%");
        cJSON_AddNumberToObject(row, "min", minimum);
        cJSON_AddNumberToObject(row, "max", maximum);
        cJSON_AddNumberToObject(row, "default", initial);
    };
    addInteger("scalePercent", isPlayer ? "光环缩放" : "光晕缩放", minimumScale, maximumScale, 100);
    addInteger("glowPercent", isPlayer ? "光环亮度" : "辉光强度", 0, 200, 100);
    cJSON* colorRow = cJSON_CreateObject();
    cJSON_AddItemToArray(&fields, colorRow);
    setString(colorRow, "key", "color");
    setString(colorRow, "label", isPlayer ? "光环颜色" : "光晕颜色");
    setString(colorRow, "type", "color");
    setString(colorRow, "default", "#FFFFFF");
}

RenderAppearance::EffectPatch RenderAppearance::parseEffect(const cJSON& request) {
    EffectPatch patch{};
    if (cJSON_GetObjectItemCaseSensitive(&request, "scalePercent")) {
        const double value = numberValue(request, "scalePercent", minimumScale, maximumScale);
        if (std::floor(value) != value)
            throw Error("invalid_argument", "渲染缩放需要 25..400 的整数百分比");
        patch.scale = static_cast<int>(value);
    }
    if (cJSON_GetObjectItemCaseSensitive(&request, "glowPercent")) {
        patch.glow = numberValue(request, "glowPercent", minimumGlow, maximumGlow);
    }
    if (const cJSON* colorItem = cJSON_GetObjectItemCaseSensitive(&request, "color")) {
        if (!cJSON_IsString(colorItem)) throw Error("invalid_argument", "颜色必须为字符串");
        patch.color = colorValue(colorItem->valuestring);
    }
    return patch;
}

void RenderAppearance::appendEffectStatus(cJSON& target, Effect selected) const {
    std::lock_guard lock(mutex);
    const Entry& entry = entries[static_cast<size_t>(selected)];
    cJSON_AddNumberToObject(&target, "scalePercent", entry.scale);
    cJSON_AddNumberToObject(&target, "glowPercent", entry.glow);
    setString(&target, "color", colorText(entry.color));
}

void RenderAppearance::applyEffect(Effect selected, const EffectPatch& patch) {
    if (!patch.scale && !patch.glow && !patch.color) return;
    std::lock_guard lock(mutex);
    Entry& entry = entries[static_cast<size_t>(selected)];
    if (patch.scale) entry.scale = *patch.scale;
    if (patch.glow) entry.glow = *patch.glow;
    if (patch.color) entry.color = *patch.color;
}

Json RenderAppearance::status() const {
    std::lock_guard lock(mutex);
    Json result = settingsLocked();
    cJSON* scales = cJSON_AddObjectToObject(result.get(), "renderScale");
    cJSON* styles = cJSON_AddObjectToObject(result.get(), "renderStyle");
    for (const Entry& entry : entries) {
        cJSON_AddNumberToObject(scales, entry.name, entry.scale);
        Json styleValue = styleLocked(entry);
        cJSON_AddItemToObject(styles, entry.name, styleValue.release());
    }
    return result;
}

Json RenderAppearance::settings() const {
    std::lock_guard lock(mutex);
    return settingsLocked();
}

Json RenderAppearance::configure(const cJSON& request) {
    const double playerScale = numberValue(request, "playerScale", minimumScale, maximumScale);
    const double playerGlow = numberValue(request, "playerGlow", minimumGlow, maximumGlow);
    const double toolScale = numberValue(request, "toolScale", minimumScale, maximumScale);
    const double toolGlowValue = numberValue(request, "toolGlow", minimumGlow, maximumGlow);
    if (std::floor(playerScale) != playerScale || std::floor(toolScale) != toolScale ||
        std::floor(playerGlow) != playerGlow || std::floor(toolGlowValue) != toolGlowValue)
        throw Error("invalid_argument", "渲染缩放和亮度必须为整数");
    const uint32_t playerColor = colorValue(stringField(&request, "playerColor"));
    const uint32_t toolColor = colorValue(stringField(&request, "toolColor"));
    {
        std::lock_guard lock(mutex);
        entries[0].scale = static_cast<int>(playerScale);
        entries[0].glow = playerGlow;
        entries[0].color = playerColor;
        entries[1].scale = static_cast<int>(toolScale);
        entries[1].glow = toolGlowValue;
        entries[1].color = toolColor;
    }
    return status();
}

Json RenderAppearance::configureScale(std::string_view name, double percent) {
    const Effect selected = effect(name);
    if (!std::isfinite(percent) || percent < minimumScale || percent > maximumScale || std::floor(percent) != percent)
        throw Error("invalid_argument", "渲染缩放需要 25..400 的整数百分比");
    std::lock_guard lock(mutex);
    Entry& entry = entries[static_cast<size_t>(selected)];
    entry.scale = static_cast<int>(percent);
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "accepted", true);
    cJSON_AddNumberToObject(result.get(), "percent", entry.scale);
    cJSON_AddItemToObject(result.get(), "settings", settingsLocked().release());
    return result;
}

Json RenderAppearance::configureStyle(std::string_view name, std::string_view color, double glowPercent) {
    const Effect selected = effect(name);
    const uint32_t parsedColor = colorValue(color);
    if (!std::isfinite(glowPercent) || glowPercent < minimumGlow || glowPercent > maximumGlow)
        throw Error("invalid_argument", "发光强度需要 0..200");
    std::lock_guard lock(mutex);
    Entry& entry = entries[static_cast<size_t>(selected)];
    entry.color = parsedColor;
    entry.glow = glowPercent;
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "accepted", true);
    cJSON_AddItemToObject(result.get(), "style", styleLocked(entry).release());
    cJSON_AddItemToObject(result.get(), "settings", settingsLocked().release());
    return result;
}

int RenderAppearance::scalePercent(std::string_view name) const {
    const Effect selected = effect(name);
    std::lock_guard lock(mutex);
    return entries[static_cast<size_t>(selected)].scale;
}

Json RenderAppearance::style(std::string_view name) const {
    const Effect selected = effect(name);
    std::lock_guard lock(mutex);
    return styleLocked(entries[static_cast<size_t>(selected)]);
}

RenderAppearance::Value RenderAppearance::applied(Effect selected) const {
    std::lock_guard lock(mutex);
    const Entry& entry = entries[static_cast<size_t>(selected)];
    return Value{static_cast<double>(entry.scale) / 100.0, entry.glow / 100.0, entry.color};
}

}
