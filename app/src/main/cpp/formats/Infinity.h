#pragma once

#include "IBuild.h"

namespace infinite::formats {

const std::string& infinityFormatKey();
IBuild readInfinity(std::span<const uint8_t> source);
std::vector<uint8_t> writeInfinity(const IBuild& document);

}
