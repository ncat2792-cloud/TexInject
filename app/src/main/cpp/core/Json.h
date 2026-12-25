#pragma once

#include <cJSON.h>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

namespace infinite {

using Json = std::unique_ptr<cJSON, decltype(&cJSON_Delete)>;

class Error : public std::runtime_error {
public:
    Error(std::string code, std::string message)
        : std::runtime_error(std::move(message)), code(std::move(code)) {}
    const std::string code;
};

Json parse(std::string_view text);
Json sensitive(Json value);
Json object();
std::string encode(const cJSON* value);
bool validUtf8(std::string_view text);
size_t textLength(std::string_view text);
bool blank(std::string_view text);
std::string stringField(const cJSON* value, const char* name);
std::string optionalString(const cJSON* value, const char* name);
int64_t integerField(const cJSON* value, const char* name);
void setString(cJSON* value, const char* name, const std::string& text);
std::string success(Json data);
std::string failure(const std::string& code, const std::string& message);

}
