#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace infinite::formats {

std::vector<uint8_t> decodeBrotli(std::span<const uint8_t> source, size_t limit, const char* errorCode);
std::vector<uint8_t> encodeBrotli(std::span<const uint8_t> source, const char* errorCode);

}
