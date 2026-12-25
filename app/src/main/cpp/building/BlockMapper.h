#pragma once

#include "Document.h"
#include "core/Json.h"
#include <map>
#include <set>

namespace infinite::building {

class BlockMapper {
public:
    enum class Phase { Clear, Structure, Gravity, Attachment, Fluid, DependentAttachment };
    struct Spec {
        std::string identifier;
        uint16_t aux = 0;
        Phase phase = Phase::Structure;
        bool stateful = false;
        std::string warning;
    };
    explicit BlockMapper(const cJSON& data);
    Spec map(const Document::Block& block) const;
    static Phase phase(std::string_view leaf);

private:
    using Properties = std::map<std::string, std::string>;
    struct Alias { std::string identifier; uint16_t aux; };
    struct Slab { std::string identifier, doubleIdentifier; uint16_t aux, top; };
    static Properties properties(const Document::Block& block);
    static void allowed(const Properties& properties, std::initializer_list<std::string_view> keys);
    static bool flag(const Properties& properties, const char* key, bool initial = false);
    static unsigned number(const Properties& properties, const char* key, unsigned minimum, unsigned maximum);
    static unsigned choice(const Properties& properties, const char* key, std::initializer_list<std::string_view> values);
    static unsigned nativeDirection(const Properties& properties);
    [[noreturn]] static void unsupported(std::string_view message);
    Spec legacy(uint16_t id, uint16_t auxiliary) const;
    Spec java(std::string leaf, const Properties& properties) const;
    Spec native(std::string leaf, const Properties& properties, uint16_t auxiliary) const;
    Spec wood(std::string_view leaf, const Properties& properties) const;
    Spec slab(std::string_view leaf, const Properties& properties) const;
    std::set<std::string, std::less<>> names;
    std::set<std::string, std::less<>> statefulNames;
    std::map<uint16_t, std::string> legacyNames;
    std::map<std::string, Alias, std::less<>> aliases;
    std::map<std::string, Slab, std::less<>> slabs;
};

}
