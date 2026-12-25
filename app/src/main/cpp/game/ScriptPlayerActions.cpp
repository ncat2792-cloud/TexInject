#include "ScriptPlayerActions.h"
#include "Startup.h"
#include <algorithm>
#include <cassert>
#include <charconv>
#include <cmath>
#include <vector>

namespace infinite::game {
namespace {
constexpr size_t maxTicketsPerOwner = 32;
constexpr int32_t horizontalLimit = 30000000;
constexpr int32_t verticalLimit = 4096;

uint64_t parseEntityKey(std::string_view key) {
    if (key.empty() || key.front() == '0') throw Error("script_argument", "无效的实体键");
    uint64_t value = 0;
    const char* end = key.data() + key.size();
    const std::from_chars_result parsed = std::from_chars(key.data(), end, value);
    if (parsed.ec != std::errc{} || parsed.ptr != end || !value)
        throw Error("script_argument", "无效的实体键");
    return value;
}

double finiteNumber(const cJSON* object, const char* key, double minimum, double maximum) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(object, key);
    if (!cJSON_IsNumber(item) || !std::isfinite(item->valuedouble) ||
        item->valuedouble < minimum || item->valuedouble > maximum)
        throw Error("script_argument", std::string("动作参数超出范围: ") + key);
    return item->valuedouble;
}

unsigned frameCount(const cJSON* object, unsigned maximum) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(object, "frames");
    if (!item) return 1;
    if (!cJSON_IsNumber(item) || !std::isfinite(item->valuedouble) ||
        std::floor(item->valuedouble) != item->valuedouble ||
        item->valuedouble < 1 || item->valuedouble > static_cast<double>(maximum))
        throw Error("script_argument", "frames 参数超出允许范围");
    return static_cast<unsigned>(item->valueint);
}

PlayerActions::Block parseBlock(const cJSON* object) {
    const int64_t x = integerField(object, "x");
    const int64_t y = integerField(object, "y");
    const int64_t z = integerField(object, "z");
    if (x < -horizontalLimit || x > horizontalLimit || y < -verticalLimit || y > verticalLimit ||
        z < -horizontalLimit || z > horizontalLimit)
        throw Error("script_argument", "方块坐标超出世界范围");
    int64_t face = 0;
    if (cJSON_HasObjectItem(object, "face")) face = integerField(object, "face");
    if (face < 0 || face > 5) throw Error("script_argument", "方块朝向面需为 0..5");
    return {static_cast<int32_t>(x), static_cast<int32_t>(y), static_cast<int32_t>(z), static_cast<uint8_t>(face)};
}

std::array<float, 3> parseClick(const cJSON* object) {
    const cJSON* click = cJSON_GetObjectItemCaseSensitive(object, "click");
    if (!click) return {0.5f, 0.5f, 0.5f};
    if (!cJSON_IsArray(click) || cJSON_GetArraySize(click) != 3)
        throw Error("script_argument", "click 需要长度为 3 的数组");
    std::array<float, 3> result{};
    for (int i = 0; i < 3; ++i) {
        const cJSON* value = cJSON_GetArrayItem(click, i);
        if (!cJSON_IsNumber(value) || !std::isfinite(value->valuedouble) ||
            value->valuedouble < 0.0 || value->valuedouble > 1.0)
            throw Error("script_argument", "click 分量需在 0..1 之间");
        result[static_cast<size_t>(i)] = static_cast<float>(value->valuedouble);
    }
    return result;
}

std::optional<PlayerActions::Request::HeldStack> parseHeld(const cJSON* object) {
    const cJSON* held = cJSON_GetObjectItemCaseSensitive(object, "held");
    if (!held || cJSON_IsNull(held)) return std::nullopt;
    if (!cJSON_IsObject(held)) throw Error("script_argument", "held 必须为对象");
    const int64_t slot = integerField(held, "slot");
    const int64_t networkId = integerField(held, "networkId");
    if (slot < 0 || slot > 8 || networkId <= 0 || networkId > INT32_MAX)
        throw Error("script_argument", "held 槽位或网络堆叠 ID 无效");
    return PlayerActions::Request::HeldStack{static_cast<uint8_t>(slot), static_cast<int32_t>(networkId)};
}

