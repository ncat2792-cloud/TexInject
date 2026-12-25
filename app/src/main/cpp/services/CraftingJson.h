#pragma once

#include "Crafting.h"

namespace infinite::crafting {

Json array();
void append(cJSON& array, Json item);
void set(cJSON& object, const char* field, Json value);
void set(cJSON& object, const char* field, const std::string& value);
void setNumber(cJSON& object, const char* field, int64_t value);
void setBool(cJSON& object, const char* field, bool value);
Json rejected(const std::string& error);
Json itemJson(const Crafting::Item& item);
bool matches(const Crafting::Item& wanted, const Crafting::Item& actual);

}
