#include "ContainerEsp.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <unordered_set>

namespace infinite {
namespace {

constexpr double chestInset = 0.0625;
constexpr double chestHeight = 0.875;
constexpr double potInset = 0.0625;

std::string_view stripPrefix(std::string_view name) {
    if (name.starts_with("tile.")) name.remove_prefix(5);
    if (name.starts_with("minecraft:")) name.remove_prefix(10);
    return name;
}

int parseIntegerOption(const cJSON& request, const char* key, int fallback, int minimum, int maximum) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(&request, key);
    if (!item) return fallback;
    if (!cJSON_IsNumber(item)) throw Error("invalid_argument", std::string(key) + " 必须为整数");
    const double raw = item->valuedouble;
    const int value = item->valueint;
    if (static_cast<double>(value) != raw || value < minimum || value > maximum)
        throw Error("invalid_argument", std::string(key) + " 超出允许范围");
    return value;
}

bool parseBoolOption(const cJSON& request, const char* key, bool fallback) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(&request, key);
    if (!item) return fallback;
    if (!cJSON_IsBool(item)) throw Error("invalid_argument", std::string(key) + " 必须为布尔值");
    return cJSON_IsTrue(item);
}

int hexDigit(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

struct PosKey {
    int32_t x, y, z;
    bool operator==(const PosKey&) const = default;
};

struct PosKeyHash {
    size_t operator()(const PosKey& p) const noexcept {
        uint64_t h = static_cast<uint64_t>(static_cast<uint32_t>(p.x)) * 0x9e3779b185ebca87ULL;
        h ^= static_cast<uint64_t>(static_cast<uint32_t>(p.y)) * 0xc2b2ae3d27d4eb4fULL;
        h ^= static_cast<uint64_t>(static_cast<uint32_t>(p.z)) * 0x165667b19e3779f9ULL;
        return static_cast<size_t>(h ^ (h >> 32));
    }
};

render::Box singleChestBox(int32_t x, int32_t y, int32_t z) {
    return {
        {x + chestInset, static_cast<double>(y), z + chestInset},
        {x + 1.0 - chestInset, y + chestHeight, z + 1.0 - chestInset}
    };
}

render::Box doubleChestBox(int32_t x0, int32_t y, int32_t z0, int32_t x1, int32_t z1) {
    const int32_t minX = std::min(x0, x1);
    const int32_t maxX = std::max(x0, x1);
    const int32_t minZ = std::min(z0, z1);
    const int32_t maxZ = std::max(z0, z1);
    return {
        {minX + chestInset, static_cast<double>(y), minZ + chestInset},
        {maxX + 1.0 - chestInset, y + chestHeight, maxZ + 1.0 - chestInset}
    };
}

} // namespace

ContainerEsp::Kind ContainerEsp::classify(std::string_view name) {
    name = stripPrefix(name);
    if (name.empty()) return Kind::None;
    if (name == "chest" || name == "trapped_chest") return Kind::Chest;
    if (name == "ender_chest") return Kind::EnderChest;
    if (name == "hopper") return Kind::Hopper;
    if (name == "brewing_stand") return Kind::BrewingStand;
    if (name == "decorated_pot") return Kind::DecoratedPot;
    if (name == "barrel" || name == "furnace" || name == "lit_furnace" ||
        name == "blast_furnace" || name == "lit_blast_furnace" ||
        name == "smoker" || name == "lit_smoker" ||
        name == "dispenser" || name == "dropper" ||
        name == "crafter" || name == "chiseled_bookshelf" ||
        name == "shulker_box" || name == "undyed_shulker_box" ||
        name.ends_with("_shulker_box")) {
        return Kind::FullBlock;
    }
    return Kind::None;
}

uint32_t ContainerEsp::parseHexColor(std::string_view raw) {
    if (raw.starts_with('#')) raw.remove_prefix(1);
    if (raw.size() != 6) throw Error("invalid_argument", "容器边框颜色需为 #RRGGBB 格式");
    uint32_t rgb = 0;
    for (char ch : raw) {
        const int digit = hexDigit(ch);
        if (digit < 0) throw Error("invalid_argument", "容器边框颜色包含非法十六进制字符");
        rgb = (rgb << 4) | static_cast<uint32_t>(digit);
    }
    return 0xff000000U | rgb;
}

