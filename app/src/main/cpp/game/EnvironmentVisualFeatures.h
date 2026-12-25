#pragma once

#include "FeatureRegistry.h"

namespace infinite::game {

class Startup;

class EnvironmentVisualFeatures {
public:
    static Feature weather();
    static Feature caustics();

private:
    static bool weatherReady(const Startup& game);
    static bool causticsReady(const Startup& game);
    static void scanWeatherColumns(Startup& game, void* player, void* client, uint64_t world);
    static void scanCausticsColumns(Startup& game, void* player, void* client, uint64_t world);
};

}
