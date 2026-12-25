#include "BuildingFeature.h"
#include "Startup.h"
#include "building/BlockTransform.h"
#include "building/PixelArt.h"
#include "building/CommandMusic.h"
#include "formats/StreamingParsers.h"
#include "formats/StreamingWriters.h"
#include <cassert>
#include <fstream>

namespace infinite {
std::string readModuleAsset(const char* name);
void saveFeatureSettings(const char* id, const cJSON& settings);
}

namespace infinite::game {
namespace {
constexpr uint64_t maxFileBytes = 2ULL * 1024ULL * 1024ULL * 1024ULL;
constexpr size_t maxBufferBytes = 1024U * 1024U * 1024U;

formats::Bdx::RuntimeBlock runtimeBlock(uint8_t pool, uint32_t id) {
    if (pool != 117) throw Error("bdx_runtime", "BDX 运行时表版本不支持");
    static const std::vector<formats::Bdx::RuntimeBlock> entries = [] {
        const Json data = parse(readModuleAsset("data/bdx-runtime-117.json"));
        assert(integerField(data.get(), "pool") == 117);
        const cJSON* rows = cJSON_GetObjectItemCaseSensitive(data.get(), "entries");
        assert(cJSON_IsArray(rows));
        std::vector<formats::Bdx::RuntimeBlock> values;
        for (const cJSON* row = rows->child; row; row = row->next) {
            const cJSON* name = cJSON_GetArrayItem(row, 0);
            const cJSON* aux = cJSON_GetArrayItem(row, 1);
            assert(cJSON_IsString(name) && cJSON_IsNumber(aux));
            values.push_back({name->valuestring, static_cast<uint16_t>(aux->valueint)});
        }
        return values;
    }();
    if (id >= entries.size()) throw Error("bdx_runtime", "BDX 运行时方块 ID 越界");
    return entries[id];
}

void position(cJSON& parent, const char* name, building::Document::Position value) {
    cJSON* array = cJSON_AddArrayToObject(&parent, name);
    for (int32_t axis : value) cJSON_AddItemToArray(array, cJSON_CreateNumber(axis));
}
} // namespace

std::filesystem::path BuildingFeature::nextSpoolPath(const char* prefix) {
    std::lock_guard lock(mutex);
    const uint64_t seq = ++spoolSequence;
    return spoolDir / (std::string(prefix) + "-" + std::to_string(seq) + ".cbs");
}

void BuildingFeature::cleanupStaleSpools() const {
    std::error_code ec;
    if (!std::filesystem::exists(spoolDir, ec)) return;
    for (const auto& entry : std::filesystem::directory_iterator(spoolDir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        std::filesystem::remove(entry.path(), ec);
    }
}

Json BuildingFeature::describe() const {
    Json result = settings.json();
    cJSON_AddBoolToObject(result.get(), "ready", blueprint != nullptr);
    cJSON_AddBoolToObject(result.get(), "projecting", projecting);
    cJSON_AddBoolToObject(result.get(), "printerEnabled", printer.enabled);
    setString(result.get(), "printerState", ProjectionPrinter::stateName(printer.state));
    cJSON_AddBoolToObject(result.get(), "texturesReady",
        projectionTextures != nullptr && projectionTextureRevision == documentRevision);
    setString(result.get(), "revision", std::to_string(revision));
    setString(result.get(), "documentRevision", std::to_string(documentRevision));
    setString(result.get(), "worldRevision", std::to_string(world));
    position(*result, "origin", origin);
    uint64_t matched = 0, wrong = 0;
    if (projection != nullptr) projection->matchStats(matched, wrong);
    cJSON_AddNumberToObject(result.get(), "matchedBlocks", static_cast<double>(matched));
    cJSON_AddNumberToObject(result.get(), "wrongBlocks", static_cast<double>(wrong));
    if (!blueprint) return result;
    setString(result.get(), "format", blueprint->format());
    setString(result.get(), "name", blueprint->name().empty() ? loadedName : blueprint->name());
    setString(result.get(), "totalBlocks", std::to_string(blueprint->count()));
    cJSON_AddNumberToObject(result.get(), "subchunkCount", static_cast<double>(blueprint->chunks().size()));
    const building::BlockTransform xform(settings.rotateX, settings.rotateY, blueprint->minimum(), blueprint->maximum());
    position(*result, "minimum", xform.anchoredMin());
    position(*result, "maximum", xform.anchoredMax());
    cJSON_AddNumberToObject(result.get(), "mappedBlocks", static_cast<double>(blueprint->mappedBlocks()));
    cJSON_AddNumberToObject(result.get(), "skippedBlocks", static_cast<double>(blueprint->skippedBlocks()));
    cJSON_AddNumberToObject(result.get(), "unsupportedBlocks", static_cast<double>(blueprint->unsupportedBlocks()));
    return result;
}

Json BuildingFeature::status() const {
    std::lock_guard lock(mutex);
    return describe();
}

const building::BlockMapper& BuildingFeature::mapper() {
    static const building::BlockMapper value(*parse(readModuleAsset("data/block-mapping.json")));
    return value;
}

Json BuildingFeature::commitLoadedBlueprint(Startup& startup, uint64_t authorization, uint64_t request,
    std::shared_ptr<const building::ChunkedBlueprint> next, std::string displayName) {
    Json result{nullptr, cJSON_Delete};
    startup.authentication.publishResources(authorization, [&] {
        std::lock_guard lock(mutex);
        if (request != loadSequence) throw Error("building_revision", "建筑载入已被后续操作取代");
        if (commands.busy() || streamingBuild.active || undoCapture.state == UndoCapture::State::Capturing)
            throw Error("building_busy", "建筑施工完成或取消后才能载入新文件");
        eraseResumeCheckpoint();
        undoCapture = UndoCapture{};
        eraseUndoPlan();
        undoPlan = UndoPlan{};
        commands.clear();
        executionRevision = 0;
        resetPrinterRuntime();
        blueprint = std::move(next);
        loadedName = std::move(displayName);
        projection.reset();
        projectionTextures.reset();
        projectionTextureRevision = 0;
        projectionTextureIconRevision = 0;
        ++projectionRenderId;
        projectionMatchChunkCursor = 0;
        projectionMatchCellCursor = 0;
        projecting = false;
        world = 0;
        ++documentRevision;
        ++revision;
        result = describe();
    });
    return result;
}

Json BuildingFeature::load(Startup& startup, const cJSON& arguments, std::span<const uint8_t> input) {
    if (input.empty() || input.size() > maxBufferBytes) throw Error("building_file", "建筑文件长度无效");
    const std::string extension = stringField(&arguments, "format");
    const std::string displayName = optionalString(&arguments, "name");
    const uint64_t authorization = startup.authentication.resourceGeneration();
    uint64_t request;
    {
        std::lock_guard lock(mutex);
        request = ++loadSequence;
        parsing = true;
        parsingFileName = displayName;
    }
    struct ParsingGuard {
        BuildingFeature& owner;
        uint64_t req;
        ~ParsingGuard() {
            std::lock_guard lock(owner.mutex);
            if (owner.loadSequence == req) {
                owner.parsing = false;
                owner.parsingFileName.clear();
            }
        }
    } guard{*this, request};
    const std::filesystem::path spoolPath = nextSpoolPath("import");
    auto next = formats::streamReadBuildingBytes(input, extension, displayName, spoolPath, mapper(), runtimeBlock);
    return commitLoadedBlueprint(startup, authorization, request, std::move(next), displayName);
}

Json BuildingFeature::loadFile(Startup& startup, const cJSON& arguments) {
    const std::string filePath = stringField(&arguments, "path");
    const std::string extension = stringField(&arguments, "format");
    const std::string displayName = optionalString(&arguments, "name");
    if (filePath.empty()) throw Error("building_file", "建筑文件路径为空");
    std::error_code ec;
    const uint64_t fileSize = std::filesystem::file_size(filePath, ec);
    if (ec || fileSize == 0 || fileSize > maxFileBytes) throw Error("building_file", "建筑文件无法读取或超出上限");
    const uint64_t authorization = startup.authentication.resourceGeneration();
    uint64_t request;
    {
        std::lock_guard lock(mutex);
        request = ++loadSequence;
        parsing = true;
        parsingFileName = displayName.empty() ? std::filesystem::path(filePath).filename().string() : displayName;
    }
    struct ParsingGuard {
        BuildingFeature& owner;
        uint64_t req;
        ~ParsingGuard() {
            std::lock_guard lock(owner.mutex);
            if (owner.loadSequence == req) {
                owner.parsing = false;
                owner.parsingFileName.clear();
            }
        }
    } guard{*this, request};
    const std::filesystem::path spoolPath = nextSpoolPath("import");
    auto next = formats::streamReadBuildingFile(filePath, extension, displayName, spoolPath, mapper(), runtimeBlock);
    return commitLoadedBlueprint(startup, authorization, request, std::move(next), displayName);
}

std::shared_ptr<building::ChunkedProjection> BuildingFeature::ensureProjection() {
    std::shared_ptr<const building::ChunkedBlueprint> bp;
    uint64_t docRev = 0;
    {
        std::lock_guard lock(mutex);
        if (projection != nullptr) return projection;
        if (blueprint == nullptr) return nullptr;
        bp = blueprint;
        docRev = documentRevision;
    }
    auto built = std::make_shared<building::ChunkedProjection>(bp);
    std::lock_guard lock(mutex);
    if (blueprint == bp && documentRevision == docRev && projection == nullptr) projection = std::move(built);
    return projection;
}

Json BuildingFeature::save(const cJSON& arguments, std::string& output) const {
    std::shared_ptr<const building::ChunkedBlueprint> source;
    std::filesystem::path tmpPath;
    {
        std::lock_guard lock(mutex);
        if (!blueprint || stringField(&arguments, "revision") != std::to_string(revision))
            throw Error("building_revision", "建筑文件已变化");
        source = blueprint;
        tmpPath = spoolDir / ("save-tmp-" + std::to_string(revision) + ".bin");
    }
    std::string targetFmt = optionalString(&arguments, "format");
    if (targetFmt.empty()) targetFmt = source->format();
    struct TempGuard {
        std::filesystem::path p;
        ~TempGuard() { std::error_code ec; std::filesystem::remove(p, ec); }
    } guard{tmpPath};
    const uint64_t bytes = formats::streamWriteBlueprintFile(*source, targetFmt, tmpPath);
    if (bytes > maxBufferBytes) throw Error("building_file", "导出文件过大，请使用直接写盘接口");
    output.resize(static_cast<size_t>(bytes));
    std::ifstream in(tmpPath, std::ios::binary);
    if (!in.read(output.data(), static_cast<std::streamsize>(bytes)))
        throw Error("building_file", "读取临时导出文件失败");
    Json result = object();
    setString(result.get(), "format", targetFmt);
    cJSON_AddNumberToObject(result.get(), "bytes", static_cast<double>(bytes));
    return result;
}

Json BuildingFeature::saveFile(const cJSON& arguments) const {
    const std::string outPath = stringField(&arguments, "path");
    if (outPath.empty()) throw Error("building_file", "输出路径为空");
    std::shared_ptr<const building::ChunkedBlueprint> source;
    {
        std::lock_guard lock(mutex);
        if (!blueprint || stringField(&arguments, "revision") != std::to_string(revision))
            throw Error("building_revision", "建筑文件已变化");
        source = blueprint;
    }
    std::string targetFmt = optionalString(&arguments, "format");
    if (targetFmt.empty()) targetFmt = source->format();
    const uint64_t bytes = formats::streamWriteBlueprintFile(*source, targetFmt, outPath);
    Json result = object();
    setString(result.get(), "format", targetFmt);
    setString(result.get(), "path", outPath);
    cJSON_AddNumberToObject(result.get(), "bytes", static_cast<double>(bytes));
    return result;
}

Json BuildingFeature::unload() {
    std::future<std::vector<std::string>> pendingPrefetch;
    {
        std::lock_guard lock(mutex);
        pendingPrefetch = std::move(streamingBuild.prefetched);
        clearStreamingBuildLocked();
        if (importFeedbackMuted) {
            importFeedbackMuted = false;
            pendingImportCleanup = true;
            pendingImportMute = false;
        }
        eraseResumeCheckpoint();
        commands.clear();
        commandWriter.reset();
        undoCapture = UndoCapture{};
        eraseUndoPlan();
        undoPlan = UndoPlan{};
        executionRevision = 0;
        resetPrinterRuntime();
        if (worldExport.state == WorldExport::State::Capturing) {
            worldExport.state = WorldExport::State::Cancelled;
            worldExport.builder.reset();
            worldExport.result.reset();
        }
        musicPlan.reset();
        musicOutput.reset();
        musicStatus.reset();
        playback.reset();
        blueprint.reset();
        loadedName.clear();
        projection.reset();
        projectionTextures.reset();
        projectionTextureRevision = 0;
        projectionTextureIconRevision = 0;
        ++projectionRenderId;
        projectionMatchChunkCursor = 0;
        projectionMatchCellCursor = 0;
        projecting = false;
        world = 0;
        ++loadSequence;
        ++documentRevision;
        ++revision;
    }
    if (pendingPrefetch.valid()) pendingPrefetch.wait();
    return status();
}

Json BuildingFeature::configure(const cJSON& arguments) {
    std::lock_guard lock(mutex);
    building::ProjectionSettings next = settings;
    next.patch(arguments);
    const bool rotationChanged = next.rotateX != settings.rotateX || next.rotateY != settings.rotateY;
    saveFeatureSettings("building", *next.json());
    settings = next;
    if (rotationChanged && projection != nullptr) {
        projection->resetMatches();
        projectionMatchChunkCursor = 0;
        projectionMatchCellCursor = 0;
        printer.cellCooldowns.clear();
    }
    printer.nextStats = {};
    return describe();
}

void BuildingFeature::restoreSettings(const cJSON& saved) {
    std::lock_guard lock(mutex);
    settings.restore(saved);
}

void BuildingFeature::reset(FeatureReset reason) {
    commands.cancel();
    commandWriter.reset();
    mapMaker.reset();
    std::future<std::vector<std::string>> pendingPrefetch;
    {
        std::lock_guard lock(mutex);
        pendingPrefetch = std::move(streamingBuild.prefetched);
        clearStreamingBuildLocked();
        importFeedbackMuted = false;
        pendingImportCleanup = false;
        pendingImportMute = false;
        projecting = false;
        world = 0;
        resetPrinterRuntime();
        ++projectionRenderId;
        if (projection != nullptr) projection->resetMatches();
        projectionMatchChunkCursor = 0;
        projectionMatchCellCursor = 0;
        if (undoCapture.state == UndoCapture::State::Capturing) {
            undoCapture.state = UndoCapture::State::Cancelled;
            undoCapture.error = "building_cancelled";
            undoCapture.placements = {};
            undoCapture.plan = {};
            undoCapture.originalArguments = {};
        }
        eraseUndoPlan();
        undoPlan = UndoPlan{};
        if (worldExport.state == WorldExport::State::Capturing) {
            worldExport.state = WorldExport::State::Cancelled;
            worldExport.builder.reset();
            worldExport.result.reset();
        }
        playback.reset();
        if (reason == FeatureReset::Session) {
            commands.clear();
            executionRevision = 0;
            discardResumeCheckpoint();
            musicPlan.reset();
            musicOutput.reset();
            musicStatus.reset();
            projectionTextures.reset();
            projectionTextureRevision = 0;
            projectionTextureIconRevision = 0;
            ++loadSequence;
        }
    }
    if (pendingPrefetch.valid()) pendingPrefetch.wait();
    if (reason != FeatureReset::Session) persistResumeCheckpoint();
}

Feature BuildingFeature::descriptor() {
    using Access = ControlAccess;
    Feature feature{"building", "建筑工具", "建筑",
        {{"status", Access::Authorized, [](const FeatureCall& call) { return call.game.building.status(); }},
         {"playerPosition", Access::Authorized, [](const FeatureCall& call) { return call.game.building.playerPosition(call.game); }},
         {"execution", Access::Authorized, [](const FeatureCall& call) { return call.game.building.execution(); }},
         {"worldExport", Access::Authorized, [](const FeatureCall& call) { return call.game.building.worldExportStatus(); }},
         {"music", Access::Authorized, [](const FeatureCall& call) { return call.game.building.music(); }},
         {"musicPlayback", Access::Authorized, [](const FeatureCall& call) { return call.game.building.musicPlayback(); }},
         {"musicLimits", Access::Public, [](const FeatureCall&) {
             Json result = object();
             cJSON_AddNumberToObject(result.get(), "maximumBytes", static_cast<double>(building::commandMusicMaximumBytes()));
             return result;
         }},
         {"materials", Access::Authorized, [](const FeatureCall& call) {
             return call.game.building.materials(call.game, call.loadNames);
         }},
         {"projectionMaterials", Access::Authorized, [](const FeatureCall& call) { return call.game.building.projectionMaterials(call.game); }},
         {"printer", Access::Authorized, [](const FeatureCall& call) { return call.game.building.printerStatus(call.loadNames); }},
         {"pixelArtLimits", Access::Public, [](const FeatureCall&) { return building::pixelArtLimits(); }},
         {"formats", Access::Public, [](const FeatureCall&) {
             Json result = object();
             cJSON_AddNumberToObject(result.get(), "maximumBytes", static_cast<double>(maxFileBytes));
             cJSON* list = cJSON_AddArrayToObject(result.get(), "formats");
             for (const char* format : {"bdx", "schematic", "schem", "litematic", "ibuild", "infinity"})
                 cJSON_AddItemToArray(list, cJSON_CreateString(format));
             return result;
         }}},
        {{"load", Access::Authorized, [](const FeatureCall& call) {
             return call.game.building.load(call.game, *call.args, call.buffers.input);
         }, true},
         {"loadFile", Access::Authorized, [](const FeatureCall& call) {
             return call.game.building.loadFile(call.game, *call.args);
         }},
         {"script", Access::Script, [](const FeatureCall& call) {
             return call.game.building.script(call.game, *call.args);
         }, false, true},
         {"save", Access::Authorized, [](const FeatureCall& call) {
             return call.game.building.save(*call.args, *call.buffers.output);
         }, true},
         {"saveFile", Access::Authorized, [](const FeatureCall& call) {
             return call.game.building.saveFile(*call.args);
         }},
         {"placeProjection", Access::Authorized, [](const FeatureCall& call) { return call.game.building.place(call.game, *call.args); }},
         {"uploadProjectionTextures", Access::Authorized, [](const FeatureCall& call) {
              return call.game.building.uploadProjectionTextures(call.game, *call.args, call.buffers.input);
          }, true},
         {"readProjectionPackAsset", Access::Authorized, [](const FeatureCall& call) {
              return call.game.building.readProjectionPackAsset(call.game, *call.args, *call.buffers.output);
          }, true},
         {"configurePrinter", Access::Authorized, [](const FeatureCall& call) {
              return call.game.building.configurePrinter(*call.args, call.loadNames);
          }},
         {"build", Access::Authorized, [](const FeatureCall& call) { return call.game.building.build(call.game, *call.args); }},
         {"resumeExecution", Access::Authorized, [](const FeatureCall& call) { return call.game.building.resumeExecution(call.game); }},
         {"undoExecution", Access::Authorized, [](const FeatureCall& call) { return call.game.building.undoExecution(call.game); }},
         {"cancelExecution", Access::Public, [](const FeatureCall& call) { return call.game.building.cancelExecution(); }},
         {"beginWorldExport", Access::Authorized, [](const FeatureCall& call) {
             return call.game.building.beginWorldExport(call.game, *call.args);
         }},
         {"cancelWorldExport", Access::Public, [](const FeatureCall& call) { return call.game.building.cancelWorldExport(); }},
         {"worldExportBytes", Access::Authorized, [](const FeatureCall& call) {
             return call.game.building.writeWorldExport(*call.buffers.output);
         }, true},
         {"writeWorldExportFile", Access::Authorized, [](const FeatureCall& call) {
             return call.game.building.writeWorldExportFile(*call.args);
         }},
         {"loadMusic", Access::Authorized, [](const FeatureCall& call) {
             return call.game.building.loadMusic(*call.args, call.buffers.input);
         }, true},
         {"saveMusic", Access::Authorized, [](const FeatureCall& call) {
             return call.game.building.saveMusic(*call.buffers.output);
         }, true},
         {"saveMusicLayout", Access::Authorized, [](const FeatureCall& call) {
             return call.game.building.saveMusicLayout(*call.buffers.output);
         }, true},
         {"loadMusicLayout", Access::Authorized, [](const FeatureCall& call) {
             return call.game.building.loadMusicLayout(call.game);
         }},
         {"startMusic", Access::Authorized, [](const FeatureCall& call) { return call.game.building.startMusic(call.game); }},
         {"stopMusic", Access::Public, [](const FeatureCall& call) { return call.game.building.stopMusic(); }},
         {"clearMusic", Access::Public, [](const FeatureCall& call) { return call.game.building.clearMusic(); }},
         {"clear", Access::Public, [](const FeatureCall& call) { return call.game.building.unload(); }},
         {"configure", Access::Authorized, [](const FeatureCall& call) { return call.game.building.configure(*call.args); }},
         {"pixelArtPreview", Access::Authorized, [](const FeatureCall& call) {
             return building::pixelArtCommand(false, *call.args, call.buffers.input, *call.buffers.output);
         }, true},
         {"pixelArtExport", Access::Authorized, [](const FeatureCall& call) {
             return building::pixelArtCommand(true, *call.args, call.buffers.input, *call.buffers.output);
         }, true}}};
    feature.settings = building::ProjectionSettings::schema;
    feature.settingsPersistedByFeature = true;
    feature.restoreSettings = [](Startup& startup, const cJSON& settings) {
        startup.building.restoreSettings(settings);
    };
    feature.reset = [](Startup& startup, FeatureReset reason) { startup.building.reset(reason); };
    feature.tick = [](Startup& startup, void* game) { startup.building.tick(startup, game); };
    feature.renders = [](const Startup& startup) { return startup.building.renders(); };
    feature.render = [](Startup& startup, const FeatureRender& frame) { startup.building.draw(startup, frame); };
    return feature;
}

}
