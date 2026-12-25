#include "RenderAppearanceFeature.h"
#include "Startup.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <array>
#include <vector>

namespace infinite::game {
namespace {

constexpr std::array<std::string_view, 13> visualFeatures{
    "barrelRoll", "dynamicLight", "freeCam", "playerRender", "toolGlow", "depthOfField",
    "heartTrail", "subtleEffects", "entityOutline", "movementTrail", "chunkGrid",
    "soundShaping", "spatialAudio"};

double numberArgument(const FeatureCall& call, const char* key) {
    const cJSON* value = cJSON_GetObjectItemCaseSensitive(call.args, key);
    if (!cJSON_IsNumber(value) || !std::isfinite(value->valuedouble))
        throw Error("invalid_argument", std::string(key) + " 必须为有限数值");
    return value->valuedouble;
}

}

Json RenderAppearanceFeature::clientSettings(const FeatureCall& call) {
    Json result = object();
    cJSON_AddNumberToObject(result.get(), "schema", 1);
    cJSON_AddItemToObject(result.get(), "renderAppearance", call.game.renderAppearance.status().release());
    cJSON* features = cJSON_AddObjectToObject(result.get(), "features");
    cJSON* state = cJSON_AddObjectToObject(result.get(), "state");
    for (const std::string_view id : visualFeatures) {
        const Feature* feature = FeatureRegistry::find(id);
        assert(feature != nullptr);
        const FeatureCommand& status = FeatureRegistry::command(*feature, "status", false);
        Json value = status.invoke({call.game, "status", nullptr, call.loadNames, {}});
        cJSON_AddItemToObject(configurable(id) ? features : state, id.data(), value.release());
    }
    return result;
}

bool RenderAppearanceFeature::configurable(std::string_view id) {
    const Feature* feature = FeatureRegistry::find(id);
    if (!feature || !feature->settings) return false;
    return std::ranges::find(feature->actions, "configure", &FeatureCommand::name) != feature->actions.end();
}

Json RenderAppearanceFeature::configureClient(const FeatureCall& call) {
    const Json request = parse(stringField(call.args, "settings"));
    if (!cJSON_IsObject(request.get())) throw Error("invalid_argument", "视觉设置需要 JSON 对象");
    struct Previous { const Feature* feature; Json arguments; };
    std::vector<Previous> previous;
    const Json previousAppearance = call.game.renderAppearance.settings();
    bool appearanceChanged = false;
    const auto previousArguments = [&](const Feature& feature) {
        const FeatureCommand& status = FeatureRegistry::command(feature, "status", false);
        const Json current = status.invoke({call.game, "status", nullptr, call.loadNames, {}});
        const Json schema = feature.settings ? feature.settings() : Json(cJSON_CreateArray(), cJSON_Delete);
        Json arguments = object();
        for (const cJSON* field = schema.get()->child; field; field = field->next) {
            const std::string key = stringField(field, "key");
            const cJSON* value = cJSON_GetObjectItemCaseSensitive(current.get(), key.c_str());
            if (!value) throw Error("render_settings", "功能状态缺少可回滚配置 " + std::string(feature.id) + "/" + key);
            cJSON_AddItemToObject(arguments.get(), key.c_str(), cJSON_Duplicate(value, true));
        }
        return arguments;
    };
    const auto applyFeature = [&](const cJSON* item) {
        const std::string_view id = item->string;
        if (!configurable(id)) throw Error("invalid_argument", "不支持配置视觉功能 " + std::string(id));
        const Feature* feature = FeatureRegistry::find(id);
        const FeatureCommand& configure = FeatureRegistry::command(*feature, "configure", true);
        Json restore = previousArguments(*feature);
        previous.push_back({feature, std::move(restore)});
        const Json result = configure.invoke({call.game, "configure", item, call.loadNames, {}});
        const cJSON* accepted = cJSON_GetObjectItemCaseSensitive(result.get(), "accepted");
        if (accepted && !cJSON_IsTrue(accepted))
            throw Error("invalid_argument", "视觉功能配置未被接受 " + std::string(id));
    };
    try {
        for (const cJSON* item = request.get()->child; item; item = item->next) {
            const std::string_view key = item->string;
            if (key == "schema") {
                if (!cJSON_IsNumber(item) || item->valueint != 1)
                    throw Error("invalid_argument", "视觉设置 schema 版本无效");
                continue;
            }
            if (key == "features") {
                if (!cJSON_IsObject(item)) throw Error("invalid_argument", "features 需要对象");
                for (const cJSON* child = item->child; child; child = child->next) applyFeature(child);
                continue;
            }
            if (key == "state") {
                if (!cJSON_IsObject(item)) throw Error("invalid_argument", "state 需要对象");
                continue;
            }
            if (key == "renderAppearance") {
                appearanceChanged = true;
                call.game.renderAppearance.configure(*item);
                continue;
            }
            if (key == "renderScale") {
                if (!cJSON_IsObject(item)) throw Error("invalid_argument", "renderScale 需要对象");
                appearanceChanged = true;
                for (const cJSON* scale = item->child; scale; scale = scale->next) {
                    if (!cJSON_IsNumber(scale) || !std::isfinite(scale->valuedouble))
                        throw Error("invalid_argument", "渲染缩放必须为数值");
                    call.game.renderAppearance.configureScale(scale->string, scale->valuedouble);
                }
                continue;
            }
            if (key == "renderStyle") {
                if (!cJSON_IsObject(item)) throw Error("invalid_argument", "renderStyle 需要对象");
                appearanceChanged = true;
                for (const cJSON* style = item->child; style; style = style->next) {
                    if (!cJSON_IsObject(style)) throw Error("invalid_argument", "渲染样式必须为对象");
                    const std::string color = stringField(style, "color");
                    const cJSON* glow = cJSON_GetObjectItemCaseSensitive(style, "glowPercent");
                    if (!cJSON_IsNumber(glow) || !std::isfinite(glow->valuedouble))
                        throw Error("invalid_argument", "glowPercent 必须为数值");
                    call.game.renderAppearance.configureStyle(style->string, color, glow->valuedouble);
                }
                continue;
            }
            applyFeature(item);
        }
    } catch (const Error&) {
        for (auto entry = previous.rbegin(); entry != previous.rend(); ++entry) {
            const FeatureCommand& configure = FeatureRegistry::command(*entry->feature, "configure", true);
            configure.invoke({call.game, "configure", entry->arguments.get(), call.loadNames, {}});
        }
        if (appearanceChanged) call.game.renderAppearance.configure(*previousAppearance);
        throw;
    }
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "accepted", true);
    cJSON_AddItemToObject(result.get(), "settings", call.game.renderAppearance.settings().release());
    return result;
}

