#include "Scripts.h"
#include "services/BlockQueries.h"
#include "services/InventorySnapshot.h"
#include "services/Crafting.h"
#include "services/ChestMemory.h"
#include "services/StructureSearch.h"
#include "platform/crypto/Crypto.h"
#include <algorithm>
#include <cassert>

namespace infinite::script {
namespace fs = std::filesystem;
namespace {
constexpr size_t sourceLimit = 256 * 1024;
constexpr size_t entityNameLimit = 256;
constexpr size_t blockNameLimit = 160;
bool active(const std::string& phase) { return phase == "running" || phase == "stopping"; }
void setText(cJSON* item, const char* key, const std::string& text) {
    cJSON_AddItemToObject(item, key, cJSON_CreateRaw(Value(text).dump().c_str()));
}
}

Scripts::Scripts(fs::path directory, std::function<bool()> authorized, Shared shared, fs::path sourceDirectory)
    : directory(fs::weakly_canonical(directory.parent_path()) / directory.filename()),
      sourceDirectory(std::move(sourceDirectory)), authorized(std::move(authorized)), shared(std::move(shared)) {
    createDirectoryTree(this->directory);
    for (const auto& entry : fs::directory_iterator(this->directory))
        if (entry.path().filename().string().starts_with(".infinitecz-fs-write-")) fs::remove(entry.path());
}

Scripts::~Scripts() {
    close();
    // Workers publish their final state through mutex before their owning Run is destroyed.
    for (auto& [name, run] : runs) if (run->worker.joinable()) run->worker.join();
}

bool Scripts::filename(const std::string& name) {
    if (name.size() < 4 || !validUtf8(name) || textLength(name) > 100 || name.front() == '.' ||
        name.find_first_of("/\\:") != std::string::npos ||
        std::any_of(name.begin(), name.end(), [](unsigned char c) { return c < 32 || c == 127; })) return false;
    for (size_t i = 1; i < name.size(); ++i)
        if (static_cast<unsigned char>(name[i - 1]) == 0xc2 &&
            static_cast<unsigned char>(name[i]) >= 0x80 && static_cast<unsigned char>(name[i]) <= 0x9f) return false;
    const auto suffix = name.substr(name.size() - 3);
    return suffix == ".js" || suffix == ".JS" || suffix == ".Js" || suffix == ".jS";
}

std::vector<fs::path> Scripts::files() const {
    std::vector<fs::path> result;
    for (const auto& entry : fs::directory_iterator(directory))
        if (filename(entry.path().filename().string()) && fs::is_regular_file(entry.symlink_status())) result.push_back(entry.path());
    std::sort(result.begin(), result.end());
    return result;
}

Json Scripts::status() {
    std::lock_guard lock(mutex);
    auto result = object();
    auto* list = cJSON_AddArrayToObject(result.get(), "scripts");
    for (const auto& path : files()) {
        const auto name = path.filename().string();
        const auto found = runs.find(name);
        auto item = object();
        setString(item.get(), "name", name);
        cJSON_AddNumberToObject(item.get(), "bytes", fs::file_size(path));
        setString(item.get(), "state", found == runs.end() ? "idle" : found->second->phase);
        setText(item.get(), "error", found == runs.end() ? "" : found->second->error);
        setText(item.get(), "log", found == runs.end() ? "" : found->second->log);
        cJSON_AddItemToArray(list, item.release());
    }
    setString(result.get(), "importState", importState);
    setString(result.get(), "importDetail", importDetail);
    return result;
}

Json Scripts::events() {
    std::lock_guard lock(mutex);
    auto result = object();
    auto* list = cJSON_AddArrayToObject(result.get(), "events");
    for (const auto& [message, duration] : toasts) {
        auto item = object();
        setText(item.get(), "message", message);
        cJSON_AddNumberToObject(item.get(), "duration", duration);
        cJSON_AddItemToArray(list, item.release());
    }
    toasts.clear();
    cJSON_AddBoolToObject(result.get(), "hudChanged", hudChanged);
    hudChanged = false;
    return result;
}

Json Scripts::beginImport() {
    std::lock_guard lock(mutex);
    if (!importTicket.empty()) throw Error("script_busy", "已有脚本导入任务");
    importTicket = crypto::hex(crypto::random(16));
    importState = "picking"; importDetail.clear();
    auto result = object();
    setString(result.get(), "ticket", importTicket);
    return result;
}

Json Scripts::sources() {
    if (sourceDirectory.empty()) throw Error("script_source", "外部存储不可用");
    createDirectoryTree(sourceDirectory);
    std::vector<fs::path> paths;
    for (const auto& entry : fs::directory_iterator(sourceDirectory))
        if (filename(entry.path().filename().string()) && fs::is_regular_file(entry.symlink_status())) paths.push_back(entry.path());
    std::sort(paths.begin(), paths.end());
    auto result = object();
    setString(result.get(), "directory", sourceDirectory.string());
    auto* list = cJSON_AddArrayToObject(result.get(), "files");
    for (const auto& path : paths) {
        auto item = object();
        setString(item.get(), "name", path.filename().string());
        cJSON_AddNumberToObject(item.get(), "bytes", fs::file_size(path));
        cJSON_AddItemToArray(list, item.release());
    }
    return result;
}

Json Scripts::installSource(const std::string& ticket, const std::string& name) {
    try {
        checkImport(ticket);
        if (!filename(name)) throw Error("script_name", "无效的脚本文件名");
        if (sourceDirectory.empty()) throw Error("script_source", "外部存储不可用");
        createDirectoryTree(sourceDirectory);
        const auto source = sourceDirectory / name;
        if (!fs::is_regular_file(fs::symlink_status(source))) throw Error("script_source", "脚本不存在或不是普通文件");
        return publish(ticket, name, readFile(source, sourceLimit));
    } catch (const std::exception& error) { failImport(ticket, error.what()); throw; }
}

void Scripts::cancelImport(const std::string& ticket) {
    std::lock_guard lock(mutex);
    if (importTicket != ticket) return;
    importTicket.clear(); importState = "cancelled"; importDetail.clear();
}

void Scripts::checkImport(const std::string& ticket) {
    if (!authorized()) throw Error("unauthorized", "脚本授权已失效");
    std::lock_guard lock(mutex);
    if (ticket.empty() || importTicket != ticket) throw Error("cancelled", "脚本导入已取消");
}

Json Scripts::publish(const std::string& ticket, const std::string& name, std::string bytes) {
    if (!filename(name)) throw Error("script_name", "请选择有文件名的 .js 文件");
    if (bytes.size() > sourceLimit || !validUtf8(bytes) || blank(bytes))
        throw Error("script_source", "脚本必须是非空 UTF-8 文本，最大 256 KiB");
    std::lock_guard lock(mutex);
    if (ticket.empty() || importTicket != ticket) throw Error("cancelled", "脚本导入已取消");
    if (!authorized()) throw Error("unauthorized", "脚本授权已失效");
    const auto found = runs.find(name);
    if (found != runs.end() && active(found->second->phase)) throw Error("script_busy", "请先停止运行中的同名脚本");
    const auto target = directory / name;
    if (!fs::exists(target) && files().size() >= 32) throw Error("script_quota", "最多保存 32 个脚本");
    publishFile(target, bytes);
    importTicket.clear(); importState = "imported"; importDetail = name;
    auto result = object(); setString(result.get(), "name", name); return result;
}

Json Scripts::install(const std::string& ticket, const std::string& name, const fs::path& source) {
    try {
        checkImport(ticket);
        return publish(ticket, name, readFile(source, sourceLimit));
    } catch (const std::exception& error) { failImport(ticket, error.what()); throw; }
}

Json Scripts::download(const std::string& ticket, const std::string& name, const std::string& url) {
    try {
        checkImport(ticket);
        net::RequestOptions options;
        options.requireHttps = true; options.maximumBodySize = sourceLimit;
        options.readTimeout = std::chrono::seconds(10);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        const auto response = net::HttpClient{}.get(url, options, [&] {
            checkImport(ticket);
            if (std::chrono::steady_clock::now() >= deadline) throw Error("script_timeout", "脚本下载超时");
        });
        if (response.status != 200) throw Error("script_http", "HTTP " + std::to_string(response.status));
        return publish(ticket, name, response.body);
    } catch (const std::exception& error) { failImport(ticket, error.what()); throw; }
}

void Scripts::failImport(const std::string& ticket, const std::string& error) {
    std::lock_guard lock(mutex);
    if (importTicket != ticket) return;
    importTicket.clear();
    importState = "error";
    importDetail = truncateText(error, 300);
}

bool Scripts::start(const std::string& name) {
    if (!filename(name)) return false;
    if (!authorized()) throw Error("unauthorized", "脚本授权已失效");
    std::lock_guard lock(mutex);
    const auto path = directory / name;
    if (!fs::is_regular_file(fs::symlink_status(path))) return false;
    const auto found = runs.find(name);
    if (found != runs.end() && active(found->second->phase)) return false;
    if (std::count_if(runs.begin(), runs.end(), [](const auto& pair) { return active(pair.second->phase); }) >= 4) return false;
    const auto source = readFile(path, sourceLimit);
    auto run = std::make_unique<Run>();
    auto* pointer = run.get();
    run->owner = "local-js-" + std::to_string(++sequence);
    runs[name] = std::move(run);
    try { pointer->worker = std::thread([this, pointer, name, source] { execute(*pointer, name, source); }); }
    catch (...) { pointer->phase = "error"; pointer->error = "无法启动脚本线程"; throw; }
    return true;
}

void Scripts::execute(Run& run, const std::string& name, const std::string& source) {
    std::string error;
    try {
        Api api(directory, name, [&](const auto& method, const auto& args) { return call(run, method, args); },
            [&](std::string message) { std::lock_guard lock(mutex); run.log = std::move(message); });
        auto engine = std::make_shared<Engine>([&](const auto& args) { return api.call(args); }, authorized);
        {
            std::lock_guard lock(mutex);
            run.engine = engine;
            if (run.phase == "stopping") engine->stop();
        }
        error = engine->execute(source, name);
    } catch (const std::exception& failure) { error = failure.what(); }
    inventoryReaders -= run.inventoryReaders;
    hotbarReaders -= run.hotbarReaders;
    if (run.inventoryWrites) {
        Json request = object();
        setString(request.get(), "owner", run.owner);
        shared("$inventoryRetire", request.get());
    }
    if (run.chestWrites) {
        Json request = object();
        setString(request.get(), "owner", run.owner);
        shared("$chestRetire", request.get());
    }
    if (run.playerActionWrites) {
        Json request = object();
        setString(request.get(), "owner", run.owner);
        shared("$playerActionRetire", request.get());
    }
    queries.close(run.owner);
    std::lock_guard lock(mutex);
    clearScreen(run);
    const bool cancelled = run.phase == "stopping";
    run.phase = cancelled ? "stopped" : error.empty() ? "finished" : "error";
    run.error = cancelled ? "" : truncateText(error, 500);
    run.engine.reset();
}

Value Scripts::call(Run& run, const std::string& name, const Value& args) {
    if (name == "$hotbarWatch") {
        if (args.at(1).boolean()) {
            ++run.hotbarReaders;
            ++hotbarReaders;
        } else {
            assert(run.hotbarReaders > 0);
            --run.hotbarReaders;
            --hotbarReaders;
        }
        return nullptr;
    }
    if (name == "$inventoryWrite" || name == "$chestPager" || name == "$playerAction") {
        Json request = parse(argument(args, 1));
        if (!cJSON_IsObject(request.get())) throw Error("script_argument", "脚本操作参数必须是对象");
        cJSON_DeleteItemFromObjectCaseSensitive(request.get(), "owner");
        setString(request.get(), "owner", run.owner);
        if (name == "$inventoryWrite") run.inventoryWrites = true;
        else if (name == "$chestPager") run.chestWrites = true;
        else run.playerActionWrites = true;
        return Value(shared(name, request.get()));
    }
    if (name == "$building" || name == "$rankTools") {
        const Json request = parse(argument(args, 1));
        if (!cJSON_IsObject(request.get())) throw Error("script_argument", "脚本操作参数必须是对象");
        return Value(shared(name, request.get()));
    }
    if (name == "readChestPagerStatus" || name == "listChestPagerPages" || name == "readChestPagerPage" ||
        name == "readChestPagerWindow" || name == "readChestPagerInventory") {
        Json request = object();
        setString(request.get(), "owner", run.owner);
        std::string command = "status";
        if (name == "listChestPagerPages") command = "pages";
        if (name == "readChestPagerPage" || name == "readChestPagerWindow") {
            command = name == "readChestPagerPage" ? "page" : "window";
            cJSON_AddNumberToObject(request.get(), name == "readChestPagerPage" ? "index" : "first", args.at(1).integer());
            setString(request.get(), "session", argument(args, 2));
        }
        if (name == "readChestPagerInventory") {
            command = "inventory";
            setString(request.get(), "session", argument(args, 1));
        }
        setString(request.get(), "command", command);
        return encode(shared("$chestPager", request.get()).get());
    }
    if (name == "activateScriptLabels") {
        activateScriptLabels();
        return true;
    }
    if (name == "$labels" || name == "$drawing") return updateScreen(run, name, args);
    if (name == "$inventoryWatch") {
        if (args.at(1).boolean()) {
            ++run.inventoryReaders;
            ++inventoryReaders;
        } else {
            assert(run.inventoryReaders > 0);
            --run.inventoryReaders;
            --inventoryReaders;
        }
        return nullptr;
    }
    if (name == "getRuntimeVersion") return "4.2.1";
    if (name == "showScriptToast") {
        const auto duration = args[2].integer();
        const auto message = argument(args, 1);
        if (duration < 0 || duration > 60000 || message.size() > 4096) throw Error("script_argument", "Toast 参数无效");
        std::lock_guard lock(mutex);
        if (toasts.size() >= 32) throw Error("script_rate", "待显示消息过多");
        toasts.emplace_back(message, duration);
        return nullptr;
    }
    if (name == "takeGameQueryResult") return encode(queries.take(run.owner, run.owner, argument(args, 1)).get());
    if (name == "scriptEntityName") {
        const std::string& id = argument(args, 1);
        if (id.empty() || textLength(id) > entityNameLimit) throw Error("script_argument", "实体 ID 长度无效");
    }
    if (name == "scriptBlockName") {
        const std::string& id = argument(args, 1);
        const int aux = args[2].integer();
        if (id.size() > blockNameLimit || !InventorySnapshot::validIdentifier(id) || aux < 0 || aux > UINT16_MAX)
            throw Error("script_argument", "方块 ID 或附加值无效");
    }
    auto request = parse(args.dump());
    if (name == "requestStructureCandidate") {
        const std::optional<StructureSearch> search = StructureSearch::from(request.get());
        if (!search) return "";
        return queries.start(run.owner, run.owner, [query = *search] { return query.result(); });
    }
    if (name == "requestEquipment" && (args[1].integer() < 1 || args[1].integer() > 3)) return "";
    if (name == "requestEquipmentInspection") {
        const auto group = args[1].integer(), slot = args[2].integer();
        if (!(group == 1 ? slot >= 0 && slot < 4 : group == 2 && slot == 1)) return "";
    }
    if (name.starts_with("requestInventory") && (args[1].integer() < 0 || args[1].integer() >= 36)) return "";
    if (name == "requestInventoryStackInfo") {
        const auto second = args[2].integer();
        if (second < -1 || second >= 36 || second == args[1].integer()) return "";
    }
    if (name == "requestChestMemoryPage" && !ChestMemory::validPage(request.get())) return "";
    if (Crafting::supports(name) && !Crafting::validArguments(name, request.get())) return "";
    if (BlockQueries::supports(name) && !BlockQueries::validArguments(name, request.get())) return "";
    if (name == "$chunkGrid" || name == "$spatialAudio" || name == "$inventoryEvents" || name == "$drawView" || name == "$entities" ||
        name == "$trajectorySnapshot" || name == "$trajectoryLaunchState")
        return Value(shared(name, request.get()));
    if (name == "getChunkGridMode") return stringField(shared(name, request.get()).get(), "mode");
    if (name == "configureChunkGridMode") {
        const Json result = shared(name, request.get());
        return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(result.get(), "accepted")) != 0;
    }
    if (name == "getItemDisplayName") return stringField(shared(name, request.get()).get(), "name");
    if (name == "scriptEntityName" || name == "scriptBlockName") {
        const std::string label = stringField(shared(name, request.get()).get(), "name");
        if (label.empty()) return nullptr;
        return label;
    }
    if (InventorySnapshot::supports(name)) return encode(InventorySnapshot::query(name, request.get()).get());
    if (name == "toggleChunkGrid" || name == "toggleChestMemory" || name == "toggleTrajectoryPreview" ||
        name == "toggleHotbarRefill" || name == "toggleAutoTool" || name == "toggleAutoFarmer" || name == "toggleAutoBreed" ||
        name == "toggleChestPager" || name == "toggleSoundSubtitles" || name == "toggleSoundCompass" ||
        name == "toggleSoundShaping" || name == "toggleSpatialAudio" || name == "toggleBarrelRoll" || name == "toggleDynamicLight" ||
        name == "toggleFreeCam" || name == "togglePlayerRender" || name == "toggleToolGlow" ||
        name == "toggleDroppedItem3D" || name == "toggleFirstPersonItemAnimation" ||
        name == "toggleHitEffect" || name == "toggleMotionTrails" || name == "toggleNightSkyWonder" ||
        name == "toggleUnderwaterCaustics" || name == "toggleDeathDissolve" || name == "toggleWeatherEnhancement" ||
        name == "toggleSubtleEffects" || name == "toggleDepthOfFieldPreservingSettings" || name == "toggleHeartTrail" ||
        name == "toggleEntityOutline" || name == "toggleWeaponActionTrail") {
        shared(name, request.get());
        return nullptr;
    }
    if (name == "toggleCrosshairBlockInfo" || name == "toggleShulkerPreview") {
        shared(name, request.get());
        std::lock_guard lock(mutex);
        hudChanged = true;
        return nullptr;
    }
    if (name == "getProjectionPrinterRate")
        return shared(name, request.get()).get()->valuedouble;
    if (name == "configureProjectionPrinterRate")
        return cJSON_IsTrue(shared(name, request.get()).get()) != 0;
    if (name == "configureHeartTrail" || name == "configureDepthOfField" || name == "configurePlayerRenderLayers") {
        shared(name, request.get());
        return true;
    }
    if (name == "configureRenderScale" || name == "configureRenderStyle")
        return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(shared(name, request.get()).get(), "accepted")) != 0;
    if (name == "configureClientVisuals") {
        shared(name, request.get());
        return nullptr;
    }
    if (name == "getRenderScale") {
        const Json result = shared(name, request.get());
        return integerField(result.get(), "percent");
    }
    if (name == "getGameCompatibilityStatus" || name == "getFeatureEnabled" || name == "getCrosshairTarget" ||
        name == "getPreviewedShulker" || name == "readScriptInventory" || name == "readScriptEnvironment" ||
        name == "getFishingStatistics" || name == "getRecentSounds" || name == "getProjectionState" ||
        name == "getPrinterState" || name == "getProjectionMaterials" || name == "getCameraPresentationState" ||
        name == "getHeartTrailSettings" || name == "getDepthOfFieldSettings" || name == "getPlayerRenderLayers" ||
        name == "getRenderStyle" || name == "getClientVisualSettings")
        return encode(shared(name, request.get()).get());
    auto copy = std::shared_ptr<cJSON>(request.release(), cJSON_Delete);
    const auto ticket = queries.start(run.owner, run.owner, [this, name, copy] { return shared(name, copy.get()); });
    return ticket;
}

bool Scripts::stop(const std::string& name) {
    std::lock_guard lock(mutex);
    const auto found = runs.find(name);
    if (found == runs.end() || !active(found->second->phase)) return false;
    auto& run = *found->second;
    clearScreen(run);
    run.phase = "stopping";
    if (run.engine) run.engine->stop();
    return true;
}

bool Scripts::remove(const std::string& name) {
    if (!filename(name)) return false;
    std::lock_guard lock(mutex);
    const auto found = runs.find(name);
    if (found != runs.end() && active(found->second->phase)) return false;
    if (!fs::is_regular_file(fs::symlink_status(directory / name))) return false;
    // Each installed script owns these exact private paths.
    fs::remove_all(directory / ".data" / name);
    fs::remove(directory / ".settings" / (name + ".json"));
    fs::remove(directory / name);
    runs.erase(name);
    return true;
}

void Scripts::close() {
    std::lock_guard lock(mutex);
    importTicket.clear(); importState = "cancelled"; importDetail.clear();
    toasts.clear();
    hudChanged = false;
    for (auto& [name, run] : runs) if (active(run->phase)) {
        clearScreen(*run);
        run->phase = "stopping";
        if (run->engine) run->engine->stop();
    }
}

}
