#include "Json.h"
#include "platform/crypto/Crypto.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <openssl/crypto.h>

namespace infinite {

// Android and JavaScript count UTF-16 code units. The caller supplies UTF-8 text.
size_t textLength(std::string_view text) {
    constexpr unsigned char prefixMask = 0xc0;
    constexpr unsigned char continuation = 0x80;
    constexpr unsigned char supplementary = 0xf0;
    size_t length = 0;
    for (const unsigned char byte : text) {
        if ((byte & prefixMask) == continuation) continue;
        ++length;
        if (byte >= supplementary) ++length;
    }
    return length;
}

bool blank(std::string_view text) {
    // Kotlin Char.isWhitespace includes both Unicode spaces and ISO separators.
    constexpr std::string_view spaces[] = {
        "\u00a0", "\u1680", "\u2000", "\u2001", "\u2002", "\u2003", "\u2004", "\u2005",
        "\u2006", "\u2007", "\u2008", "\u2009", "\u200a", "\u2028", "\u2029", "\u202f", "\u205f", "\u3000"
    };
    while (!text.empty()) {
        const unsigned char byte = text.front();
        if ((byte >= '\t' && byte <= '\r') || (byte >= '\x1c' && byte <= ' ')) {
            text.remove_prefix(1);
            continue;
        }
        if (byte < 0x80) return false;
        const auto match = std::find_if(std::begin(spaces), std::end(spaces),
            [text](std::string_view space) { return text.starts_with(space); });
        if (match == std::end(spaces)) return false;
        text.remove_prefix(match->size());
    }
    return true;
}

bool validUtf8(std::string_view text) {
    size_t index = 0;
    while (index < text.size()) {
        const unsigned char first = text[index++];
        if (first < 0x80) continue;
        if (first < 0xc2 || first > 0xf4) return false;
        size_t continuation = 1;
        if (first >= 0xf0) continuation = 3;
        else if (first >= 0xe0) continuation = 2;
        if (text.size() - index < continuation) return false;
        const unsigned char second = text[index];
        if ((first == 0xe0 && second < 0xa0) || (first == 0xed && second >= 0xa0) ||
            (first == 0xf0 && second < 0x90) || (first == 0xf4 && second >= 0x90)) return false;
        for (size_t count = 0; count < continuation; ++count) {
            const unsigned char byte = text[index++];
            if ((byte & 0xc0) != 0x80) return false;
        }
    }
    return true;
}
namespace {

void eraseJson(cJSON* value) {
    for (auto* node = value; node; node = node->next) {
        eraseJson(node->child);
        if (node->valuestring && !(node->type & cJSON_IsReference)) {
            OPENSSL_cleanse(node->valuestring, std::strlen(node->valuestring));
        }
    }
}

void deleteSensitive(cJSON* value) {
    eraseJson(value);
    cJSON_Delete(value);
}

}

Json sensitive(Json value) { return Json(value.release(), deleteSensitive); }

Json parse(std::string_view text) {
    if (text.find('\0') != std::string_view::npos) throw Error("invalid_json", "JSON 含嵌入空字符");
    // cJSON stores C strings. An escaped NUL would truncate a signed field.
    for (size_t index = 0; index < text.size(); ++index) {
        if (text[index] != '\\') continue;
        if (text.substr(index, 6) == "\\u0000") throw Error("invalid_json", "JSON 含转义空字符");
        ++index;
    }
    std::string terminated(text);
    crypto::Wipe terminatedWipe(terminated);
    Json result(cJSON_ParseWithLengthOpts(terminated.c_str(), terminated.size() + 1, nullptr, true), cJSON_Delete);
    if (!result) throw Error("invalid_json", "JSON 格式错误");
    return result;
}

std::string optionalString(const cJSON* value, const char* name) {
    const auto* field = cJSON_GetObjectItemCaseSensitive(value, name);
    return cJSON_IsString(field) ? field->valuestring : "";
}

int64_t integerField(const cJSON* value, const char* name) {
    const auto* field = cJSON_GetObjectItemCaseSensitive(value, name);
    if (!cJSON_IsNumber(field) || !std::isfinite(field->valuedouble) ||
        std::floor(field->valuedouble) != field->valuedouble ||
        field->valuedouble < -9007199254740991.0 || field->valuedouble > 9007199254740991.0) {
        throw Error("invalid_argument", std::string("整数参数无效 ") + name);
    }
    return static_cast<int64_t>(field->valuedouble);
}

Json object() {
    return Json(cJSON_CreateObject(), cJSON_Delete);
}

std::string encode(const cJSON* value) {
    auto release = [](char* text) {
        if (text) OPENSSL_cleanse(text, std::strlen(text));
        cJSON_free(text);
    };
    std::unique_ptr<char, decltype(release)> text(cJSON_PrintUnformatted(value), release);
    if (!text) throw std::bad_alloc();
    return text.get();
}

std::string stringField(const cJSON* value, const char* name) {
    const auto* field = cJSON_GetObjectItemCaseSensitive(value, name);
    if (!cJSON_IsString(field)) throw Error("invalid_argument", std::string("缺少字符串参数 ") + name);
    return field->valuestring;
}

void setString(cJSON* value, const char* name, const std::string& text) {
    cJSON_AddStringToObject(value, name, text.c_str());
}

std::string success(Json data) {
    auto result = object();
    cJSON_AddNumberToObject(result.get(), "v", 1);
    cJSON_AddBoolToObject(result.get(), "ok", true);
    cJSON_AddItemToObject(result.get(), "data", data.release());
    return encode(result.get());
}

std::string failure(const std::string& code, const std::string& message) {
    auto result = object();
    cJSON_AddNumberToObject(result.get(), "v", 1);
    cJSON_AddBoolToObject(result.get(), "ok", false);
    auto error = object();
    setString(error.get(), "code", code);
    setString(error.get(), "message", message);
    cJSON_AddItemToObject(result.get(), "error", error.release());
    return encode(result.get());
}

}