Feature RenderAppearanceFeature::descriptor() {
    return Feature{"renderAppearance", "渲染样式", "视觉",
        {{"status", ControlAccess::Authorized, [](const FeatureCall& call) {
            return call.game.renderAppearance.status();
        }}, {"clientSettings", ControlAccess::Authorized, clientSettings}},
        {{"configure", ControlAccess::Authorized, [](const FeatureCall& call) {
            return call.game.renderAppearance.configure(*call.args);
        }}, {"scale", ControlAccess::Authorized, [](const FeatureCall& call) {
            return call.game.renderAppearance.configureScale(stringField(call.args, "name"),
                numberArgument(call, "percent"));
        }}, {"style", ControlAccess::Authorized, [](const FeatureCall& call) {
            return call.game.renderAppearance.configureStyle(stringField(call.args, "effect"),
                stringField(call.args, "color"), numberArgument(call, "glowPercent"));
        }}, {"readScale", ControlAccess::Authorized, [](const FeatureCall& call) {
            Json result = object();
            cJSON_AddNumberToObject(result.get(), "percent",
                call.game.renderAppearance.scalePercent(stringField(call.args, "name")));
            return result;
        }}, {"readStyle", ControlAccess::Authorized, [](const FeatureCall& call) {
            return call.game.renderAppearance.style(stringField(call.args, "effect"));
        }}, {"configureClient", ControlAccess::Authorized, configureClient}},
        RenderAppearance::schema};
}

}

