#pragma once

#include "BlockMapper.h"
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace infinite::building {

struct Placement {
    Document::Position position;
    std::string argument;
    BlockMapper::Phase phase;
};

std::vector<Placement> placementPlan(const Document& document, const BlockMapper& mapper,
    Document::Position origin);
std::vector<std::string> compilePlacementCommands(std::span<const Placement> placements);
std::vector<std::string> compileRegionCommands(std::span<const Placement> placements);
std::vector<std::string> placementCommands(const Document& document, const BlockMapper& mapper,
    Document::Position origin);
std::vector<std::string> undoCommands(std::span<const Placement> placements,
    std::span<const std::string> originalArguments);

}
