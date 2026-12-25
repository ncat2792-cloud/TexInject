#pragma once

#include "FeatureRegistry.h"

namespace infinite::game {

class Startup;

class ItemRenderAnimationFeature {
public:
    static void attach(Startup& game);
    static Feature dropped();
    static Feature firstPerson();
};

}
