#include "Runtime.h"
#include "building/Projection.h"
#include <cmath>

namespace infinite {
namespace {

constexpr int maximumMaterialPageLimit = 4096;

Json scriptFeature(const std::function<Json(std::string_view, std::string_view, bool, const cJSON*)>& call,
                   std::string_view id, std::string_view command, bool isAction, const cJSON* payload = nullptr) {
    return call(id, command, isAction, payload);
}

Json projectionMaterialsPage(const Json& report, const cJSON* args) {
    const cJSON* offsetValue = cJSON_GetArrayItem(args, 1);
    const cJSON* limitValue = cJSON_GetArrayItem(args, 2);
    if (!cJSON_IsNumber(offsetValue) || !cJSON_IsNumber(limitValue) ||
        std::floor(offsetValue->valuedouble) != offsetValue->valuedouble ||
        std::floor(limitValue->valuedouble) != limitValue->valuedouble ||
        offsetValue->valuedouble < 0 || limitValue->valuedouble < 0 ||
        limitValue->valuedouble > maximumMaterialPageLimit)
        throw Error("script_argument", "投影材料分页参数无效");
    const cJSON* rows = cJSON_GetObjectItemCaseSensitive(report.get(), "materials");
    if (!cJSON_IsArray(rows)) throw Error("script_argument", "投影材料报告格式无效");
    const size_t total = static_cast<size_t>(cJSON_GetArraySize(rows));
    if (offsetValue->valuedouble > static_cast<double>(total))
        throw Error("script_argument", "投影材料分页偏移超出范围");
    const size_t offset = static_cast<size_t>(offsetValue->valuedouble);
    const size_t limit = static_cast<size_t>(limitValue->valuedouble);
    const size_t end = std::min(total, offset + limit);
    Json result = object();
    cJSON* page = cJSON_AddArrayToObject(result.get(), "materials");
    for (size_t index = offset; index < end; ++index)
        cJSON_AddItemToArray(page, cJSON_Duplicate(cJSON_GetArrayItem(rows, static_cast<int>(index)), true));
    cJSON_AddNumberToObject(result.get(), "offset", static_cast<double>(offset));
    cJSON_AddNumberToObject(result.get(), "limit", static_cast<double>(limit));
    cJSON_AddNumberToObject(result.get(), "total", static_cast<double>(total));
    cJSON_AddBoolToObject(result.get(), "hasMore", end < total);
    return result;
}

Json roundedIntegerObject(const cJSON* args, std::span<const char* const> keys) {
    Json input = object();
    for (size_t index = 0; index < keys.size(); ++index) {
        const cJSON* value = cJSON_GetArrayItem(args, static_cast<int>(index + 1));
        if (!cJSON_IsNumber(value)) throw Error("script_argument", "视觉配置数值无效");
        cJSON_AddNumberToObject(input.get(), keys[index], static_cast<double>(std::llround(value->valuedouble)));
    }
    return input;
}

}

Json Runtime::scriptShared(const std::shared_ptr<auth::Session>& auth,
                           const std::shared_ptr<resource::PackLibrary>& packLibrary,
                           const std::shared_ptr<game::Startup>& game,
                           const std::string& name, const cJSON* args) {
    if (name == "$screenWorld") {
        Json world = object();
        setString(world.get(), "revision", std::to_string(game->worldRevision()));
        return world;
    }
    const auto feature = [&](std::string_view id, std::string_view command, bool isAction, const cJSON* payload = nullptr) {
        const game::Feature& entry = *game::FeatureRegistry::find(id);
        return featureCall(entry, command, isAction, payload, {}, FeatureCaller::LocalScript);
    };
    if (name == "$inventoryRetire") return feature("inventoryActions", "retire", true, args);
    if (name == "$chestRetire") return feature("chestPager", "retire", true, args);
    if (name == "$playerActionRetire") return feature("playerActions", "retire", true, args);

    auth->requireAuthorized(auth::scriptCapability);

    struct FeatureRoute { std::string_view scriptName, featureId, command; bool isAction; bool passArgs; };
    static constexpr FeatureRoute featureRoutes[] = {
        {"$chestPager", "chestPager", "script", true, true},
        {"$playerAction", "playerActions", "script", true, true},
        {"$rankTools", "autoTool", "rankTools", true, true},
        {"$building", "building", "script", true, true},
        {"getProjectionState", "building", "status", false, false},
        {"getPlayerRenderLayers", "playerRender", "status", false, false},
        {"getClientVisualSettings", "renderAppearance", "clientSettings", false, false},
        {"getPrinterState", "building", "execution", false, false},
        {"toggleDepthOfFieldPreservingSettings", "depthOfField", "toggle", true, false},
        {"getDepthOfFieldSettings", "depthOfField", "status", false, false},
        {"getHeartTrailSettings", "heartTrail", "status", false, false},
        {"requestChestMemoryPage", "chestMemory", "search", true, true},
        {"getCrosshairTarget", "crosshairBlockInfo", "target", false, false},
        {"getChunkGridMode", "chunkGrid", "status", false, false},
        {"$chunkGrid", "chunkGrid", "page", true, true},
        {"$trajectorySnapshot", "trajectoryPreview", "snapshot", false, false},
        {"$trajectoryLaunchState", "trajectoryPreview", "launchState", false, false},
        {"getPreviewedShulker", "shulkerPreview", "target", false, false},
        {"getFishingStatistics", "autoFishing", "statistics", false, false},
        {"getRecentSounds", "soundSubtitles", "recent", false, false},
        {"requestAtlasTravelState", "memoryAtlas", "status", false, false},
    };
    for (const FeatureRoute& route : featureRoutes) {
        if (route.scriptName == name)
            return scriptFeature(feature, route.featureId, route.command, route.isAction, route.passArgs ? args : nullptr);
    }

    struct StartupRoute { std::string_view scriptName; Json (game::Startup::*method)(); };
    static constexpr StartupRoute startupRoutes[] = {
        {"requestWorldIdentity", &game::Startup::scriptWorldIdentity},
        {"requestPlayerView", &game::Startup::scriptPlayerView},
        {"requestPlayerEffects", &game::Startup::scriptPlayerEffects},
        {"requestCameraPerspective", &game::Startup::scriptCameraPerspective},
        {"getCameraPresentationState", &game::Startup::cameraPresentationState},
        {"requestMovementInput", &game::Startup::scriptMovementInput},
        {"requestMountState", &game::Startup::scriptMountState},
        {"requestFishingFloat", &game::Startup::scriptFishingFloat},
        {"requestHudState", &game::Startup::scriptHudState},
        {"requestMiningState", &game::Startup::scriptMiningState},
        {"requestItemUseState", &game::Startup::scriptItemUseState},
        {"requestInteractionRange", &game::Startup::scriptInteractionRange},
        {"requestPlayerInventory", &game::Startup::scriptPlayerInventory},
        {"readScriptInventory", &game::Startup::scriptPlayerInventory},
    };
    for (const StartupRoute& route : startupRoutes) {
        if (route.scriptName == name) return (game.get()->*route.method)();
    }

    if (const game::Feature* toggle = game::FeatureRegistry::scriptToggle(name))
        return feature(toggle->id, "toggle", true);
    if (name == "$inventoryWrite") return feature("inventoryActions", stringField(args, "command"), true, args);
    if (name == "getGameCompatibilityStatus") return game->gameStatus();
    if (name == "requestPackLibrary") return packLibrary->scriptSnapshot();
    if (name == "$inventoryEvents") return game::FeatureRegistry::events(*game, *args);
    if (name == "getFeatureEnabled") return game->featureState(cJSON_GetArrayItem(args, 1)->valuestring);
    if (name == "$drawView") return game->scriptDrawView(cJSON_GetArrayItem(args, 1)->valuestring);
    if (name == "requestAim" || name == "requestAimDetails") return game->scriptAim(name == "requestAimDetails");
    if (name == "requestPlayerEnvironment") return game->scriptPlayerEnvironment(0, -1, 0);
    if (name == "readScriptEnvironment") return game->scriptPlayerEnvironment(
        cJSON_GetArrayItem(args, 1)->valueint, cJSON_GetArrayItem(args, 2)->valueint,
        cJSON_GetArrayItem(args, 3)->valueint);
    if (name == "requestEquipment") return game->scriptEquipment(cJSON_GetArrayItem(args, 1)->valueint);
    if (name == "requestEquipmentInspection") return game->scriptEquipmentInspection(
        cJSON_GetArrayItem(args, 1)->valueint, cJSON_GetArrayItem(args, 2)->valueint);
    if (name.starts_with("requestInventory")) return game->scriptInventoryInspection(
        name, cJSON_GetArrayItem(args, 1)->valueint,
        name == "requestInventoryStackInfo" ? cJSON_GetArrayItem(args, 2)->valueint : -1);
    if (name == "$entities") return game->scriptEntities(
        static_cast<unsigned>(cJSON_GetArrayItem(args, 1)->valueint),
        cJSON_GetArrayItem(args, 2)->valuestring, cJSON_GetArrayItem(args, 3)->valuestring);
    if (name == "requestResourceState") {
        const int operation = cJSON_GetArrayItem(args, 1)->valueint;
        if (operation == 0) return game->scriptResourceStack();
        if (operation == 1) return game->scriptReloadStatus();
        throw Error("script_argument", "无效的资源查询");
    }
    if (name == "getProjectionPrinterRate") {
        const Json state = feature("building", "status", false);
        return Json(cJSON_CreateNumber(static_cast<double>(integerField(state.get(), "blocksPerSecond"))), cJSON_Delete);
    }
    if (name == "getProjectionMaterials") return projectionMaterialsPage(feature("building", "materials", false), args);
    if (name == "configureProjectionPrinterRate") {
        const cJSON* rate = cJSON_GetArrayItem(args, 1);
        if (!cJSON_IsNumber(rate) || !std::isfinite(rate->valuedouble) ||
            std::floor(rate->valuedouble) != rate->valuedouble ||
            rate->valuedouble < building::ProjectionSettings::minimumBlocksPerSecond ||
            rate->valuedouble > building::ProjectionSettings::maximumBlocksPerSecond)
            throw Error("script_argument", "施工速度需要 1..200000 的整数");
        Json input = object();
        cJSON_AddNumberToObject(input.get(), "blocksPerSecond", rate->valuedouble);
        feature("building", "configure", true, input.get());
        return Json(cJSON_CreateTrue(), cJSON_Delete);
    }
    if (name == "configureRenderScale" || name == "getRenderScale") {
        Json input = object();
        setString(input.get(), "name", cJSON_GetArrayItem(args, 1)->valuestring);
        if (name == "configureRenderScale") cJSON_AddNumberToObject(input.get(), "percent", cJSON_GetArrayItem(args, 2)->valuedouble);
        return feature("renderAppearance", name == "configureRenderScale" ? "scale" : "readScale", true, input.get());
    }
    if (name == "configureRenderStyle" || name == "getRenderStyle") {
        Json input = object();
        setString(input.get(), "effect", cJSON_GetArrayItem(args, 1)->valuestring);
        if (name == "configureRenderStyle") {
            setString(input.get(), "color", cJSON_GetArrayItem(args, 2)->valuestring);
            cJSON_AddNumberToObject(input.get(), "glowPercent", cJSON_GetArrayItem(args, 3)->valuedouble);
        }
        return feature("renderAppearance", name == "configureRenderStyle" ? "style" : "readStyle", true, input.get());
    }
    if (name == "configureClientVisuals") {
        Json input = object();
        setString(input.get(), "settings", cJSON_GetArrayItem(args, 1)->valuestring);
        return feature("renderAppearance", "configureClient", true, input.get());
    }
    if (name == "configurePlayerRenderLayers") {
        static constexpr std::array<const char*, 3> keys{"fill", "wave", "haloRadius"};
        Json input = object();
        for (size_t index = 0; index < keys.size(); ++index) {
            const cJSON* value = cJSON_GetArrayItem(args, static_cast<int>(index + 1));
            if (!cJSON_IsNumber(value) || !std::isfinite(value->valuedouble))
                throw Error("script_argument", "玩家渲染层参数无效");
            cJSON_AddNumberToObject(input.get(), keys[index], value->valuedouble);
        }
        return feature("playerRender", "configure", true, input.get());
    }
    if (name == "configureDepthOfField") {
        static constexpr std::array<const char*, 3> keys{"pixelsPerRadianPerSecond", "maximumBlurPixels", "minimumAngularVelocity"};
        const Json input = roundedIntegerObject(args, keys);
        return feature("depthOfField", "configure", true, input.get());
    }
    if (name == "configureHeartTrail") {
        static constexpr std::array<const char*, 4> keys{"intervalMs", "lifetimeMs", "sizePercent", "risePercent"};
        const Json input = roundedIntegerObject(args, keys);
        return feature("heartTrail", "configure", true, input.get());
    }
    if (name == "configureChunkGridMode") {
        Json input = object();
        setString(input.get(), "mode", cJSON_GetArrayItem(args, 1)->valuestring);
        return feature("chunkGrid", "configure", true, input.get());
    }
    if (name == "$spatialAudio") {
        const cJSON* serialized = cJSON_GetArrayItem(args, 1);
        if (!cJSON_IsString(serialized)) throw Error("script_argument", "空间音效配置格式无效");
        const Json request = parse(serialized->valuestring);
        if (!cJSON_IsObject(request.get())) throw Error("script_argument", "空间音效配置需要对象");
        return feature("spatialAudio", "configure", true, request.get());
    }
    if (Crafting::supports(name)) return craftingService()->query(name, args, *itemNames());
    if (name == "getItemDisplayName" || name == "scriptBlockName" || name == "scriptEntityName") {
        Json result = object();
        const char* id = cJSON_GetArrayItem(args, 1)->valuestring;
        const std::shared_ptr<const DisplayNames> nextNames = itemNames();
        const std::string label = name == "scriptEntityName" ? nextNames->entity(id) :
            name == "scriptBlockName" ? nextNames->block(id, cJSON_GetArrayItem(args, 2)->valueint) :
            nextNames->item(id, cJSON_GetArrayItem(args, 2)->valueint);
        setString(result.get(), "name", label);
        return result;
    }
    if (BlockQueries::supports(name)) return game->scriptBlocks(name, args);
    throw Error("script_api", "unknown shared script API " + name);
}

Json Runtime::init(const cJSON* config) {
    const std::string cacheDirectory = stringField(config, "cacheDirectory");
    const std::string dataDirectory = stringField(config, "dataDirectory");
    const std::string archiveDirectory = stringField(config, "archiveDirectory");
    const std::string filesDirectory = stringField(config, "filesDirectory");
    std::string canonical = dataDirectory + "\n" + cacheDirectory + "\n" + archiveDirectory + "\n" + filesDirectory;
    std::lock_guard lock(initialization);
    if (edition) {
        if (canonical + "\n" + edition->configSignature(config) != configuration)
            throw Error("already_initialized", "Native 已使用另一份配置初始化");
        return capabilities();
    }
    std::shared_ptr<EditionServices> nextEdition = createEditionServices(cacheDirectory, config);
    canonical += "\n" + nextEdition->configSignature(config);
    std::shared_ptr<auth::Session> nextSession = nextEdition->session();
    auto nextResources = std::make_shared<resource::ResourceStore>(dataDirectory, cacheDirectory, archiveDirectory);
    auto nextLibrary = std::make_shared<resource::PackLibrary>(dataDirectory);
    const std::shared_ptr<game::Startup> nextStartup =
        std::make_shared<game::Startup>(dataDirectory, filesDirectory, *nextSession, *nextResources, *nextLibrary);
    const cJSON* chestSetting = cJSON_GetObjectItemCaseSensitive(config, "chestMemory");
    if (!cJSON_IsBool(chestSetting)) throw Error("invalid_argument", "箱子记忆开关类型错误");
    nextStartup->chests.configure(cJSON_IsTrue(chestSetting));
    std::vector<std::string> excludedPackKeys;
    const cJSON* excludedJson = cJSON_GetObjectItemCaseSensitive(config, "packExclusions");
    if (cJSON_IsArray(excludedJson)) {
        for (const cJSON* item = excludedJson->child; item; item = item->next) {
            if (cJSON_IsString(item) && item->valuestring != nullptr) {
                excludedPackKeys.emplace_back(item->valuestring);
            }
        }
    }
    const bool blockNetworkPacks = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(config, "blockNetworkPacks"));
    nextStartup->setPackExclusions(std::move(excludedPackKeys), blockNetworkPacks);
    const cJSON* featureSettings = cJSON_GetObjectItemCaseSensitive(config, "featureSettings");
    if (!cJSON_IsObject(featureSettings)) throw Error("invalid_argument", "功能偏好需要对象");
    const game::LoadNames loadNames = [this] { return itemNames(); };
    game::FeatureRegistry::restoreSettings(*nextStartup, *featureSettings, loadNames);
    auto nextWeb = std::make_shared<web::WebDocuments>(*nextSession,
        [nextEdition](const std::function<void()>& checkpoint) { return nextEdition->resolveWebUiUrl(checkpoint); });
    auto nextMusic = std::make_shared<web::MusicCover>(*nextSession);
    auto nextScripts = std::make_shared<script::Scripts>(std::filesystem::path(filesDirectory) / "infinitecz_scripts",
        [nextSession] { return nextSession->authorized(auth::scriptCapability); },
        [this, nextSession, nextLibrary, nextStartup](const std::string& name, const cJSON* args) {
            return scriptShared(nextSession, nextLibrary, nextStartup, name, args);
        },
        archiveDirectory.empty() ? std::filesystem::path{} :
            std::filesystem::weakly_canonical(std::filesystem::path(archiveDirectory).parent_path()) / "netease/js");
    nextStartup->scripts = nextScripts;
    edition = std::move(nextEdition);
    authentication = std::move(nextSession);
    resources = std::move(nextResources);
    library = std::move(nextLibrary);
    startup = std::move(nextStartup);
    webDocuments = std::move(nextWeb);
    music = std::move(nextMusic);
    scripts = std::move(nextScripts);
    configuration = std::move(canonical);
    return capabilities();
}

