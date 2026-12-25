#pragma once

#include "core/WorldGeometry.h"
#include "services/Trajectory.h"
#include <vector>

namespace infinite::render {
void trajectoryGeometry(const trajectory::Path& path, uint32_t color, int glow, int width, int marker,
    std::vector<Primitive>& output);
}
