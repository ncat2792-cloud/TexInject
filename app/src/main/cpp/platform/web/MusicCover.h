#pragma once

#include "platform/auth/Session.h"
#include <mutex>

namespace infinite::web {

class MusicCover {
public:
    explicit MusicCover(auth::Session& session) : session(session) {}
    Json select(std::string url);
    Json fetch(const std::string& ticket);
    void cancel();
private:
    auth::Session& session;
    std::mutex state;
    uint64_t revision = 0;
    uint64_t generation = 0;
    std::string url;
};

}
