#pragma once

#include "core/Json.h"
#include <initializer_list>
#include <optional>

namespace infinite::script {

class Value {
public:
    Value();
    Value(std::nullptr_t) : Value() {}
    Value(bool value);
    Value(int value);
    Value(unsigned value);
    Value(int64_t value);
    Value(uint64_t value);
    Value(double value);
    Value(const char* value) : Value(std::string_view(value)) {}
    Value(const std::string& value) : Value(std::string_view(value)) {}
    Value(std::string_view value);
    Value(std::initializer_list<std::pair<std::string_view, Value>> fields);
    explicit Value(Json value);

    static Value parse(const std::string& text);
    static Value object();
    static Value array(std::initializer_list<Value> values = {});
    Value copy() const;
    std::string dump() const;

    bool is_array() const { return cJSON_IsArray(get()); }
    bool is_object() const { return cJSON_IsObject(get()); }
    bool is_null() const { return cJSON_IsNull(get()); }
    bool is_string() const { return cJSON_IsString(get()); }
    bool is_number() const { return cJSON_IsNumber(get()); }
    size_t size() const;
    bool empty() const { return size() == 0; }
    bool boolean() const;
    double number() const;
    int integer() const;
    std::string string() const;
    bool contains(std::string_view name) const;
    std::optional<Value> find(std::string_view name) const;
    Value at(std::string_view name) const;
    Value at(size_t index) const;
    Value operator[](size_t index) const { return at(index); }
    Value operator[](std::string_view name) const { return at(name); }

    void erase(std::string_view name);
    void set(std::string_view name, const Value& value);
    void push_back(const Value& value);
    const cJSON* get() const { return node.get(); }

private:
    explicit Value(cJSON* value);
    Value(const Value& parent, cJSON* value);
    std::shared_ptr<cJSON> node;
};

inline std::string argument(const Value& arguments, size_t index) {
    return arguments.at(index).string();
}

}