uint64_t parseEntityTarget(const cJSON* object, uint64_t currentWorld) {
    const cJSON* entity = cJSON_GetObjectItemCaseSensitive(object, "entity");
    if (!cJSON_IsObject(entity)) throw Error("script_argument", "entity 必须为实体句柄对象");
    const std::string key = stringField(entity, "key");
    const std::string revision = stringField(entity, "worldRevision");
    if (revision != std::to_string(currentWorld)) throw Error("world_changed", "world_changed");
    return parseEntityKey(key);
}

void addPoint(cJSON* target, double x, double y, double z) {
    cJSON_AddNumberToObject(target, "x", x);
    cJSON_AddNumberToObject(target, "y", y);
    cJSON_AddNumberToObject(target, "z", z);
}
}

const char* ScriptPlayerActions::kindName(PlayerActions::Kind kind) {
    switch (kind) {
    case PlayerActions::Kind::Look: return "look";
    case PlayerActions::Kind::Move: return "move";
    case PlayerActions::Kind::Jump: return "jump";
    case PlayerActions::Kind::Mine: return "mine";
    case PlayerActions::Kind::Place: return "place";
    case PlayerActions::Kind::Use: return "use";
    case PlayerActions::Kind::Attack: return "attack";
    case PlayerActions::Kind::Interact: return "interact";
    case PlayerActions::Kind::Count: break;
    }
    return "unknown";
}

const char* ScriptPlayerActions::stateName(PlayerActions::State state) {
    switch (state) {
    case PlayerActions::State::Queued: return "queued";
    case PlayerActions::State::Active: return "active";
    case PlayerActions::State::Applied: return "applied";
    case PlayerActions::State::Submitted: return "submitted";
    case PlayerActions::State::Observed: return "observed";
    case PlayerActions::State::Rejected: return "rejected";
    case PlayerActions::State::Cancelled: return "cancelled";
    case PlayerActions::State::Uncertain: return "uncertain";
    }
    return "rejected";
}

PlayerActions::Kind ScriptPlayerActions::parseKind(std::string_view name) {
    if (name == "look") return PlayerActions::Kind::Look;
    if (name == "move") return PlayerActions::Kind::Move;
    if (name == "jump") return PlayerActions::Kind::Jump;
    if (name == "mine") return PlayerActions::Kind::Mine;
    if (name == "place") return PlayerActions::Kind::Place;
    if (name == "use") return PlayerActions::Kind::Use;
    if (name == "attack") return PlayerActions::Kind::Attack;
    if (name == "interact") return PlayerActions::Kind::Interact;
    throw Error("script_argument", "未知玩家动作类型");
}

Json ScriptPlayerActions::describeTicket(const std::string& ticket, const Entry& entry) {
    const PlayerActions::Result status = entry.handle->status();
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "ready", true);
    setString(result.get(), "ticket", ticket);
    setString(result.get(), "kind", kindName(entry.kind));
    setString(result.get(), "state", stateName(status.state));
    if (status.reason && status.reason[0]) setString(result.get(), "reason", status.reason);
    else cJSON_AddNullToObject(result.get(), "reason");
    setString(result.get(), "worldRevision", std::to_string(entry.world));
    return result;
}

void ScriptPlayerActions::pruneOwner(const std::string& owner) {
    std::vector<std::string> terminalKeys;
    for (const auto& [key, entry] : tickets) {
        if (entry.owner == owner && PlayerActions::terminal(entry.handle->status().state))
            terminalKeys.push_back(key);
    }
    while (terminalKeys.size() > maxTicketsPerOwner) {
        tickets.erase(terminalKeys.front());
        terminalKeys.erase(terminalKeys.begin());
    }
}

