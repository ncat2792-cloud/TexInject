#pragma once

#include "Api.h"
#include "Engine.h"
#include "game/CameraSnapshot.h"
#include "game/PlayerEnvironment.h"
#include "platform/net/HttpClient.h"
#include "core/WorldGeometry.h"
#include "services/ScriptQueries.h"
#include <map>
#include <thread>

namespace infinite::script {

void activateScriptLabels();

class Scripts {
public:
    using Shared = std::function<Json(const std::string&, const cJSON*)>;
    Scripts(std::filesystem::path directory, std::function<bool()> authorized, Shared shared,
        std::filesystem::path sourceDirectory = {});
    ~Scripts();
    Json status();
    Json events();
    Json screen(std::string_view since);
    bool drawingWorld() const { return worldBatches.load() > 0; }
    std::vector<uint64_t> drawingEntityKeys(uint64_t revision);
    bool watchingInventory() const { return inventoryReaders.load() > 0; }
    bool watchingHotbar() const { return hotbarReaders.load() > 0; }
    void renderWorld(uint64_t revision, const game::CameraSnapshot::View& camera,
        const std::array<int, 4>& viewport, const std::array<int, 2>& surface,
        const std::optional<game::PlayerEnvironment::Anchor>& player, std::vector<render::Primitive>& output,
        std::span<const game::PlayerEnvironment::EntityAnchor> entities);
    void clearProjectedLabels();
    void drawingFailed(const Error& error);
    Json beginImport();
    Json sources();
    Json installSource(const std::string& ticket, const std::string& name);
    void cancelImport(const std::string& ticket);
    Json install(const std::string& ticket, const std::string& name, const std::filesystem::path& source);
    Json download(const std::string& ticket, const std::string& name, const std::string& url);
    bool start(const std::string& name);
    bool stop(const std::string& name);
    bool remove(const std::string& name);
    void close();
private:
    struct WorldLabel {
        std::array<double, 3> point;
        uint64_t anchor;
        double size;
        uint32_t color;
        std::string text;
    };
    struct ScreenBatch {
        std::string world, rows;
        std::vector<render::Primitive> geometry;
        std::vector<WorldLabel> labels;
        uint64_t anchor = 0;
        std::string projected;
        std::chrono::steady_clock::time_point projectedAt{};
        std::chrono::steady_clock::time_point submitted{}, deadline{};
        bool worldSpace() const { return !geometry.empty() || !labels.empty(); }
    };
    struct Run {
        ScreenBatch labels, drawing;
        unsigned inventoryReaders = 0;
        bool inventoryWrites = false;
        bool chestWrites = false;
        bool playerActionWrites = false;
        unsigned hotbarReaders = 0;
        std::shared_ptr<Engine> engine;
        std::string phase = "running", error, log, owner;
        std::thread worker;
        ~Run() { if (worker.joinable()) worker.join(); }
    };
    Value updateScreen(Run& run, const std::string& name, const Value& args);
    void clearScreen(ScreenBatch& batch);
    void clearScreen(Run& run);
    uint64_t screenVersion = 0;
    std::atomic<unsigned> worldBatches{0};
    std::atomic<unsigned> inventoryReaders{0};
    std::atomic<unsigned> hotbarReaders{0};
    static bool filename(const std::string& name);
    std::vector<std::filesystem::path> files() const;
    Json publish(const std::string& ticket, const std::string& name, std::string bytes);
    void checkImport(const std::string& ticket);
    void failImport(const std::string& ticket, const std::string& error);
    void execute(Run& run, const std::string& name, const std::string& source);
    Value call(Run& run, const std::string& name, const Value& args);
    std::filesystem::path directory;
    std::filesystem::path sourceDirectory;
    std::function<bool()> authorized;
    Shared shared;
    std::mutex mutex;
    std::map<std::string, std::unique_ptr<Run>> runs;
    ScriptQueries queries;
    std::vector<std::pair<std::string, int>> toasts;
    bool hudChanged = false;
    std::string importTicket, importState = "idle", importDetail;
    uint64_t sequence = 0;
};

}
