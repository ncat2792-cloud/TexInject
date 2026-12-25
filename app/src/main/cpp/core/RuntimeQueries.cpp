#include "Runtime.h"
#include "services/StructureSearch.h"
#include <cassert>

namespace infinite {

Json Runtime::scriptQuery(const std::string& name, const cJSON* args) {
    const std::string owner = stringField(args, "owner");
    const std::shared_ptr<auth::Session> authorization = session();
    const uint64_t generation = authorization->resourceGeneration();
    const std::string document = stringField(args, "document") + '\0' + std::to_string(generation);
    if (name == "take") {
        const std::string ticket = stringField(args, "ticket");
        Json result(nullptr, cJSON_Delete);
        authorization->publishResources(generation, [&] { result = scriptQueries.take(owner, document, ticket); },
                                        auth::scriptCapability);
        return result;
    }
    const auto start = [&](std::function<Json()> read) {
        return scriptQueries.start(owner, document, [authorization, generation, read = std::move(read)] {
            authorization->publishResources(generation, [] {}, auth::scriptCapability);
            Json result = read();
            authorization->publishResources(generation, [] {}, auth::scriptCapability);
            return result;
        });
    };
    if (name == "requestStructureCandidate") {
        const cJSON* arguments = cJSON_GetObjectItemCaseSensitive(args, "arguments");
        const std::optional<StructureSearch> search = StructureSearch::from(arguments);
        Json result = object();
        std::string ticket;
        if (search) ticket = start([query = *search] { return query.result(); });
        setString(result.get(), "ticket", ticket);
        return result;
    }
    if (Crafting::supports(name)) {
        Json result = object();
        const cJSON* arguments = cJSON_GetObjectItemCaseSensitive(args, "arguments");
        std::string ticket;
        if (Crafting::validArguments(name, arguments)) {
            const std::shared_ptr<cJSON> copy(cJSON_Duplicate(arguments, true), cJSON_Delete);
            ticket = start([this, name, copy] { return craftingService()->query(name, copy.get(), *itemNames()); });
        }
        setString(result.get(), "ticket", ticket);
        return result;
    }
    if (BlockQueries::supports(name) && name != "readScriptEnvironment") {
        auto result = object();
        const auto* arguments = cJSON_GetObjectItemCaseSensitive(args, "arguments");
        std::string ticket;
        if (BlockQueries::validArguments(name, arguments)) {
            const auto startup = startupService();
            auto copy = std::shared_ptr<cJSON>(cJSON_Duplicate(arguments, true), cJSON_Delete);
            ticket = start([startup, name, copy] {
                return startup->scriptBlocks(name, copy.get());
            });
        }
        setString(result.get(), "ticket", ticket);
        return result;
    }
    if (name == "requestPackLibrary") {
        const std::shared_ptr<resource::PackLibrary> library = libraryStore();
        Json result = object();
        setString(result.get(), "ticket", start([library] { return library->scriptSnapshot(); }));
        return result;
    }
    if (name == "requestChestMemoryPage") {
        const cJSON* arguments = cJSON_GetObjectItemCaseSensitive(args, "arguments");
        if (!ChestMemory::validPage(arguments)) throw Error("invalid_argument", "箱子记忆查询参数无效");
        const std::shared_ptr<game::Startup> startup = startupService();
        const std::shared_ptr<cJSON> copy(cJSON_Duplicate(arguments, true), cJSON_Delete);
        Json result = object();
        setString(result.get(), "ticket", start([startup, copy] { return startup->chestPage(*copy); }));
        return result;
    }
    if (name == "requestAtlasTravelState") {
        const std::shared_ptr<game::Startup> startup = startupService();
        Json result = object();
        setString(result.get(), "ticket", start([startup] { return startup->atlasState(); }));
        return result;
    }
    const std::shared_ptr<game::Startup> startup = startupService();
    Json result = object();
    setString(result.get(), "ticket", start([startup, name] {
        if (name == "requestPlayerInventory") return startup->scriptPlayerInventory();
        if (name == "requestPlayerEnvironment") return startup->scriptPlayerEnvironment(0, -1, 0);
        assert(name == "requestWorldIdentity");
        return startup->scriptWorldIdentity();
    }));
    return result;
}

}