Json ScriptPlayerActions::script(Startup& startup, const cJSON& request) {
    const std::string command = stringField(&request, "command");
    const std::string owner = stringField(&request, "owner");
    if (command == "capabilities") {
        Json result = object();
        cJSON_AddBoolToObject(result.get(), "ready", true);
        for (size_t i = 0; i < static_cast<size_t>(PlayerActions::Kind::Count); ++i) {
            const PlayerActions::Kind kind = static_cast<PlayerActions::Kind>(i);
            cJSON_AddBoolToObject(result.get(), kindName(kind), startup.playerActionPort.ready(kind));
        }
        return result;
    }
    if (command == "status" || command == "cancel") {
        const std::string ticket = stringField(&request, "ticket");
        std::lock_guard lock(mutex);
        const auto found = tickets.find(ticket);
        if (found == tickets.end() || found->second.owner != owner)
            throw Error("script_argument", "动作票据不存在或不属于当前脚本");
        if (command == "cancel") found->second.handle->cancel();
        return describeTicket(ticket, found->second);
    }
    if (command != "submit") throw Error("script_argument", "未知玩家动作命令");

    const PlayerActions::Kind kind = parseKind(stringField(&request, "kind"));
    const uint64_t world = startup.worlds.revision();
    if (!startup.visibleWorld || !startup.playerActionPort.ready(kind)) {
        Json result = object();
        cJSON_AddBoolToObject(result.get(), "ready", false);
        setString(result.get(), "ticket", "");
        setString(result.get(), "kind", kindName(kind));
        setString(result.get(), "state", "rejected");
        setString(result.get(), "reason", startup.visibleWorld ? "action_unavailable" : "world_unavailable");
        setString(result.get(), "worldRevision", std::to_string(world));
        return result;
    }

    PlayerActions::Request action{};
    action.world = world;
    action.kind = kind;
    const cJSON* restore = cJSON_GetObjectItemCaseSensitive(&request, "restoreView");
    if (restore && cJSON_IsBool(restore)) action.restoreView = cJSON_IsTrue(restore);

    if (kind == PlayerActions::Kind::Look) {
        action.angles.yaw = static_cast<float>(finiteNumber(&request, "yaw", -3600.0, 3600.0));
        action.angles.pitch = static_cast<float>(finiteNumber(&request, "pitch", -90.0, 90.0));
        action.frames = frameCount(&request, 60);
    } else if (kind == PlayerActions::Kind::Move) {
        action.forward = cJSON_HasObjectItem(&request, "forward") ? static_cast<float>(finiteNumber(&request, "forward", -1.0, 1.0)) : 0.0f;
        action.strafe = cJSON_HasObjectItem(&request, "strafe") ? static_cast<float>(finiteNumber(&request, "strafe", -1.0, 1.0)) : 0.0f;
        action.frames = frameCount(&request, 60);
    } else if (kind == PlayerActions::Kind::Jump) {
        action.frames = frameCount(&request, 20);
    } else if (kind == PlayerActions::Kind::Mine) {
        action.frames = frameCount(&request, 60);
        if (cJSON_HasObjectItem(&request, "x")) {
            action.targeting = PlayerActions::Targeting::ExplicitBlock;
            action.block = parseBlock(&request);
        }
    } else if (kind == PlayerActions::Kind::Place) {
        action.click = parseClick(&request);
        action.held = parseHeld(&request);
        if (cJSON_HasObjectItem(&request, "x")) {
            action.targeting = PlayerActions::Targeting::ExplicitBlock;
            action.block = parseBlock(&request);
        }
    } else if (kind == PlayerActions::Kind::Use) {
        action.frames = frameCount(&request, 60);
        action.held = parseHeld(&request);
    } else if (kind == PlayerActions::Kind::Attack) {
        if (cJSON_HasObjectItem(&request, "entity") && !cJSON_IsNull(cJSON_GetObjectItemCaseSensitive(&request, "entity"))) {
            action.targeting = PlayerActions::Targeting::ExplicitEntity;
            action.entity = parseEntityTarget(&request, world);
        }
    } else if (kind == PlayerActions::Kind::Interact) {
        action.click = parseClick(&request);
        if (cJSON_HasObjectItem(&request, "entity") && !cJSON_IsNull(cJSON_GetObjectItemCaseSensitive(&request, "entity"))) {
            action.targeting = PlayerActions::Targeting::ExplicitEntity;
            action.entity = parseEntityTarget(&request, world);
        } else if (cJSON_HasObjectItem(&request, "x")) {
            action.targeting = PlayerActions::Targeting::ExplicitBlock;
            action.block = parseBlock(&request);
        }
    }

    PlayerActions::Handle handle = startup.playerActions.submit(std::move(action));
    std::lock_guard lock(mutex);
    const std::string ticket = std::to_string(++nextTicket);
    const Entry entry{owner, kind, world, std::move(handle)};
    tickets.emplace(ticket, entry);
    pruneOwner(owner);
    return describeTicket(ticket, entry);
}

void ScriptPlayerActions::retire(const std::string& owner) {
    std::lock_guard lock(mutex);
    for (auto it = tickets.begin(); it != tickets.end();) {
        if (it->second.owner == owner) {
            it->second.handle->cancel();
            it = tickets.erase(it);
        } else {
            ++it;
        }
    }
}

