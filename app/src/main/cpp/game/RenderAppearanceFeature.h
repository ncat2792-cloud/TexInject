#pragma once

#include "FeatureRegistry.h"

namespace infinite::game {

class RenderAppearanceFeature {
public:
    static Feature descriptor();
private:
    static Json clientSettings(const FeatureCall& call);
    static Json configureClient(const FeatureCall& call);
    static bool configurable(std::string_view id);
};

}
