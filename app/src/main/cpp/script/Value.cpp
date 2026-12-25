#include "Value.h"
#include <cmath>
#include <limits>

namespace infinite::script {
namespace {
cJSON* duplicate(const cJSON* value) {
    cJSON* copy = cJSON_Duplicate(value, true);
    if (!copy) throw std::bad_alloc();
    return copy;
}

cJSON* decimal(const std::string& text) {
    return cJSON_ParseExactNumbers(text.c_str(), text.size() + 1);
}
}

Value::Value(cJSON* value) : node(value, cJSON_Delete) {
    if (!value) throw std::bad_alloc();
}

Value::Value(const Value& parent, cJSON* value) : node(parent.node, value) {}

Value::Value(Json value) : Value(value.release()) {}
Value::Value() : Value(cJSON_CreateNull()) {}
Value::Value(bool value) : Value(cJSON_CreateBool(value)) {}
Value::Value(int value) : Value(cJSON_CreateNumber(value)) {}
Value::Value(unsigned value) : Value(cJSON_CreateNumber(value)) {}
Value::Value(int64_t value) : Value(decimal(std::to_string(value))) {}
Value::Value(uint64_t value) : Value(decimal(std::to_string(value))) {}
Value::Value(double value) : Value(cJSON_CreateNumber(value)) {}
Value::Value(std::string_view value) : Value(cJSON_CreateStringLength(value.data(), value.size())) {}

Value::Value(std::initializer_list<std::pair<std::string_view, Value>> fields) : Value(cJSON_CreateObject()) {
    for (const auto& [key, value] : fields) set(key, value);
}

Value Value::parse(const std::string& text) {
    cJSON* parsed = cJSON_ParseLengthAware(text.c_str(), text.size() + 1);
    if (!parsed) throw Error("script_json", "脚本 JSON 格式无效");
    return Value(parsed);
}

Value Value::object() { return Value(cJSON_CreateObject()); }

Value Value::array(std::initializer_list<Value> values) {
    Value result(cJSON_CreateArray());
    for (const Value& value : values) result.push_back(value);
    return result;
}

Value Value::copy() const { return Value(duplicate(get())); }

std::string Value::dump() const { return encode(get()); }

size_t Value::size() const {
    return static_cast<size_t>(cJSON_GetArraySize(get()));
}

bool Value::boolean() const {
    if (!cJSON_IsBool(get())) throw Error("script_argument", "脚本参数须为布尔值");
    return cJSON_IsTrue(get());
}

double Value::number() const {
    if (!is_number()) throw Error("script_argument", "脚本参数须为数值");
    return get()->valuedouble;
}

int Value::integer() const {
    const double value = number();
    if (!std::isfinite(value) || value < std::numeric_limits<int>::min() || value > std::numeric_limits<int>::max() ||
        std::floor(value) != value)
        throw Error("script_argument", "脚本参数须为整数");
    return static_cast<int>(value);
}

std::string Value::string() const {
    if (!is_string()) throw Error("script_argument", "脚本参数须为字符串");
    return {get()->valuestring, get()->valuestring_length};
}

bool Value::contains(std::string_view name) const {
    return cJSON_GetObjectItemLength(get(), name.data(), name.size()) != nullptr;
}

std::optional<Value> Value::find(std::string_view name) const {
    cJSON* item = cJSON_GetObjectItemLength(get(), name.data(), name.size());
    if (!item) return {};
    return Value(*this, item);
}

Value Value::at(std::string_view name) const {
    const std::optional<Value> item = find(name);
    if (!item) throw Error("script_argument", "脚本 JSON 字段缺失 " + std::string(name));
    return *item;
}

Value Value::at(size_t index) const {
    cJSON* item = cJSON_GetArrayItem(get(), static_cast<int>(index));
    if (!item) throw Error("script_argument", "脚本数组下标越界");
    return Value(*this, item);
}

void Value::erase(std::string_view name) {
    cJSON* item = cJSON_GetObjectItemLength(get(), name.data(), name.size());
    cJSON_Delete(cJSON_DetachItemViaPointer(node.get(), item));
}

void Value::set(std::string_view name, const Value& value) {
    Json child(duplicate(value.get()), cJSON_Delete);
    erase(name);
    if (!cJSON_AddItemToObjectLength(node.get(), name.data(), name.size(), child.get())) throw std::bad_alloc();
    child.release();
}

void Value::push_back(const Value& value) {
    Json child(duplicate(value.get()), cJSON_Delete);
    if (!cJSON_AddItemToArray(node.get(), child.get())) throw std::bad_alloc();
    child.release();
}

}
