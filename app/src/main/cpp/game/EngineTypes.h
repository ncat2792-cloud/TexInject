#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace infinite::game {

template<class T>
T field(const void* object, size_t offset) {
    T result;
    std::memcpy(&result, static_cast<const unsigned char*>(object) + offset, sizeof(result));
    return result;
}

// The game's libc++ string has a trivial 24-byte X8 return carrier.
struct alignas(8) EngineString { std::array<unsigned char, 24> bytes{}; };
static_assert(sizeof(EngineString) == 24);

inline std::string_view stringView(const void* value) {
    const auto size = field<uint8_t>(value, 0);
    if (!(size & 1))
        return {static_cast<const char*>(value) + 1, static_cast<size_t>(size >> 1)};
    return {field<const char*>(value, 16), field<size_t>(value, 8)};
}

inline std::string_view stringView(const EngineString& value) {
    return stringView(&value);
}

class EngineText {
public:
    EngineText(uintptr_t initialize, uintptr_t release, std::string_view text) : release(release) {
        reinterpret_cast<void(*)(void*, const char*, size_t)>(initialize)(&value, text.data(), text.size());
    }
    ~EngineText() {
        if (value.bytes[0] & 1) reinterpret_cast<void(*)(void*)>(release)(field<void*>(&value, 16));
    }
    EngineText(const EngineText&) = delete;
    EngineText& operator=(const EngineText&) = delete;
    EngineString value;
private:
    uintptr_t release;
};

// Native unique_ptr return ABI. The receiving engine call owns destruction.
struct EngineSelection {
    void* value = nullptr;
    EngineSelection() = default;
    EngineSelection(const EngineSelection&) = delete;
    EngineSelection(EngineSelection&& other) noexcept : value(other.value) { other.value = nullptr; }
    ~EngineSelection() {}
};
static_assert(sizeof(EngineSelection) == 8);

// AAPCS64 returns this UUID value in X0/X1.
struct EngineUuid {
    uint64_t first = 0, second = 0;
    bool operator==(const EngineUuid&) const = default;
};
static_assert(sizeof(EngineUuid) == 16);

}
