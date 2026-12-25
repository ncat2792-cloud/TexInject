#pragma once

#include "FeatureRegistry.h"
#include <mutex>

namespace infinite::game {

class ItemInfoHud {
public:
    static Feature descriptor();
    Json status(bool ready) const;
    Json toggle(bool ready);
    Json setEnabled(bool ready, bool enabled);
    bool enabled() const;
    void reset(bool session);

private:
    Json statusLocked(bool ready) const;
    mutable std::mutex mutex;
    bool active = false;
};

}
