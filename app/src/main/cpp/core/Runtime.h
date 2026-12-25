#pragma once

#include "Edition.h"
#include "Json.h"
#include "platform/resource/ResourceStore.h"
#include "platform/auth/Session.h"
#include "game/Startup.h"
#include "platform/web/WebDocuments.h"
#include "platform/web/MusicCover.h"
#include "services/ScriptQueries.h"
#include "services/DisplayNames.h"
#include "services/Crafting.h"
#include "script/Scripts.h"
#include <memory>
#include <mutex>

namespace infinite {

class Runtime {
public:
    Json init(const cJSON* config);
    Json query(const std::string& id, const std::string& what);
    Json action(const std::string& id, const std::string& name, const cJSON* args,
        game::FeatureBuffers buffers = {});

    std::shared_ptr<EditionServices> editionService();
    std::shared_ptr<auth::Session> session();
    std::shared_ptr<resource::ResourceStore> resourceStore();
    std::shared_ptr<resource::PackLibrary> libraryStore();
    std::shared_ptr<game::Startup> startupService();
    std::shared_ptr<web::WebDocuments> webService();
    std::shared_ptr<web::MusicCover> musicService();
    std::shared_ptr<script::Scripts> scriptService();

private:
    static std::span<const QueryRoute> queries();
    static std::span<const ActionRoute> actions();
    Json capabilities() const;
    Json scriptShared(const std::shared_ptr<auth::Session>& auth,
                      const std::shared_ptr<resource::PackLibrary>& packLibrary,
                      const std::shared_ptr<game::Startup>& game,
                      const std::string& name, const cJSON* args);
    Json scriptQuery(const std::string& name, const cJSON* args);
    Json importPack(const std::string& name, const cJSON* args);
    enum class FeatureCaller { Native, LocalScript };
    Json featureCall(const game::Feature& feature, std::string_view name, bool action, const cJSON* args,
        game::FeatureBuffers buffers = {}, FeatureCaller caller = FeatureCaller::Native);
    std::shared_ptr<const DisplayNames> itemNames();
    std::shared_ptr<const Crafting> craftingService();

    std::mutex staticData;
    std::mutex initialization;
    std::string configuration;
    std::shared_ptr<EditionServices> edition;
    std::shared_ptr<auth::Session> authentication;
    std::shared_ptr<resource::ResourceStore> resources;
    std::shared_ptr<resource::PackLibrary> library;
    std::shared_ptr<game::Startup> startup;
    std::shared_ptr<web::WebDocuments> webDocuments;
    std::shared_ptr<web::MusicCover> music;
    std::shared_ptr<script::Scripts> scripts;
    std::shared_ptr<const DisplayNames> names;
    std::shared_ptr<const Crafting> crafting;
    ScriptQueries scriptQueries;
};

}