std::string ContainerEsp::formatHexColor(uint32_t argb) {
    char buffer[8];
    std::snprintf(buffer, sizeof(buffer), "#%06X", argb & 0x00ffffffU);
    return buffer;
}

Json ContainerEsp::schema() {
    const Config defaults{};
    Json fields(cJSON_CreateArray(), cJSON_Delete);
    render::appendWireModeField(fields.get(), defaults.wireMode);

    cJSON* colorField = cJSON_CreateObject();
    cJSON_AddItemToArray(fields.get(), colorField);
    setString(colorField, "key", "color");
    setString(colorField, "label", "容器边框颜色");
    setString(colorField, "type", "text");
    setString(colorField, "default", formatHexColor(defaults.color));

    auto addInt = [&](const char* key, const char* label, int minimum, int maximum, int value, const char* unit) {
        cJSON* field = cJSON_CreateObject();
        cJSON_AddItemToArray(fields.get(), field);
        setString(field, "key", key);
        setString(field, "label", label);
        setString(field, "type", "integer");
        cJSON_AddNumberToObject(field, "min", minimum);
        cJSON_AddNumberToObject(field, "max", maximum);
        cJSON_AddNumberToObject(field, "default", value);
        setString(field, "unit", unit);
    };
    addInt("radius", "扫描半径", minRadius, maxRadius, defaults.radius, "格");
    addInt("lineWidth", "边框线宽", minLineWidth, maxLineWidth, defaults.lineWidth, "px");

    cJSON* wallField = cJSON_CreateObject();
    cJSON_AddItemToArray(fields.get(), wallField);
    setString(wallField, "key", "throughWalls");
    setString(wallField, "label", "穿墙显示容器边框");
    setString(wallField, "type", "boolean");
    cJSON_AddBoolToObject(wallField, "default", defaults.throughWalls);

    return fields;
}

bool ContainerEsp::enabled() const {
    std::lock_guard lock(mutex);
    return active;
}

ContainerEsp::Config ContainerEsp::config() const {
    std::lock_guard lock(mutex);
    return settings;
}

void ContainerEsp::validate(const Config& candidate) {
    if (candidate.radius < minRadius || candidate.radius > maxRadius)
        throw Error("invalid_argument", "扫描半径需在 8..32 格之间");
    if (candidate.lineWidth < minLineWidth || candidate.lineWidth > maxLineWidth)
        throw Error("invalid_argument", "边框线宽需在 1..5 px 之间");
}

Json ContainerEsp::statusLocked(bool ready) const {
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "ready", ready);
    cJSON_AddBoolToObject(result.get(), "enabled", active);
    setString(result.get(), "wireMode", render::wireModeName(settings.wireMode));
    setString(result.get(), "color", formatHexColor(settings.color));
    cJSON_AddNumberToObject(result.get(), "radius", settings.radius);
    cJSON_AddNumberToObject(result.get(), "lineWidth", settings.lineWidth);
    cJSON_AddBoolToObject(result.get(), "throughWalls", settings.throughWalls);
    cJSON_AddNumberToObject(result.get(), "containers", static_cast<double>(committedContainerCount));
    cJSON_AddNumberToObject(result.get(), "clusters", static_cast<double>(clusters.size()));
    setString(result.get(), "reason", error);
    return result;
}

Json ContainerEsp::status(bool ready) const {
    std::lock_guard lock(mutex);
    return statusLocked(ready);
}

Json ContainerEsp::toggle(bool ready) {
    return setEnabled(ready, !enabled());
}

Json ContainerEsp::setEnabled(bool ready, bool value) {
    std::lock_guard lock(mutex);
    if (value && !ready)
        throw Error("feature_unavailable", "容器绘制需要世界方块读取、相机与渲染入口");
    active = value;
    error.clear();
    if (!value) clearTopologyLocked();
    return statusLocked(ready);
}

