#pragma once

#include "Json.h"
#include "game/FeatureRegistry.h"
#include "platform/auth/Session.h"
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace infinite {

class Runtime;

struct QueryRoute {
    std::string_view id, name;
    ControlAccess access;
    Json (*handle)(Runtime&, std::string_view);
    bool prefix = false;
};

struct ActionCall {
    const std::string& name;
    const cJSON* args;
    game::FeatureBuffers buffers;
};

struct ActionRoute {
    std::string_view id, name;
    ControlAccess access;
    Json (*handle)(Runtime&, const ActionCall&);
    bool (*matches)(std::string_view) = nullptr;
    bool binary = false;
};

class EditionServices {
public:
    virtual ~EditionServices() = default;
    virtual std::string_view name() const = 0;
    virtual std::string configSignature(const cJSON* config) const = 0;
    virtual std::shared_ptr<auth::Session> session() = 0;
    virtual void admit(ControlAccess access) = 0;
    virtual std::span<const QueryRoute> queries() const = 0;
    virtual std::span<const ActionRoute> actions() const = 0;
    virtual std::string resolveWebUiUrl(const std::function<void()>& checkpoint) const = 0;
};

std::shared_ptr<EditionServices> createEditionServices(const std::string& cacheDirectory, const cJSON* config);

}