void ScriptPlayerActions::observeAttack(uint64_t world, std::array<double, 3> point) {
    Json attackFields = object();
    addPoint(attackFields.get(), point[0], point[1], point[2]);
    attackHistory.record(world, std::move(attackFields));
    Json swingFields = object();
    setString(swingFields.get(), "source", "attack");
    addPoint(swingFields.get(), point[0], point[1], point[2]);
    swingHistory.record(world, std::move(swingFields));
}

void ScriptPlayerActions::observeFishingBite(uint64_t world, uint32_t entity) {
    Json fields = object();
    setString(fields.get(), "event", "bite");
    cJSON_AddNumberToObject(fields.get(), "entity", static_cast<double>(entity));
    fishingBiteHistory.record(world, std::move(fields));
}

Json ScriptPlayerActions::events(Startup& startup, std::string_view type, std::string_view expectedWorld, std::string_view cursor) {
    const uint64_t currentWorld = startup.worlds.revision();
    if (type == "sound") {
        if (!startup.soundEvents.ready()) throw Error("event_observer_unavailable", "event_observer_unavailable");
        return startup.soundEvents.events(currentWorld, expectedWorld, cursor);
    }
    if (type == "fishingBite") {
        if (!startup.autoFishing.hookInstalled()) throw Error("event_observer_unavailable", "event_observer_unavailable");
        return fishingBiteHistory.read(currentWorld, expectedWorld, cursor);
    }
    if (type == "attack") {
        if (!startup.playerActionPort.observationReady()) throw Error("event_observer_unavailable", "event_observer_unavailable");
        return attackHistory.read(currentWorld, expectedWorld, cursor);
    }
    if (type == "swing") {
        if (!startup.playerActionPort.observationReady() && !startup.miningObservation.ready())
            throw Error("event_observer_unavailable", "event_observer_unavailable");
        return swingHistory.read(currentWorld, expectedWorld, cursor);
    }
    if (type == "jump") {
        if (!startup.playerEnvironment.ready(PlayerEnvironment::Kind::Spatial))
            throw Error("event_observer_unavailable", "event_observer_unavailable");
        return jumpHistory.read(currentWorld, expectedWorld, cursor);
    }
    if (type == "hurt") {
        if (!startup.playerEnvironment.ready(PlayerEnvironment::Kind::Health))
            throw Error("event_observer_unavailable", "event_observer_unavailable");
        return hurtHistory.read(currentWorld, expectedWorld, cursor);
    }
    if (type == "itemRelease") {
        if (!startup.playerEnvironment.ready(PlayerEnvironment::Kind::State))
            throw Error("event_observer_unavailable", "event_observer_unavailable");
        return itemReleaseHistory.read(currentWorld, expectedWorld, cursor);
    }
    throw Error("event_observer_unavailable", "event_observer_unavailable");
}