Json ContainerEsp::configure(const cJSON& request, bool ready) {
    {
        std::lock_guard lock(mutex);
        Config next = settings;
        if (const cJSON* wireItem = cJSON_GetObjectItemCaseSensitive(&request, "wireMode")) {
            if (!cJSON_IsString(wireItem)) throw Error("invalid_argument", "wireMode 必须为字符串");
            const std::optional<render::WireMode> parsed = render::parseWireMode(wireItem->valuestring);
            if (!parsed) throw Error("invalid_argument", "未知的边框模式");
            next.wireMode = *parsed;
        }
        if (const cJSON* colorItem = cJSON_GetObjectItemCaseSensitive(&request, "color")) {
            if (!cJSON_IsString(colorItem)) throw Error("invalid_argument", "color 必须为字符串");
            next.color = parseHexColor(colorItem->valuestring);
        }
        next.radius = parseIntegerOption(request, "radius", next.radius, minRadius, maxRadius);
        next.lineWidth = parseIntegerOption(request, "lineWidth", next.lineWidth, minLineWidth, maxLineWidth);
        next.throughWalls = parseBoolOption(request, "throughWalls", next.throughWalls);
        validate(next);

        const bool rescanNeeded = next.radius != settings.radius;
        settings = next;
        if (rescanNeeded) {
            ++configRevision;
            sweep = {};
            staging.clear();
        }
    }
    return status(ready);
}

void ContainerEsp::restoreSettings(const cJSON& values) {
    configure(values, true);
}

bool ContainerEsp::prepareSweep(uint64_t world, int32_t centerX, int32_t centerY, int32_t centerZ,
                                int32_t worldMinY, int32_t worldMaxY, Clock::time_point now) {
    std::lock_guard lock(mutex);
    if (!active || world == 0 || worldMinY >= worldMaxY) return false;
    if (committedWorld == world) lastActivity = now;
    if (sweep.active) {
        if (sweep.world == world && sweepConfigRevision == configRevision) return true;
        sweep = {};
        staging.clear();
    }
    const bool moved = committedWorld != world ||
        std::abs(centerX - committedCenterX) >= moveRescanThreshold ||
        std::abs(centerY - committedCenterY) >= moveRescanThreshold ||
        std::abs(centerZ - committedCenterZ) >= moveRescanThreshold;
    const bool configChanged = sweepConfigRevision != configRevision;
    const bool due = lastSweepDone == Clock::time_point{} || now - lastSweepDone >= refreshInterval;
    if (!moved && !configChanged && !due) return false;

    const int32_t radius = settings.radius;
    const int32_t minY = std::max(worldMinY, centerY - radius);
    const int32_t maxY = std::min(worldMaxY - 1, centerY + radius);
    if (minY > maxY) return false;

    sweep.world = world;
    sweep.centerX = centerX;
    sweep.centerY = centerY;
    sweep.centerZ = centerZ;
    sweep.radius = radius;
    sweep.minX = centerX - radius;
    sweep.maxX = centerX + radius;
    sweep.minY = minY;
    sweep.maxY = maxY;
    sweep.minZ = centerZ - radius;
    sweep.maxZ = centerZ + radius;
    sweep.nextX = sweep.minX;
    sweep.nextZ = sweep.minZ;
    sweep.active = true;
    sweepConfigRevision = configRevision;
    staging.clear();
    return true;
}

ContainerEsp::SweepPlan ContainerEsp::currentSweep() const {
    std::lock_guard lock(mutex);
    return sweep;
}

