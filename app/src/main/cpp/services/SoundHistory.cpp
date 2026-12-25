#include "SoundHistory.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstring>
#include <utility>

namespace infinite {
namespace {

constexpr unsigned char printableStart = 0x20;
constexpr unsigned char printableEnd = 0x7e;
constexpr double minimumDirectionDistance = 0.05;

struct LocalizedToken {
    std::string_view source;
    std::string_view label;
};

constexpr LocalizedToken localizedTokens[] = {
    {"ambient", "环境"}, {"weather", "天气"}, {"rain", "雨声"}, {"thunder", "雷声"},
    {"music", "音乐"}, {"record", "唱片"}, {"note", "音符"}, {"jukebox", "唱片机"},
    {"mob", "生物"}, {"entity", "实体"}, {"zombie", "僵尸"}, {"skeleton", "骷髅"},
    {"creeper", "苦力怕"}, {"spider", "蜘蛛"}, {"enderman", "末影人"}, {"villager", "村民"},
    {"chicken", "鸡"}, {"cow", "牛"}, {"pig", "猪"}, {"sheep", "羊"}, {"wolf", "狼"},
    {"cat", "猫"}, {"horse", "马"}, {"llama", "羊驼"}, {"fox", "狐狸"}, {"bee", "蜜蜂"},
    {"panda", "熊猫"}, {"parrot", "鹦鹉"}, {"goat", "山羊"}, {"frog", "青蛙"}, {"axolotl", "美西螈"},
    {"allay", "悦灵"}, {"bat", "蝙蝠"}, {"slime", "史莱姆"}, {"witch", "女巫"}, {"drowned", "溺尸"},
    {"phantom", "幻翼"}, {"guardian", "守卫者"}, {"shulker", "潜影贝"}, {"pillager", "掠夺者"},
    {"ravager", "劫掠兽"}, {"warden", "监守者"}, {"piglin", "猪灵"}, {"hoglin", "疣猪兽"},
    {"zoglin", "僵尸疣猪兽"}, {"ghast", "恶魂"}, {"blaze", "烈焰人"}, {"strider", "炽足兽"},
    {"magma", "岩浆怪"}, {"wither", "凋灵"}, {"ender", "末影"}, {"dragon", "龙"},
    {"iron", "铁"}, {"golem", "傀儡"}, {"player", "玩家"}, {"say", "叫声"}, {"idle", "低鸣"},
    {"angry", "愤怒"}, {"admire", "端详"}, {"celebrate", "庆祝"}, {"retreat", "撤退"},
    {"jealous", "警戒"}, {"snort", "哼声"}, {"screech", "尖啸"}, {"hurt", "受伤"},
    {"death", "死亡"}, {"attack", "攻击"}, {"explode", "爆炸"}, {"explosion", "爆炸"},
    {"hit", "命中"}, {"swing", "挥动"}, {"step", "脚步"}, {"jump", "跳跃"}, {"land", "落地"},
    {"gallop", "疾驰"}, {"flap", "振翅"}, {"swim", "游泳"}, {"breath", "呼吸"},
    {"shoot", "发射"}, {"charge", "蓄力"}, {"fuse", "引信"}, {"burn", "燃烧"},
    {"crackle", "噼啪"}, {"fizz", "嘶嘶"}, {"pop", "冒泡"}, {"burp", "打嗝"},
    {"block", "方块"}, {"item", "物品"}, {"armor", "盔甲"}, {"xp", "经验"}, {"orb", "经验球"},
    {"levelup", "升级"}, {"place", "放置"}, {"break", "破坏"}, {"dig", "挖掘"},
    {"eat", "进食"}, {"drink", "饮用"}, {"equip", "装备"}, {"click", "点击"},
    {"chest", "箱子"}, {"barrel", "木桶"}, {"hopper", "漏斗"}, {"furnace", "熔炉"},
    {"campfire", "营火"}, {"beacon", "信标"}, {"conduit", "潮涌核心"},
    {"open", "打开"}, {"close", "关闭"}, {"door", "门"}, {"trapdoor", "活板门"},
    {"button", "按钮"}, {"lever", "拉杆"}, {"piston", "活塞"}, {"bell", "钟"},
    {"random", "事件"}, {"ui", "界面"}, {"water", "水"}, {"lava", "岩浆"},
    {"fire", "火焰"}, {"portal", "传送门"}, {"bubble", "气泡"}, {"splash", "溅水"},
    {"glass", "玻璃"}, {"stone", "石头"}, {"deepslate", "深板岩"}, {"wood", "木头"},
    {"grass", "草"}, {"sand", "沙子"}, {"gravel", "沙砾"}, {"snow", "雪"},
    {"ice", "冰"}, {"metal", "金属"}, {"copper", "铜"}, {"anvil", "铁砧"},
    {"nylium", "菌岩"}, {"netherrack", "下界岩"}, {"basalt", "玄武岩"}, {"soul", "灵魂"},
    {"crimson", "绯红"}, {"warped", "诡异"}, {"nether", "下界"}, {"end", "末地"},
    {"amethyst", "紫水晶"}, {"chime", "风铃"}, {"sculk", "幽匿"},
    {"bow", "弓"}, {"arrow", "箭"}, {"crossbow", "弩"}, {"trident", "三叉戟"},
    {"shield", "盾牌"}, {"lightning", "闪电"}, {"wind", "风"}, {"cave", "洞穴"},
    {"underwater", "水下"}, {"elytra", "鞘翅"}, {"fishing", "钓鱼"}, {"reel", "收线"}, {"cast", "抛竿"}
};

bool delimiter(char value) {
    return value == '.' || value == '_' || value == '-' || value == ':';
}

std::string_view localized(std::string_view token) {
    for (const LocalizedToken& entry : localizedTokens) {
        if (entry.source == token) return entry.label;
    }
    return token;
}

std::optional<std::string_view> component(std::string_view name, size_t& cursor) {
    while (cursor < name.size() && delimiter(name[cursor])) ++cursor;
    if (cursor == name.size()) return std::nullopt;
    const size_t begin = cursor;
    while (cursor < name.size() && !delimiter(name[cursor])) ++cursor;
    return name.substr(begin, cursor - begin);
}

bool contains(std::string_view name, std::string_view value) {
    return name.find(value) != std::string_view::npos;
}

double millisecondsSince(std::chrono::steady_clock::time_point now, std::chrono::steady_clock::time_point then) {
    return std::chrono::duration<double, std::milli>(now - then).count();
}

bool sameDirection(const std::array<float, 3>& first, const std::array<float, 3>& second) {
    return std::abs(first[0] - second[0]) <= 2.0f && std::abs(first[1] - second[1]) <= 2.0f &&
        std::abs(first[2] - second[2]) <= 2.0f;
}

}

SoundHistory::Category SoundHistory::classify(std::string_view name) {
    if (contains(name, "record") || contains(name, "music") || name.starts_with("note.")) return Category::Music;
    if (contains(name, "weather") || contains(name, "thunder") || contains(name, "rain.")) return Category::Weather;
    if (contains(name, "explode") || contains(name, "explosion") || contains(name, "hurt") ||
        contains(name, "attack") || contains(name, "fuse")) return Category::Combat;
    if (name.starts_with("mob.") || name.starts_with("entity.")) return Category::Mob;
    if (name.starts_with("ui.") || contains(name, "click") || contains(name, "chest") || contains(name, "door") ||
        contains(name, "button") || contains(name, "lever")) return Category::Interaction;
    if (contains(name, "step") || contains(name, "jump") || contains(name, "land") ||
        name.starts_with("crossbow.") || name.starts_with("bow.")) return Category::Movement;
    if (name.starts_with("block.") || name.starts_with("dig.") || contains(name, "break") ||
        contains(name, "place")) return Category::Block;
    if (name.starts_with("ambient.") || contains(name, "water") || contains(name, "fire") ||
        contains(name, "portal") || contains(name, "wind")) return Category::Ambient;
    return Category::Other;
}

std::string SoundHistory::categoryName(Category category) {
    switch (category) {
    case Category::Ambient: return "ambient";
    case Category::Weather: return "weather";
    case Category::Music: return "music";
    case Category::Mob: return "mob";
    case Category::Combat: return "combat";
    case Category::Interaction: return "interaction";
    case Category::Movement: return "movement";
    case Category::Block: return "block";
    case Category::Other: return "other";
    }
    assert(false);
    return "other";
}

std::string SoundHistory::label(std::string_view name, Category category) {
    std::string result;
    size_t cursor = 0;
    while (const std::optional<std::string_view> token = component(name, cursor)) {
        const std::string_view text = localized(*token);
        if (!result.empty()) result += "·";
        result.append(text.data(), text.size());
    }
    if (!result.empty()) return result;
    return categoryName(category);
}

bool SoundHistory::record(uint64_t world, std::string_view name, bool spatial, std::array<float, 3> position,
    float volume, float pitch, Clock::time_point time) {
    if (name.empty() || name.size() >= nameCapacity) return false;
    for (char value : name) {
        const unsigned char byte = static_cast<unsigned char>(value);
        if (byte < printableStart || byte > printableEnd) return false;
    }
    const Category category = classify(name);
    std::lock_guard lock(mutex);
    if (trackedWorld != world) {
        trackedWorld = world;
        count = 0;
    }
    for (size_t index = 0; index < count; ++index) {
        Sample& existing = samples[index];
        const Clock::duration age = time - existing.time;
        const bool recent = age >= Clock::duration::zero() && age <= coalesceWindow;
        const bool same = existing.spatial == spatial && existing.category == category &&
            text(existing) == name && recent && sameDirection(existing.position, position);
        if (!same) continue;
        existing.position = position;
        existing.volume = volume;
        existing.pitch = pitch;
        existing.time = time;
        ++existing.repeatCount;
        existing.serial = ++serial;
        const Sample updated = existing;
        std::move(samples.begin() + index + 1, samples.begin() + count, samples.begin() + index);
        samples[count - 1] = updated;
        return true;
    }
    if (count == capacity) {
        std::move(samples.begin() + 1, samples.end(), samples.begin());
        --count;
    }
    Sample& sample = samples[count++];
    std::memcpy(sample.name.data(), name.data(), name.size());
    sample.nameLength = name.size();
    sample.category = category;
    sample.world = world;
    sample.serial = ++serial;
    sample.position = position;
    sample.volume = volume;
    sample.pitch = pitch;
    sample.repeatCount = 1;
    sample.spatial = spatial;
    sample.time = time;
    return true;
}

void SoundHistory::clear() {
    std::lock_guard lock(mutex);
    count = 0;
    trackedWorld = 0;
}

void SoundHistory::selectWorld(uint64_t world) {
    std::lock_guard lock(mutex);
    if (trackedWorld == world) return;
    trackedWorld = world;
    count = 0;
}

std::string_view SoundHistory::text(const Sample& sample) {
    return std::string_view(sample.name.data(), sample.nameLength);
}

SoundHistory::Location SoundHistory::locate(const Sample& sample, const Listener& listener) {
    const double dx = static_cast<double>(sample.position[0]) - listener.eye[0];
    const double dy = static_cast<double>(sample.position[1]) - listener.eye[1];
    const double dz = static_cast<double>(sample.position[2]) - listener.eye[2];
    const double horizontal = std::hypot(dx, dz);
    const double distance = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (horizontal < minimumDirectionDistance) return Location{0, distance, true};
    const double right = dx * listener.right[0] + dz * listener.right[2];
    const double forward = dx * listener.forward[0] + dz * listener.forward[2];
    return Location{std::atan2(right, forward), distance, false};
}

cJSON* SoundHistory::appendSample(cJSON* target, const Sample& sample, Clock::time_point now) {
    cJSON* row = cJSON_CreateObject();
    if (!row) throw Error("json_allocation", "无法创建声音事件");
    cJSON_AddItemToArray(target, row);
    setString(row, "id", std::string(text(sample)));
    setString(row, "label", label(text(sample), sample.category));
    setString(row, "category", categoryName(sample.category));
    cJSON_AddBoolToObject(row, "spatial", sample.spatial);
    cJSON_AddNumberToObject(row, "x", sample.position[0]);
    cJSON_AddNumberToObject(row, "y", sample.position[1]);
    cJSON_AddNumberToObject(row, "z", sample.position[2]);
    cJSON_AddNumberToObject(row, "volume", sample.volume);
    cJSON_AddNumberToObject(row, "pitch", sample.pitch);
    cJSON_AddNumberToObject(row, "count", sample.repeatCount);
    cJSON_AddNumberToObject(row, "ageMs", millisecondsSince(now, sample.time));
    return row;
}

Json SoundHistory::recent(uint64_t world, Clock::time_point now) const {
    Json result = object();
    cJSON* rows = cJSON_AddArrayToObject(result.get(), "sounds");
    std::lock_guard lock(mutex);
    size_t emitted = 0;
    for (size_t offset = 0; offset < count && emitted < recentLimit; ++offset) {
        const Sample& sample = samples[count - 1 - offset];
        if (sample.world != world || now - sample.time > recentWindow) continue;
        appendSample(rows, sample, now);
        ++emitted;
    }
    return result;
}

Json SoundHistory::subtitles(uint64_t world, const Listener* listener, Clock::time_point now, float radius) const {
    Json result = object();
    cJSON* rows = cJSON_AddArrayToObject(result.get(), "sounds");
    std::lock_guard lock(mutex);
    size_t emitted = 0;
    for (size_t offset = 0; offset < count && emitted < subtitleLimit; ++offset) {
        const Sample& sample = samples[count - 1 - offset];
        if (sample.world != world || now - sample.time > subtitleWindow) continue;
        std::optional<Location> location;
        if (sample.spatial && listener) location = locate(sample, *listener);
        if (location && location->distance > radius) continue;
        cJSON* row = appendSample(rows, sample, now);
        if (!location) {
            cJSON_AddBoolToObject(row, "nearby", false);
            cJSON_AddNullToObject(row, "angle");
        } else {
            cJSON_AddBoolToObject(row, "nearby", location->nearby);
            cJSON_AddNumberToObject(row, "distance", location->distance);
            if (location->nearby) cJSON_AddNullToObject(row, "angle");
            else cJSON_AddNumberToObject(row, "angle", location->angle);
        }
        ++emitted;
    }
    return result;
}

Json SoundHistory::compass(uint64_t world, const Listener& listener, Clock::time_point now, float radius) const {
    Json result = object();
    cJSON* rows = cJSON_AddArrayToObject(result.get(), "sounds");
    std::lock_guard lock(mutex);
    size_t emitted = 0;
    for (size_t offset = 0; offset < count && emitted < compassLimit; ++offset) {
        const Sample& sample = samples[count - 1 - offset];
        if (!sample.spatial || sample.world != world || now - sample.time > compassWindow) continue;
        const Location location = locate(sample, listener);
        if (location.nearby || location.distance > radius) continue;
        cJSON* row = appendSample(rows, sample, now);
        cJSON_AddNumberToObject(row, "angle", location.angle);
        cJSON_AddNumberToObject(row, "distance", location.distance);
        const double age = millisecondsSince(now, sample.time);
        const float remaining = static_cast<float>(1.0 - age / static_cast<double>(compassWindow.count()));
        cJSON_AddNumberToObject(row, "strength", remaining);
        ++emitted;
    }
    return result;
}

}


