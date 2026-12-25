#pragma once

#include "FeatureRegistry.h"

namespace infinite::game {

class Startup;
class ToolGlowFeature {
public:
    static Feature descriptor();
    static void attach(Startup& game);
    static bool isTool(std::string_view identifier);
private:
    static bool ready(const Startup& game);
};

}