void ContainerEsp::buildTopologyLocked() {
    const int32_t cx = sweep.centerX;
    const int32_t cy = sweep.centerY;
    const int32_t cz = sweep.centerZ;
    if (staging.size() > maxContainers) {
        auto nearer = [cx, cy, cz](const Sample& left, const Sample& right) {
            const int64_t ldx = static_cast<int64_t>(left.x) - cx;
            const int64_t ldy = static_cast<int64_t>(left.y) - cy;
            const int64_t ldz = static_cast<int64_t>(left.z) - cz;
            const int64_t rdx = static_cast<int64_t>(right.x) - cx;
            const int64_t rdy = static_cast<int64_t>(right.y) - cy;
            const int64_t rdz = static_cast<int64_t>(right.z) - cz;
            return ldx * ldx + ldy * ldy + ldz * ldz < rdx * rdx + rdy * rdy + rdz * rdz;
        };
        std::nth_element(staging.begin(), staging.begin() + maxContainers, staging.end(), nearer);
        staging.resize(maxContainers);
    }

    standaloneBoxes.clear();
    std::vector<render::VoxelPos> fullVoxels;
    std::unordered_set<PosKey, PosKeyHash> claimedChests;
    size_t count = 0;

    // First pass: emit deduplicated double chests so neither half falls back to a single chest box.
    for (const Sample& sample : staging) {
        if (sample.kind != Kind::Chest || !sample.hasPartner) continue;
        if (sample.partnerY != sample.y ||
            std::abs(sample.partnerX - sample.x) + std::abs(sample.partnerZ - sample.z) != 1) continue;
        const PosKey selfKey{sample.x, sample.y, sample.z};
        const PosKey partnerKey{sample.partnerX, sample.partnerY, sample.partnerZ};
        if (claimedChests.count(selfKey) || claimedChests.count(partnerKey)) continue;
        claimedChests.insert(selfKey);
        claimedChests.insert(partnerKey);
        standaloneBoxes.push_back(doubleChestBox(sample.x, sample.y, sample.z, sample.partnerX, sample.partnerZ));
        ++count;
    }

    for (const Sample& sample : staging) {
        switch (sample.kind) {
        case Kind::Chest: {
            const PosKey selfKey{sample.x, sample.y, sample.z};
            if (claimedChests.count(selfKey)) break;
            claimedChests.insert(selfKey);
            standaloneBoxes.push_back(singleChestBox(sample.x, sample.y, sample.z));
            ++count;
            break;
        }
        case Kind::EnderChest:
        case Kind::BrewingStand:
            standaloneBoxes.push_back(singleChestBox(sample.x, sample.y, sample.z));
            ++count;
            break;
        case Kind::Hopper:
            standaloneBoxes.push_back({
                {static_cast<double>(sample.x), static_cast<double>(sample.y), static_cast<double>(sample.z)},
                {static_cast<double>(sample.x + 1), static_cast<double>(sample.y + 1), static_cast<double>(sample.z + 1)}
            });
            ++count;
            break;
        case Kind::DecoratedPot:
            standaloneBoxes.push_back({
                {sample.x + potInset, static_cast<double>(sample.y), sample.z + potInset},
                {sample.x + 1.0 - potInset, static_cast<double>(sample.y + 1), sample.z + 1.0 - potInset}
            });
            ++count;
            break;
        case Kind::FullBlock:
            fullVoxels.push_back({sample.x, sample.y, sample.z});
            ++count;
            break;
        case Kind::None:
            break;
        }
    }

    clusters = render::buildVoxelClusters(fullVoxels);
    committedContainerCount = count;
}

void ContainerEsp::advanceSweep(uint64_t world, int32_t nextX, int32_t nextZ,
                                std::vector<Sample>&& found, bool completed, Clock::time_point now) {
    std::lock_guard lock(mutex);
    if (!sweep.active || sweep.world != world || sweepConfigRevision != configRevision) return;
    staging.insert(staging.end(), found.begin(), found.end());
    sweep.nextX = nextX;
    sweep.nextZ = nextZ;
    if (committedWorld == world) lastActivity = now;
    if (!completed) return;

    buildTopologyLocked();
    staging.clear();
    committedWorld = world;
    committedCenterX = sweep.centerX;
    committedCenterY = sweep.centerY;
    committedCenterZ = sweep.centerZ;
    lastSweepDone = now;
    lastActivity = now;
    sweep.active = false;
}

void ContainerEsp::append(uint64_t world, const std::array<float, 3>& cameraEye, Clock::time_point now,
                          std::vector<render::Primitive>& output, bool& depthTest) const {
    std::lock_guard lock(mutex);
    depthTest = !settings.throughWalls;
    if (!active || committedWorld != world || now - lastActivity > sampleLifetime) return;
    if (standaloneBoxes.empty() && clusters.empty()) return;

    const float width = static_cast<float>(settings.lineWidth);
    const uint32_t tint = settings.color;
    const render::WireMode currentWire = settings.wireMode;

    for (const render::Box& box : standaloneBoxes) {
        render::appendBox(box, currentWire, cameraEye, tint, width, output);
    }
    for (const render::VoxelCluster& cluster : clusters) {
        render::appendCluster(cluster, currentWire, cameraEye, tint, width, output);
    }
}

void ContainerEsp::failed(const Error& failure) {
    std::lock_guard lock(mutex);
    error = failure.what();
    active = false;
    clearTopologyLocked();
}

void ContainerEsp::reset(bool session) {
    std::lock_guard lock(mutex);
    if (session) {
        active = false;
        error.clear();
    }
    clearTopologyLocked();
}

void ContainerEsp::clearTopologyLocked() {
    sweep = {};
    staging.clear();
    standaloneBoxes.clear();
    clusters.clear();
    committedWorld = 0;
    committedContainerCount = 0;
    lastSweepDone = {};
    lastActivity = {};
}

}
