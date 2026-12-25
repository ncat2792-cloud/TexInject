#pragma once

#include "core/ControlAccess.h"
#include "core/Json.h"
#include "render/WorldBatch.h"
#include <functional>
#include <span>
#include <vector>

namespace infinite { class DisplayNames; }

namespace infinite::game {

class Startup;
using LoadNames = std::function<std::shared_ptr<const DisplayNames>()>;

struct FeatureBuffers {
    std::span<const uint8_t> input;
    std::string* output = nullptr;
};

enum class FeatureReset { Session, Pause, World };

struct FeatureCall {
    Startup& game;
    std::string_view name;
    const cJSON* args;
    const LoadNames& loadNames;
    FeatureBuffers buffers;
};

struct FeatureCommand {
    std::string_view name;
    ControlAccess access;
    Json (*invoke)(const FeatureCall&);
    bool binary = false;
    bool internal = false;
};

struct FeatureRender {
    const CameraSnapshot::View& view;
    const render::WorldBatch::Viewport& viewport;
    uint64_t world;
};

struct Feature {
    std::string_view id;
    const char* title;
    const char* category;
    std::vector<FeatureCommand> queries;
    std::vector<FeatureCommand> actions;
    Json (*settings)() = nullptr;
    bool settingsPersistedByFeature = false;
    void (*restoreSettings)(Startup&, const cJSON&) = nullptr;
    void (*reset)(Startup&, FeatureReset) = nullptr;
    void (*tick)(Startup&, void*) = nullptr;
    bool (*renders)(const Startup&) = nullptr;
    void (*render)(Startup&, const FeatureRender&) = nullptr;
    std::string_view scriptToggle{};
    std::string_view eventType{};
    Json (*events)(Startup&, const cJSON&) = nullptr;
    void (*postprocess)(Startup&, const FeatureRender&) = nullptr;
};

class FeatureRegistry {
public:
    static std::span<const Feature> all();
    static const Feature* find(std::string_view id);
    static const Feature* scriptToggle(std::string_view name);
    static Json events(Startup& game, const cJSON& arguments);
    static const FeatureCommand& command(const Feature& feature, std::string_view name, bool action);
    static Json descriptors();
    static Json enabledStates(Startup& game, const LoadNames& loadNames);
    static void restoreSettings(Startup& game, const cJSON& settings, const LoadNames& loadNames);
    static void reset(Startup& game, FeatureReset reason);
    static void tick(Startup& game, void* client);
    static bool renders(const Startup& game);
    static void postprocess(Startup& game, const FeatureRender& frame);
    static void render(Startup& game, const FeatureRender& frame);
};

}

