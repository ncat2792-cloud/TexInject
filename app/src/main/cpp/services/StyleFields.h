#pragma once

#include "core/Json.h"
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

namespace infinite::style {

constexpr uint32_t defaultRgb = 0x00ffffffU;
constexpr int defaultGlowPercent = 100;
constexpr int minGlowPercent = 0;
constexpr int maxGlowPercent = 200;
constexpr int minLineWidth = 1;
constexpr int maxLineWidth = 5;

inline int hexNibble(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return 10 + (ch - 'a');
    if (ch >= 'A' && ch <= 'F') return 10 + (ch - 'A');
    return -1;
}

inline uint32_t parseHexRgb(std::string_view text) {
    if (text.size() != 7 || text.front() != '#')
        throw Error("invalid_argument", "颜色必须为 #RRGGBB 格式");
    uint32_t rgb = 0;
    for (size_t i = 1; i < 7; ++i) {
        const int digit = hexNibble(text[i]);
        if (digit < 0) throw Error("invalid_argument", "颜色包含无效十六进制字符");
        rgb = (rgb << 4U) | static_cast<uint32_t>(digit);
    }
    return rgb;
}

inline std::string formatHexRgb(uint32_t rgb) {
    char buffer[8];
    std::snprintf(buffer, sizeof(buffer), "#%06X", rgb & 0x00ffffffU);
    return buffer;
}

inline int parseIntField(const cJSON& request, const char* key, int minimum, int maximum, const char* message) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(&request, key);
    if (!cJSON_IsNumber(item)) throw Error("invalid_argument", std::string(key) + " 必须为整数");
    const int value = item->valueint;
    if (static_cast<double>(value) != item->valuedouble || value < minimum || value > maximum)
        throw Error("invalid_argument", message);
    return value;
}

inline void addIntegerField(cJSON& array, const char* key, const char* label,
                            int minimum, int maximum, int initial, const char* unit) {
    cJSON* row = cJSON_CreateObject();
    cJSON_AddItemToArray(&array, row);
    setString(row, "key", key);
    setString(row, "label", label);
    setString(row, "type", "integer");
    cJSON_AddNumberToObject(row, "min", minimum);
    cJSON_AddNumberToObject(row, "max", maximum);
    cJSON_AddNumberToObject(row, "default", initial);
    setString(row, "unit", unit);
}

inline void addColorField(cJSON& array, const char* key, const char* label, uint32_t initialRgb = defaultRgb) {
    cJSON* row = cJSON_CreateObject();
    cJSON_AddItemToArray(&array, row);
    setString(row, "key", key);
    setString(row, "label", label);
    setString(row, "type", "color");
    setString(row, "default", formatHexRgb(initialRgb));
}

inline void applyPatch(const cJSON& request, uint32_t& rgb, int& glowPercent, int* lineWidth = nullptr) {
    uint32_t nextRgb = rgb;
    int nextGlow = glowPercent;
    int nextWidth = lineWidth ? *lineWidth : 0;
    if (const cJSON* item = cJSON_GetObjectItemCaseSensitive(&request, "color")) {
        if (!cJSON_IsString(item)) throw Error("invalid_argument", "color 必须为字符串");
        nextRgb = parseHexRgb(item->valuestring);
    }
    if (cJSON_HasObjectItem(&request, "glowPercent")) {
        nextGlow = parseIntField(request, "glowPercent", minGlowPercent, maxGlowPercent, "发光强度需在 0..200% 之间");
    }
    if (lineWidth && cJSON_HasObjectItem(&request, "lineWidth")) {
        nextWidth = parseIntField(request, "lineWidth", minLineWidth, maxLineWidth, "轮廓线宽需在 1..5 px 之间");
    }
    rgb = nextRgb;
    glowPercent = nextGlow;
    if (lineWidth) *lineWidth = nextWidth;
}

} // namespace infinite::style
