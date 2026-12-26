#include "Session.h"
#include "core/Json.h"

namespace infinite::auth {
namespace {

constexpr uint64_t localSessionId = 1;
constexpr uint32_t localCapabilities = scriptCapability;
constexpr const char* openBuiltinResourceKeyHex = "91c4e8a20b7f3d5618e2a94c70b5f13d";

}

Session::Session() = default;
Session::~Session() = default;

bool Session::authorized() const { return true; }

bool Session::authorized(uint32_t capability) const {
    return (capability & localCapabilities) == capability;
}

void Session::requireAuthorized(uint32_t capability) const {
    if (!authorized(capability)) throw Error("unsupported_operation", "当前版本不支持该能力");
}

ResourceGrant Session::resources(uint32_t capability) const {
    requireAuthorized(capability);
    ResourceGrant grant{};
    grant.session = localSessionId;
    grant.key = openBuiltinResourceKeyHex;
    return grant;
}

uint64_t Session::resourceGeneration() const { return localSessionId; }

void Session::publishResources(uint64_t expectedSession, const std::function<void()>& publish,
    uint32_t capability) const {
    requireAuthorized(capability);
    if (expectedSession != localSessionId) throw Error("session_mismatch", "本地资源会话状态不匹配");
    publish();
}

}
