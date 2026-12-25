#pragma once

#include "formats/Bdx.h"
#include "formats/IBuild.h"
#include "formats/Litematic.h"
#include "formats/Schematic.h"
#include <functional>
#include <variant>

namespace infinite::building {

class Document {
public:
    using Position = std::array<int32_t, 3>;
    struct Block {
        Position position;
        std::string identifier, states;
        uint16_t aux;
        bool native;
        bool operator==(const Block&) const = default;
    };
    static Document read(std::string_view extension, std::span<const uint8_t> bytes,
        const formats::Bdx::RuntimeLookup& runtime = {});
    std::vector<uint8_t> write() const;
    void visit(const std::function<void(const Block&)>& consumer) const;
    const std::string& format() const { return extension; }
    const std::string& name() const { return title; }
    size_t count() const { return blockCount; }
    Position minimum() const { return lower; }
    Position maximum() const { return upper; }

private:
    using Data = std::variant<formats::Bdx, formats::IBuild, formats::Schematic, formats::Litematic>;
    Data data;
    std::string extension, title;
    Position lower{}, upper{};
    size_t blockCount = 0;
};

}