std::shared_ptr<EditionServices> Runtime::editionService() {
    std::lock_guard lock(initialization);
    if (!edition) throw Error("not_initialized", "Native 尚未初始化");
    return edition;
}

std::shared_ptr<auth::Session> Runtime::session() {
    std::lock_guard lock(initialization);
    if (!authentication) throw Error("not_initialized", "Native 尚未初始化");
    return authentication;
}

std::shared_ptr<resource::ResourceStore> Runtime::resourceStore() {
    std::lock_guard lock(initialization);
    if (!resources) throw Error("not_initialized", "Native 尚未初始化");
    return resources;
}

std::shared_ptr<game::Startup> Runtime::startupService() {
    std::lock_guard lock(initialization);
    if (!startup) throw Error("not_initialized", "Native 尚未初始化");
    return startup;
}

std::shared_ptr<resource::PackLibrary> Runtime::libraryStore() {
    std::lock_guard lock(initialization);
    if (!library) throw Error("not_initialized", "Native 尚未初始化");
    return library;
}

std::shared_ptr<web::WebDocuments> Runtime::webService() {
    std::lock_guard lock(initialization);
    if (!webDocuments) throw Error("not_initialized", "Native 尚未初始化");
    return webDocuments;
}

std::shared_ptr<web::MusicCover> Runtime::musicService() {
    std::lock_guard lock(initialization);
    if (!music) throw Error("not_initialized", "Native 尚未初始化");
    return music;
}

std::shared_ptr<script::Scripts> Runtime::scriptService() {
    std::lock_guard lock(initialization);
    if (!scripts) throw Error("not_initialized", "Native 尚未初始化");
    return scripts;
}

std::string readModuleAsset(const char* name);
std::string itemLanguageFiles();

std::shared_ptr<const DisplayNames> Runtime::itemNames() {
    session();
    std::lock_guard lock(staticData);
    if (!names) {
        const Json definitions = parse(readModuleAsset("data/item-names.json"));
        const Json files = parse(itemLanguageFiles());
        names = std::make_shared<const DisplayNames>(*definitions, *files);
    }
    return names;
}

std::shared_ptr<const Crafting> Runtime::craftingService() {
    session();
    std::lock_guard lock(staticData);
    if (!crafting) {
        const Json document = parse(readModuleAsset("data/recipes.json"));
        crafting = std::make_shared<const Crafting>(*document);
    }
    return crafting;
}

}
