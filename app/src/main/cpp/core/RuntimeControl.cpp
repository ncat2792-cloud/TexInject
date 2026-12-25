#include "Runtime.h"
#include "formats/Midi.h"
#include "services/InventorySnapshot.h"
#include "platform/net/AddressRules.h"
#include <algorithm>
#include <set>

namespace infinite {

std::span<const QueryRoute> Runtime::queries() {
    using enum ControlAccess;
    static const QueryRoute routes[] = {
        {"core", "capabilities", Public, [](Runtime& runtime, std::string_view) { return runtime.capabilities(); }},
        {"features", "descriptors", Public, [](Runtime&, std::string_view) { return game::FeatureRegistry::descriptors(); }},
        {"features", "enabled", Authorized, [](Runtime& runtime, std::string_view) {
            return game::FeatureRegistry::enabledStates(*runtime.startupService(), [&runtime] { return runtime.itemNames(); });
        }},
        {"game", "status", Public, [](Runtime& runtime, std::string_view) { return runtime.startupService()->gameStatus(); }},
        {"game", "cameraPresentation", Authorized, [](Runtime& runtime, std::string_view) {
            return runtime.startupService()->cameraPresentationState();
        }},
        {"game", "resourceStack", Authorized, [](Runtime& runtime, std::string_view) { return runtime.startupService()->resourceStack(); }},
        {"game", "loadedPacks", Authorized, [](Runtime& runtime, std::string_view) { return runtime.startupService()->loadedPacks(); }},
        {"game", "reload", Public, [](Runtime& runtime, std::string_view) { return runtime.startupService()->reloadStatus(); }},
        {"startup", "progress", Public, [](Runtime& runtime, std::string_view) { return runtime.startupService()->startupProgress.snapshot(); }},
        {"resource", "status", Public, [](Runtime& runtime, std::string_view) { return runtime.resourceStore()->status(); }},
        {"resource", "archives", Authorized, [](Runtime& runtime, std::string_view) { return runtime.resourceStore()->listArchives(); }},
        {"library", "list", Authorized, [](Runtime& runtime, std::string_view) { return runtime.libraryStore()->list(); }},
        {"library", "exclusions", Authorized, [](Runtime& runtime, std::string_view) { return runtime.startupService()->packExclusionsStatus(); }},
        {"library", "archives", Authorized, [](Runtime& runtime, std::string_view) { return runtime.resourceStore()->listArchives(true); }},
        {"scripts", "status", Public, [](Runtime& runtime, std::string_view) { return runtime.scriptService()->status(); }},
        {"scripts", "events", Public, [](Runtime& runtime, std::string_view) { return runtime.scriptService()->events(); }},
        {"scripts", "screen/", Public, [](Runtime& runtime, std::string_view version) {
            return runtime.scriptService()->screen(std::string(version));
        }, true},
        {"scripts", "sources", Script, [](Runtime& runtime, std::string_view) { return runtime.scriptService()->sources(); }},
    };
    return routes;
}

std::span<const ActionRoute> Runtime::actions() {
    using enum ControlAccess;
    constexpr auto ticketQuery = +[](Runtime& runtime, const ActionCall& call) {
        return runtime.scriptQuery(call.name, call.args);
    };
    static const ActionRoute routes[] = {
        {"formats", "parseMidi", Public, [](Runtime&, const ActionCall& call) {
            const formats::Midi midi = formats::readMidi(call.buffers.input);
            Json result = object();
            cJSON_AddNumberToObject(result.get(), "format", midi.format);
            cJSON_AddNumberToObject(result.get(), "trackCount", midi.trackCount);
            cJSON_AddNumberToObject(result.get(), "division", midi.division);
            cJSON_AddBoolToObject(result.get(), "usesSmpte", midi.usesSmpte);
            cJSON_AddNumberToObject(result.get(), "ticksPerQuarter", midi.ticksPerQuarter);
            setString(result.get(), "endTick", std::to_string(midi.endTick));
            setString(result.get(), "durationMicroseconds", std::to_string(midi.durationMicroseconds));
            cJSON_AddNumberToObject(result.get(), "noteCount", midi.notes.size());
            cJSON_AddNumberToObject(result.get(), "tempoCount", midi.tempos.size());
            cJSON* notes = cJSON_AddArrayToObject(result.get(), "notes");
            for (const formats::MidiNote& note : midi.notes) {
                cJSON* row = cJSON_CreateObject();
                cJSON_AddItemToArray(notes, row);
                cJSON_AddNumberToObject(row, "channel", note.channel);
                cJSON_AddNumberToObject(row, "note", note.note);
                cJSON_AddNumberToObject(row, "velocity", note.velocity);
                cJSON_AddNumberToObject(row, "program", note.program);
                cJSON_AddBoolToObject(row, "percussion", note.percussion);
                setString(row, "startTick", std::to_string(note.startTick));
                setString(row, "endTick", std::to_string(note.endTick));
                setString(row, "startMicroseconds", std::to_string(note.startMicroseconds));
                setString(row, "endMicroseconds", std::to_string(note.endMicroseconds));
                cJSON_AddBoolToObject(row, "sustainExtended", note.sustainExtended);
            }
            return result;
        }, nullptr, true},
        {"game", "resumeWorld", Public, [](Runtime& runtime, const ActionCall&) {
            runtime.startupService()->presentWorld(true);
            return object();
        }},
        {"game", "pauseWorld", Public, [](Runtime& runtime, const ActionCall&) {
            runtime.startupService()->presentWorld(false);
            return object();
        }},
        {"game", "getFeatureEnabled", Authorized, [](Runtime& runtime, const ActionCall& call) {
            return runtime.startupService()->featureState(stringField(call.args, "feature"));
        }},
        {"game", "reloadResources", Authorized, [](Runtime& runtime, const ActionCall&) {
            return runtime.startupService()->reloadResources();
        }},
        {"game", "cancelReload", Public, [](Runtime& runtime, const ActionCall& call) {
            runtime.startupService()->cancelReload(stringField(call.args, "request"));
            return object();
        }},
        {"itemNames", "get", Public, [](Runtime& runtime, const ActionCall& call) {
            const std::string identifier = stringField(call.args, "identifier");
            const int64_t auxiliary = integerField(call.args, "aux");
            Json result = object();
            setString(result.get(), "name", runtime.itemNames()->item(identifier, auxiliary));
            return result;
        }},
        {"inventorySnapshot", "", Script, [](Runtime&, const ActionCall& call) {
            return InventorySnapshot::query(call.name, cJSON_GetObjectItemCaseSensitive(call.args, "arguments"));
        }, InventorySnapshot::supports},
        {"crafting", "targets", Authorized, [](Runtime& runtime, const ActionCall& call) {
            return runtime.craftingService()->targets(stringField(call.args, "query"), *runtime.itemNames());
        }},
        {"crafting", "checklist", Authorized, [](Runtime& runtime, const ActionCall& call) {
            return runtime.startupService()->craftingChecklist(*call.args, *runtime.craftingService(), *runtime.itemNames());
        }},
        {"scripts", "close", Public, [](Runtime& runtime, const ActionCall&) {
            runtime.scriptService()->close();
            return object();
        }},
        {"scripts", "stop", Public, [](Runtime& runtime, const ActionCall& call) {
            const bool accepted = runtime.scriptService()->stop(stringField(call.args, "name"));
            Json result = object();
            cJSON_AddBoolToObject(result.get(), "accepted", accepted);
            return result;
        }},
        {"scripts", "cancelImport", Public, [](Runtime& runtime, const ActionCall& call) {
            runtime.scriptService()->cancelImport(stringField(call.args, "ticket"));
            return object();
        }},
        {"scripts", "beginImport", Script, [](Runtime& runtime, const ActionCall&) { return runtime.scriptService()->beginImport(); }},
        {"scripts", "installSource", Script, [](Runtime& runtime, const ActionCall& call) {
            return runtime.scriptService()->installSource(stringField(call.args, "ticket"), stringField(call.args, "name"));
        }},
        {"scripts", "installDocument", Script, [](Runtime& runtime, const ActionCall& call) {
            const std::string descriptor = "/proc/self/fd/" + std::to_string(integerField(call.args, "descriptor"));
            return runtime.scriptService()->install(stringField(call.args, "ticket"), stringField(call.args, "name"), descriptor);
        }},
        {"scripts", "download", Script, [](Runtime& runtime, const ActionCall& call) {
            return runtime.scriptService()->download(stringField(call.args, "ticket"), stringField(call.args, "name"),
                                                     stringField(call.args, "url"));
        }},
        {"scripts", "start", Script, [](Runtime& runtime, const ActionCall& call) {
            const bool accepted = runtime.scriptService()->start(stringField(call.args, "name"));
            Json result = object();
            cJSON_AddBoolToObject(result.get(), "accepted", accepted);
            return result;
        }},
        {"scripts", "remove", Script, [](Runtime& runtime, const ActionCall& call) {
            const bool accepted = runtime.scriptService()->remove(stringField(call.args, "name"));
            Json result = object();
            cJSON_AddBoolToObject(result.get(), "accepted", accepted);
            return result;
        }},
        {"scriptQueries", "close", Public, [](Runtime& runtime, const ActionCall& call) {
            runtime.scriptQueries.close(stringField(call.args, "owner"));
            return object();
        }},
        {"scriptQueries", "take", Script, ticketQuery},
        {"scriptQueries", "requestStructureCandidate", Script, ticketQuery},
        {"scriptQueries", "requestPackLibrary", Script, ticketQuery},
        {"scriptQueries", "requestChestMemoryPage", Script, ticketQuery},
        {"scriptQueries", "requestAtlasTravelState", Script, ticketQuery},
        {"scriptQueries", "requestWorldIdentity", Script, ticketQuery},
        {"scriptQueries", "requestPlayerInventory", Script, ticketQuery},
        {"scriptQueries", "requestPlayerEnvironment", Script, ticketQuery},
        {"scriptQueries", "", Script, ticketQuery, Crafting::supports},
        {"scriptQueries", "", Script, ticketQuery, [](std::string_view operation) {
            return operation != "readScriptEnvironment" && BlockQueries::supports(operation);
        }},
        {"library", "cancelImport", Public, [](Runtime& runtime, const ActionCall& call) {
            runtime.libraryStore()->cancelImport(stringField(call.args, "ticket"));
            return object();
        }},
        {"library", "beginImport", Authorized, [](Runtime& runtime, const ActionCall&) { return runtime.libraryStore()->beginImport(); }},
        {"library", "save", Authorized, [](Runtime& runtime, const ActionCall& call) {
            const std::shared_ptr<auth::Session> session = runtime.session();
            const uint64_t generation = session->resourceGeneration();
            return runtime.libraryStore()->save(call.args, [&](const std::function<void()>& publish) {
                session->publishResources(generation, publish);
            });
        }},
        {"library", "setExclusions", Authorized, [](Runtime& runtime, const ActionCall& call) {
            const cJSON* array = cJSON_GetObjectItemCaseSensitive(call.args, "keys");
            if (!cJSON_IsArray(array)) throw Error("invalid_argument", "keys 必须为数组");
            std::vector<std::string> keys;
            for (const cJSON* item = array->child; item; item = item->next) {
                if (!cJSON_IsString(item) || item->valuestring == nullptr)
                    throw Error("invalid_argument", "排除键必须为字符串");
                keys.emplace_back(item->valuestring);
            }
            const cJSON* blockField = cJSON_GetObjectItemCaseSensitive(call.args, "blockNetworkPacks");
            if (!cJSON_IsBool(blockField)) throw Error("invalid_argument", "blockNetworkPacks 必须为布尔值");
            runtime.startupService()->setPackExclusions(std::move(keys), cJSON_IsTrue(blockField));
            return runtime.startupService()->packExclusionsStatus();
        }},
        {"library", "import", Authorized, [](Runtime& runtime, const ActionCall& call) { return runtime.importPack(call.name, call.args); }},
        {"library", "importDocument", Authorized, [](Runtime& runtime, const ActionCall& call) {
            return runtime.importPack(call.name, call.args);
        }},
        {"network", "rewriteUniFixUrl", Public, [](Runtime&, const ActionCall& call) {
            Json result = object();
            setString(result.get(), "url", net::rewriteUniFixUrl(stringField(call.args, "url")));
            return result;
        }},
        {"music", "selectCover", Authorized, [](Runtime& runtime, const ActionCall& call) {
            return runtime.musicService()->select(stringField(call.args, "url"));
        }},
        {"music", "cover", Authorized, [](Runtime& runtime, const ActionCall& call) {
            return runtime.musicService()->fetch(stringField(call.args, "ticket"));
        }},
        {"music", "cancelCover", Public, [](Runtime& runtime, const ActionCall&) {
            runtime.musicService()->cancel();
            return object();
        }},
        {"web", "probe", Authorized, [](Runtime& runtime, const ActionCall&) { return runtime.webService()->probe(); }},
        {"web", "document", Authorized, [](Runtime& runtime, const ActionCall& call) { return runtime.webService()->document(call.args); }},
        {"web", "openMusic", Authorized, [](Runtime& runtime, const ActionCall&) { return runtime.webService()->openMusic(); }},
        {"web", "closeMusic", Public, [](Runtime& runtime, const ActionCall& call) {
            runtime.webService()->closeMusic(stringField(call.args, "ticket"));
            return object();
        }},
        {"web", "musicRequest", Authorized, [](Runtime& runtime, const ActionCall& call) {
            return runtime.webService()->musicRequest(call.args);
        }},
        {"startup", "authorize", Authorized, [](Runtime& runtime, const ActionCall&) {
            runtime.startupService()->authorize();
            return object();
        }},
        {"startup", "prepare", Authorized, [](Runtime& runtime, const ActionCall&) {
            runtime.startupService()->prepare();
            return object();
        }},
        {"startup", "release", Authorized, [](Runtime& runtime, const ActionCall&) {
            runtime.startupService()->release();
            return object();
        }},
        {"startup", "logs", Public, [](Runtime& runtime, const ActionCall& call) {
            return runtime.startupService()->startupProgress.logsSince(integerField(call.args, "since"));
        }},
        {"fps", "toggle", Authorized, [](Runtime&, const ActionCall&) { return object(); }},
        {"resource", "cancel", Public, [](Runtime& runtime, const ActionCall& call) {
            runtime.resourceStore()->cancel(stringField(call.args, "ticket"));
            return object();
        }},
        {"resource", "begin", Authorized, [](Runtime& runtime, const ActionCall&) { return runtime.resourceStore()->beginOperation(); }},
        {"resource", "refresh", Authorized, [](Runtime& runtime, const ActionCall&) { return runtime.resourceStore()->refresh(); }},
        {"resource", "applyCache", Authorized, [](Runtime& runtime, const ActionCall& call) {
            return runtime.resourceStore()->applyCache(*runtime.session(), stringField(call.args, "ticket"));
        }},
        {"resource", "conflicts", Authorized, [](Runtime& runtime, const ActionCall& call) {
            return runtime.resourceStore()->conflicts(*runtime.session(), stringField(call.args, "ticket"));
        }},
        {"resource", "loadArchive", Authorized, [](Runtime& runtime, const ActionCall& call) {
            return runtime.resourceStore()->loadArchive(*runtime.session(), stringField(call.args, "name"),
                                                        stringField(call.args, "ticket"));
        }},
    };
    return routes;
}

Json Runtime::featureCall(const game::Feature& feature, std::string_view name, bool action, const cJSON* args,
                          game::FeatureBuffers buffers, FeatureCaller caller) {
    const game::FeatureCommand& command = game::FeatureRegistry::command(feature, name, action);
    if (command.internal && caller != FeatureCaller::LocalScript)
        throw Error("unsupported_operation", "该操作仅供本地脚本调用");
    if (command.binary != (buffers.output != nullptr))
        throw Error("invalid_argument", "该操作需要对应的 JNI 数据通道");
    editionService()->admit(command.access);
    const game::LoadNames loadNames = [this] { return itemNames(); };
    return command.invoke({*startupService(), name, args, loadNames, buffers});
}

Json Runtime::capabilities() const {
    Json result = object();
    cJSON_AddNumberToObject(result.get(), "controlVersion", 1);
    setString(result.get(), "clientVersion", auth::clientVersion);
    if (edition) setString(result.get(), "edition", std::string(edition->name()));
    cJSON* services = cJSON_AddArrayToObject(result.get(), "services");
    std::set<std::string_view> seen;
    const auto add = [&](std::string_view id) {
        if (seen.insert(id).second) cJSON_AddItemToArray(services, cJSON_CreateString(id.data()));
    };
    for (const QueryRoute& route : queries()) add(route.id);
    for (const ActionRoute& route : actions()) add(route.id);
    if (edition) {
        for (const QueryRoute& route : edition->queries()) add(route.id);
        for (const ActionRoute& route : edition->actions()) add(route.id);
    }
    for (const game::Feature& feature : game::FeatureRegistry::all()) add(feature.id);
    return result;
}

Json Runtime::query(const std::string& id, const std::string& what) {
    if (const game::Feature* feature = game::FeatureRegistry::find(id))
        return featureCall(*feature, what, false, nullptr);
    const std::shared_ptr<EditionServices> activeEdition = editionService();
    const auto dispatch = [&](std::span<const QueryRoute> table) -> std::optional<Json> {
        for (const QueryRoute& route : table) {
            if (route.id != id) continue;
            if (route.prefix && what.starts_with(route.name)) {
                activeEdition->admit(route.access);
                return route.handle(*this, std::string_view(what).substr(route.name.size()));
            }
            if (route.name == what) {
                activeEdition->admit(route.access);
                return route.handle(*this, {});
            }
        }
        return std::nullopt;
    };
    if (std::optional<Json> matched = dispatch(queries())) return std::move(*matched);
    if (std::optional<Json> matched = dispatch(activeEdition->queries())) return std::move(*matched);
    throw Error("unsupported_operation", "未知控制面查询 " + id + "/" + what);
}

Json Runtime::action(const std::string& id, const std::string& name, const cJSON* args,
                     game::FeatureBuffers buffers) {
    if (const game::Feature* feature = game::FeatureRegistry::find(id))
        return featureCall(*feature, name, true, args, buffers);
    const std::shared_ptr<EditionServices> activeEdition = editionService();
    const auto dispatch = [&](std::span<const ActionRoute> table) -> std::optional<Json> {
        for (const ActionRoute& route : table) {
            if (route.id != id) continue;
            const bool matches = route.matches ? route.matches(name) : route.name == name;
            if (!matches) continue;
            if (route.binary != (buffers.output != nullptr))
                throw Error("invalid_argument", "控制操作的 ByteBuffer 通道不匹配");
            activeEdition->admit(route.access);
            return route.handle(*this, {name, args, buffers});
        }
        return std::nullopt;
    };
    if (std::optional<Json> matched = dispatch(actions())) return std::move(*matched);
    if (std::optional<Json> matched = dispatch(activeEdition->actions())) return std::move(*matched);
    throw Error("unsupported_operation", "未知控制面操作 " + id + "/" + name);
}

Json Runtime::importPack(const std::string& name, const cJSON* args) {
    const std::shared_ptr<resource::PackLibrary> service = libraryStore();
    const std::shared_ptr<auth::Session> auth = session();
    const uint64_t generation = auth->resourceGeneration();
    const std::string ticket = stringField(args, "ticket");
    const auto checkpoint = [&] {
        service->checkImport(ticket);
        auth->publishResources(generation, [] {});
    };
    struct TicketGuard {
        resource::PackLibrary& store;
        const std::string& id;
        ~TicketGuard() { store.cancelImport(id); }
    } guard{*service, ticket};
    checkpoint();
    const std::filesystem::path source = name == "import" ? resourceStore()->archive(stringField(args, "name")) :
        std::filesystem::path("/proc/self/fd/" + std::to_string(integerField(args, "descriptor")));
    return service->importArchive(source, args, [&](const std::function<void()>& publish) {
        auth->publishResources(generation, [&] { service->publishImport(ticket, publish); });
    }, checkpoint);
}

}
