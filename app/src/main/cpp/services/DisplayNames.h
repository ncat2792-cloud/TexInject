#pragma once

#include "core/Json.h"
#include <string>
#include <unordered_map>

namespace infinite {

class DisplayNames {
public:
    // Files arrive in vanilla-base/splits, then NetEase-base/splits order.
    DisplayNames(const cJSON& definitions, const cJSON& files);
    std::string item(const std::string& identifier, int aux) const;
    std::string block(const std::string& identifier, int aux) const;
    std::string entity(std::string identifier) const;

private:
    using Table = std::unordered_map<std::string, std::string>;
    struct Names { Table values, canonical, signature; };
    void index(Names& names) const;
    std::string canonical(std::string key) const;
    std::string alias(const char* table, const std::string& key) const;
    std::string variant(const char* table, const std::string& family, int state) const;
    std::string lookup(const std::string& key, bool block) const;
    std::string blockOrItem(const std::string& key) const;
    std::string localizedBlock(const std::string& key) const;
    std::string variantName(const std::string& raw, int aux) const;
    std::string blockKey(const std::string& identifier, bool aliases) const;
    std::string legacyItemKey(const std::string& key) const;
    Json rules;
    Names blocks, items, gameBlocks, gameItems;
    Table potionGroups, potions;
    Table entities, canonicalEntities;
};

}