void ScriptPlayerActions::tick(Startup& startup, void* game) {
    if (!startup.visibleWorld || !startup.authentication.authorized() || !startup.clients.ready() ||
        !startup.playerEnvironment.ready(PlayerEnvironment::Kind::Spatial)) {
        sampled.valid = false;
        return;
    }
    void* client = startup.clients.primary(game);
    void* player = client ? startup.clients.player(client) : nullptr;
    if (!player) {
        sampled.valid = false;
        return;
    }
    const uint64_t revision = startup.worlds.revision();
    if (sampled.world != revision) sampled = PlayerState{.world = revision};

    const Json env = startup.playerEnvironment.capture(player, client, 0, 0, 0, revision);
    const cJSON* sample = cJSON_GetObjectItemCaseSensitive(env.get(), "sample");
    if (!cJSON_IsObject(sample)) return;

    const cJSON* xItem = cJSON_GetObjectItemCaseSensitive(sample, "x");
    const cJSON* yItem = cJSON_GetObjectItemCaseSensitive(sample, "y");
    const cJSON* zItem = cJSON_GetObjectItemCaseSensitive(sample, "z");
    const cJSON* feetItem = cJSON_GetObjectItemCaseSensitive(sample, "feetY");
    const cJSON* groundItem = cJSON_GetObjectItemCaseSensitive(sample, "onGround");
    if (!cJSON_IsNumber(xItem) || !cJSON_IsNumber(yItem) || !cJSON_IsNumber(zItem) ||
        !cJSON_IsNumber(feetItem) || !cJSON_IsBool(groundItem)) return;

    const double x = xItem->valuedouble, y = yItem->valuedouble, z = zItem->valuedouble;
    const double feetY = feetItem->valuedouble;
    const bool onGround = cJSON_IsTrue(groundItem);
    const cJSON* usingItemObj = cJSON_GetObjectItemCaseSensitive(sample, "usingItem");
    const bool usingItem = cJSON_IsBool(usingItemObj) && cJSON_IsTrue(usingItemObj);
    const cJSON* healthObj = cJSON_GetObjectItemCaseSensitive(sample, "health");
    const cJSON* maxHealthObj = cJSON_GetObjectItemCaseSensitive(sample, "maxHealth");
    const cJSON* lifeObj = cJSON_GetObjectItemCaseSensitive(sample, "entityLife");
    const bool hasHealth = cJSON_IsNumber(healthObj) && cJSON_IsNumber(maxHealthObj) && cJSON_IsString(lifeObj);
    const double health = hasHealth ? healthObj->valuedouble : 0.0;
    const double maxHealth = hasHealth ? maxHealthObj->valuedouble : 0.0;
    const std::string life = hasHealth ? lifeObj->valuestring : "";

    if (sampled.valid) {
        if (sampled.onGround && !onGround && feetY > sampled.feetY + 0.01) {
            Json fields = object();
            addPoint(fields.get(), x, y, z);
            jumpHistory.record(revision, std::move(fields));
        }
        if (hasHealth && !sampled.entityLife.empty() && sampled.entityLife == life && health < sampled.health) {
            Json fields = object();
            cJSON_AddNumberToObject(fields.get(), "previousHealth", sampled.health);
            cJSON_AddNumberToObject(fields.get(), "health", health);
            cJSON_AddNumberToObject(fields.get(), "damage", sampled.health - health);
            cJSON_AddNumberToObject(fields.get(), "maxHealth", maxHealth);
            addPoint(fields.get(), x, y, z);
            hurtHistory.record(revision, std::move(fields));
        }
        if (sampled.usingItem && !usingItem) {
            Json fields = object();
            addPoint(fields.get(), x, y, z);
            if (startup.inventoryReader.ready())
                cJSON_AddNumberToObject(fields.get(), "slot", startup.inventoryReader.selectedHotbar(player));
            itemReleaseHistory.record(revision, std::move(fields));
        }
    }

    if (startup.miningObservation.ready()) {
        const MiningObservation::Sample miningSample = startup.miningObservation.sample(revision, player);
        const bool miningNow = miningSample.pulse.has_value();
        if (miningNow) {
            const std::array<int32_t, 3> block{miningSample.pulse->position.x, miningSample.pulse->position.y, miningSample.pulse->position.z};
            if (!sampled.mining || sampled.miningBlock != block) {
                Json fields = object();
                setString(fields.get(), "source", "mining");
                addPoint(fields.get(), x, y, z);
                swingHistory.record(revision, std::move(fields));
            }
            sampled.miningBlock = block;
        }
        sampled.mining = miningNow;
    }

    sampled.valid = true;
    sampled.onGround = onGround;
    sampled.usingItem = usingItem;
    sampled.feetY = feetY;
    sampled.health = health;
    sampled.entityLife = life;
}

void ScriptPlayerActions::reset(FeatureReset reason) {
    if (reason == FeatureReset::Pause) return;
    std::lock_guard lock(mutex);
    for (auto& [key, entry] : tickets) entry.handle->cancel();
    tickets.clear();
    sampled = PlayerState{};
}

Feature ScriptPlayerActions::descriptor() {
    Feature feature{"playerActions", "玩家动作", "自动化",
        {{"status", ControlAccess::Authorized, [](const FeatureCall& call) {
            Json request = object();
            setString(request.get(), "command", "capabilities");
            setString(request.get(), "owner", "");
            return call.game.scriptPlayerActions.script(call.game, *request);
        }}},
        {{"script", ControlAccess::Authorized, [](const FeatureCall& call) {
            return call.game.scriptPlayerActions.script(call.game, *call.args);
        }, false, true},
         {"retire", ControlAccess::Public, [](const FeatureCall& call) {
            call.game.scriptPlayerActions.retire(stringField(call.args, "owner"));
            return object();
        }, false, true}}};
    feature.tick = [](Startup& game, void* client) { game.scriptPlayerActions.tick(game, client); };
    feature.reset = [](Startup& game, FeatureReset reason) { game.scriptPlayerActions.reset(reason); };
    return feature;
}

}
