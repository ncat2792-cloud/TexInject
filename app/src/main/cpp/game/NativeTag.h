#pragma once

#include "EngineTypes.h"
#include "generated/Layout.h"
#include <algorithm>
#include <cassert>
#include <optional>
#include <utility>
#include <vector>

namespace infinite::game {

// A view borrows its owner's native tag storage for the current game update.
struct NativeTag {
    const void* value;
    const std::array<uintptr_t, 12>& tables;
    bool is(size_t type) const { return value && field<uintptr_t>(value, 0) == tables[type]; }
    NativeTag member(std::string_view key) const {
        const void* node = is(10) ? field<const void*>(value, abi::NativeTag_compoundRoot) : nullptr;
        while (node) {
            const auto name = stringView(static_cast<const unsigned char*>(node) + abi::NativeTag_nodeKey);
            const auto comparison = key.compare(name);
            if (!comparison) return {static_cast<const unsigned char*>(node) + abi::NativeTag_nodeValue, tables};
            node = field<const void*>(node, comparison < 0 ? abi::NativeTag_nodeLeft : abi::NativeTag_nodeRight);
        }
        return {nullptr, tables};
    }
    NativeTag memberIgnoringCase(std::string_view key, bool* ambiguous = nullptr) const {
        const unsigned char* match = nullptr;
        bool stopped = false;
        if (is(10)) {
            const void* root = field<const void*>(value, abi::NativeTag_compoundRoot);
            stopped = findMember(root, key, match, ambiguous != nullptr);
        }
        if (ambiguous) *ambiguous = stopped;
        return {match, tables};
    }
    std::optional<int64_t> integer() const {
        if (is(1)) return field<int8_t>(value, abi::NativeTag_payload);
        if (is(2)) return field<int16_t>(value, abi::NativeTag_payload);
        if (is(3)) return field<int32_t>(value, abi::NativeTag_payload);
        if (is(4)) return field<int64_t>(value, abi::NativeTag_payload);
        return {};
    }
    std::optional<double> number() const {
        if (!value) return {};
        const auto table = field<uintptr_t>(value, 0);
        const auto found = std::find(tables.begin() + 1, tables.begin() + 7, table);
        switch (found - tables.begin()) {
        case 1: return field<int8_t>(value, abi::NativeTag_payload);
        case 2: return field<int16_t>(value, abi::NativeTag_payload);
        case 3: return field<int32_t>(value, abi::NativeTag_payload);
        case 4: return double(field<int64_t>(value, abi::NativeTag_payload));
        case 5: return field<float>(value, abi::NativeTag_payload);
        case 6: return field<double>(value, abi::NativeTag_payload);
        default: return {};
        }
    }
    std::optional<std::string_view> text() const {
        if (!is(8)) return {};
        return stringView(static_cast<const unsigned char*>(value) + abi::NativeTag_payload);
    }
    size_t size() const {
        const auto begin = field<uintptr_t>(value, abi::NativeTag_vectorBegin);
        const auto end = field<uintptr_t>(value, abi::NativeTag_vectorEnd);
        return (end - begin) / (is(11) ? sizeof(int32_t) : sizeof(void*));
    }
    std::string_view byteArray() const {
        assert(is(7));
        const uintptr_t begin = field<uintptr_t>(value, abi::NativeTag_vectorBegin);
        const uintptr_t end = field<uintptr_t>(value, abi::NativeTag_vectorEnd);
        if (begin == end) return {};
        return {reinterpret_cast<const char*>(begin), end - begin};
    }
    int32_t intArrayElement(size_t index) const {
        assert(is(11));
        assert(index < size());
        const auto* begin = field<const unsigned char*>(value, abi::NativeTag_vectorBegin);
        return field<int32_t>(begin, index * sizeof(int32_t));
    }
    NativeTag element(size_t index) const {
        assert(is(9));
        assert(index < size());
        const auto* begin = field<const void*>(value, abi::NativeTag_vectorBegin);
        return {field<const void*>(begin, index * sizeof(void*)), tables};
    }
    std::vector<std::pair<std::string_view, const void*>> members() const {
        assert(is(10));
        std::vector<std::pair<std::string_view, const void*>> result;
        const size_t count = field<size_t>(value, abi::NativeTag_compoundSize);
        result.reserve(count);
        collectMembers(field<const void*>(value, abi::NativeTag_compoundRoot), result);
        assert(result.size() == count);
        return result;
    }

private:
    static void collectMembers(const void* node, std::vector<std::pair<std::string_view, const void*>>& result) {
        if (!node) return;
        collectMembers(field<const void*>(node, abi::NativeTag_nodeLeft), result);
        const unsigned char* bytes = static_cast<const unsigned char*>(node);
        result.emplace_back(stringView(bytes + abi::NativeTag_nodeKey), bytes + abi::NativeTag_nodeValue);
        collectMembers(field<const void*>(node, abi::NativeTag_nodeRight), result);
    }
    static unsigned char lowerAscii(unsigned char value) {
        if (value >= 'A' && value <= 'Z') return value + ('a' - 'A');
        return value;
    }
    static bool findMember(const void* node, std::string_view key, const unsigned char*& match, bool unique) {
        if (!node) return false;
        const void* left = field<const void*>(node, abi::NativeTag_nodeLeft);
        if (findMember(left, key, match, unique)) return true;
        const unsigned char* bytes = static_cast<const unsigned char*>(node);
        const std::string_view name = stringView(bytes + abi::NativeTag_nodeKey);
        if (std::equal(key.begin(), key.end(), name.begin(), name.end(),
                [](char a, char b) { return lowerAscii(a) == lowerAscii(b); })) {
            if (match) return true;
            match = bytes + abi::NativeTag_nodeValue;
            if (!unique) return true;
        }
        const void* right = field<const void*>(node, abi::NativeTag_nodeRight);
        return findMember(right, key, match, unique);
    }
};

}
