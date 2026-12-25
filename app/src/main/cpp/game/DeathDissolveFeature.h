#pragma once

#include "FeatureRegistry.h"

namespace infinite::game {

class DeathDissolveFeature {
public:
    static Feature descriptor();

private:
    static bool ready(const Startup& game);
};

}
