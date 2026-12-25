#pragma once

#include "FeatureRegistry.h"

namespace infinite::game {

class Startup;

class BarrelRollFeature {
public:
    static Feature descriptor();

private:
    static bool ready(const Startup& game);
};

}
