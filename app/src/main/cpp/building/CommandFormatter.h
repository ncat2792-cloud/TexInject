#pragma once

#include <cstdint>
#include <cJSON.h>
#include <string>
#include <string_view>

namespace infinite::building {

std::string placementBlockArgument(std::string_view identifier, uint16_t auxiliary);
std::string observedBlockArgument(std::string_view identifier, const cJSON* states);

}
