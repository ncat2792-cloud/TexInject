#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace infinite::game {

struct Segment {
    uintptr_t begin;
    size_t size;
    uint32_t flags;
};

struct Import {
    std::string_view name;
    uintptr_t* slot;
};

class Image {
public:
    static Image minecraft();
    bool contains(uintptr_t address, size_t bytes, uint32_t flags = 4) const;
    uint32_t instruction(uintptr_t address) const;
    uintptr_t pointer(uintptr_t address) const;
    uintptr_t branch(uintptr_t address, bool link = true) const;
    uintptr_t pageAddress(uintptr_t page, uintptr_t consumer) const;
    std::vector<Import> imports() const;

    uintptr_t base = 0;
    uintptr_t dynamic = 0;
    size_t dynamicBytes = 0;
    std::vector<Segment> segments;
};

}
