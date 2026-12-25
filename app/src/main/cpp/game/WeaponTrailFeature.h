#pragma once

#include "FeatureRegistry.h"

namespace infinite::game {

class Startup;

class WeaponTrailFeature {
public:
    static Feature descriptor();

private:
    static bool ready(const Startup& game);
};

}
