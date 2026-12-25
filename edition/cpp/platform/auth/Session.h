#pragma once

#include "core/Json.h"
#include "platform/crypto/Crypto.h"
#include <cstdint>
#include <functional>
#include <string>

namespace infinite::auth {

inline constexpr const char* clientVersion = "4.2.1";
inline constexpr uint32_t scriptCapability = 2;

struct ResourceGrant {
    uint64_t session = 1;
    std::string key;
    ~ResourceGrant() { crypto::erase(key); }
};

class Session {
public:
    Session();
    ~Session();

    bool authorized() const;
    bool authorized(uint32_t capability) const;
    void requireAuthorized(uint32_t capability = 0) const;
    ResourceGrant resources(uint32_t capability = 0) const;
    uint64_t resourceGeneration() const;
    void publishResources(uint64_t expectedSession, const std::function<void()>& publish,
        uint32_t capability = 0) const;
};

}
