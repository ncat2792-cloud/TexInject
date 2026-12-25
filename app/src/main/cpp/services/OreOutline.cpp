#include "OreOutline.h"
#include <algorithm>
#include <cassert>
#include <cstdlib>

namespace infinite {
namespace {
constexpr const char* modeNames[] = {"transparent", "outline", "hybrid"};
constexpr const char* modeLabels[] = {
    "透明透视（隐藏非矿方块）",
    "矿物轮廓（保留方块+分色线框）",
    "透视+轮廓（隐藏方块+分色线框）"
};
static_assert(std::size(modeNames) == std::size(modeLabels));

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
}

OreOutline::Kind OreOutline::classify(std::string_view name) {
    name = stripPrefix(name);
    if (name.empty()) return Kind::None;
    if (name == "ancient_debris") return Kind::AncientDebris;
    if (name == "budding_amethyst" || name == "amethyst_cluster") return Kind::Amethyst;
    if (name.find("ore") == std::string_view::npos) return Kind::None;
    if (name.find("diamond") != std::string_view::npos) return Kind::Diamond;
    if (name.find("emerald") != std::string_view::npos) return Kind::Emerald;
    if (name.find("gold") != std::string_view::npos) return Kind::Gold;
    if (name.find("redstone") != std::string_view::npos) return Kind::Redstone;
    if (name.find("lapis") != std::string_view::npos) return Kind::Lapis;
    if (name.find("iron") != std::string_view::npos) return Kind::Iron;
    if (name.find("quartz") != std::string_view::npos) return Kind::Quartz;
    if (name.find("copper") != std::string_view::npos) return Kind::Copper;
    if (name.find("coal") != std::string_view::npos) return Kind::Coal;
    return Kind::None;
}

bool OreOutline::common(Kind kind) {
    return kind == Kind::Coal || kind == Kind::Copper;
}

uint32_t OreOutline::color(Kind kind) {
    switch (kind) {
    case Kind::AncientDebris: return 0xffff5533;
    case Kind::Diamond: return 0xff38f2ff;
    case Kind::Emerald: return 0xff2ee86c;
    case Kind::Gold: return 0xffffd23f;
    case Kind::Amethyst: return 0xffc76bff;
    case Kind::Redstone: return 0xffff3b5c;
    case Kind::Lapis: return 0xff4c7dff;
    case Kind::Iron: return 0xffe6c2a8;
    case Kind::Quartz: return 0xfff5f2ea;
    case Kind::Copper: return 0xffe68445;
    case Kind::Coal: return 0xff9ba3b0;
    case Kind::None: break;
    }
    return 0xffffffff;
}

uint8_t OreOutline::priority(Kind kind) {
    return static_cast<uint8_t>(kind);
}

const char* OreOutline::modeName(Mode mode) {
    return modeNames[static_cast<size_t>(mode)];
}

std::optional<OreOutline::Mode> OreOutline::parseMode(std::string_view name) {
    for (size_t index = 0; index < std::size(modeNames); ++index) {
        if (name == modeNames[index]) return static_cast<Mode>(index);
    }
    return std::nullopt;
}

Json OreOutline::schema() {
    const Config defaults{};
    Json fields(cJSON_CreateArray(), cJSON_Delete);

    cJSON* modeField = cJSON_CreateObject();
    cJSON_AddItemToArray(fields.get(), modeField);
    setString(modeField, "key", "mode");
    setString(modeField, "label", "透视模式");
    setString(modeField, "type", "choice");
    setString(modeField, "default", modeName(defaults.mode));
    cJSON* choices = cJSON_AddArrayToObject(modeField, "choices");
    for (size_t index = 0; index < std::size(modeNames); ++index) {
        cJSON* option = cJSON_CreateObject();
        cJSON_AddItemToArray(choices, option);
        setString(option, "value", modeNames[index]);
        setString(option, "label", modeLabels[index]);
    }
    render::appendWireModeField(fields.get(), defaults.wireMode);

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
    addInt("radius", "轮廓扫描半径", minRadius, maxRadius, defaults.radius, "格");
    addInt("lineWidth", "轮廓线宽", minLineWidth, maxLineWidth, defaults.lineWidth, "px");

    auto addBool = [&](const char* key, const char* label, bool value) {
        cJSON* field = cJSON_CreateObject();
        cJSON_AddItemToArray(fields.get(), field);
        setString(field, "key", key);
        setString(field, "label", label);
        setString(field, "type", "boolean");
        cJSON_AddBoolToObject(field, "default", value);
    };
    addBool("throughWalls", "穿墙显示矿物轮廓", defaults.throughWalls);
    addBool("showCommonOres", "显示煤矿与铜矿", defaults.showCommonOres);
    return fields;
}

OreOutline::Config OreOutline::config() const {
    std::lock_guard lock(mutex);
    return settings;
}

OreOutline::Mode OreOutline::mode() const {
    std::lock_guard lock(mutex);
    return settings.mode;
}

bool OreOutline::usesTransparent() const {
    const Mode current = mode();
    return current == Mode::Transparent || current == Mode::Hybrid;
}

bool OreOutline::usesOutline() const {
    const Mode current = mode();
    return current == Mode::Outline || current == Mode::Hybrid;
}

bool OreOutline::throughWalls() const {
    std::lock_guard lock(mutex);
    return settings.throughWalls;
}

bool OreOutline::showCommonOres() const {
    std::lock_guard lock(mutex);
    return settings.showCommonOres;
}

void OreOutline::validate(const Config& candidate) {
    if (candidate.radius < minRadius || candidate.radius > maxRadius)
        throw Error("invalid_argument", "轮廓扫描半径需在 8..32 格之间");
    if (candidate.lineWidth < minLineWidth || candidate.lineWidth > maxLineWidth)
        throw Error("invalid_argument", "轮廓线宽需在 1..5 px 之间");
}

void OreOutline::configure(const cJSON& request) {
    std::lock_guard lock(mutex);
    Config next = settings;
    if (const cJSON* modeItem = cJSON_GetObjectItemCaseSensitive(&request, "mode")) {
        if (!cJSON_IsString(modeItem)) throw Error("invalid_argument", "mode 必须为字符串");
        const std::optional<Mode> parsed = parseMode(modeItem->valuestring);
        if (!parsed) throw Error("invalid_argument", "未知的矿物透视模式");
        next.mode = *parsed;
    }
    if (const cJSON* wireItem = cJSON_GetObjectItemCaseSensitive(&request, "wireMode")) {
        if (!cJSON_IsString(wireItem)) throw Error("invalid_argument", "wireMode 必须为字符串");
        const std::optional<render::WireMode> parsed = render::parseWireMode(wireItem->valuestring);
        if (!parsed) throw Error("invalid_argument", "未知的边框模式");
        next.wireMode = *parsed;
    }
    next.radius = parseIntegerOption(request, "radius", next.radius, minRadius, maxRadius);
    next.lineWidth = parseIntegerOption(request, "lineWidth", next.lineWidth, minLineWidth, maxLineWidth);
    next.throughWalls = parseBoolOption(request, "throughWalls", next.throughWalls);
    next.showCommonOres = parseBoolOption(request, "showCommonOres", next.showCommonOres);
    validate(next);

    const bool rescanNeeded = next.mode != settings.mode || next.radius != settings.radius ||
        next.showCommonOres != settings.showCommonOres;
    settings = next;
    if (rescanNeeded) {
        ++configRevision;
        if (next.mode == Mode::Transparent) clearLocked();
        else {
            sweep = {};
            staging.clear();
        }
    }
}

void OreOutline::restoreSettings(const cJSON& values) {
    configure(values);
}

void OreOutline::appendStatus(cJSON& target) const {
    std::lock_guard lock(mutex);
    setString(&target, "mode", modeName(settings.mode));
    setString(&target, "wireMode", render::wireModeName(settings.wireMode));
    cJSON_AddNumberToObject(&target, "radius", settings.radius);
    cJSON_AddNumberToObject(&target, "lineWidth", settings.lineWidth);
    cJSON_AddBoolToObject(&target, "throughWalls", settings.throughWalls);
    cJSON_AddBoolToObject(&target, "showCommonOres", settings.showCommonOres);
    cJSON_AddNumberToObject(&target, "outlinedBlocks", static_cast<double>(committed.size()));
}

bool OreOutline::prepareSweep(uint64_t world, int32_t centerX, int32_t centerY, int32_t centerZ,
                              int32_t worldMinY, int32_t worldMaxY, Clock::time_point now) {
    std::lock_guard lock(mutex);
    if (settings.mode == Mode::Transparent || world == 0 || worldMinY >= worldMaxY) return false;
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
    sweep.showCommon = settings.showCommonOres;
    sweep.active = true;
    sweepConfigRevision = configRevision;
    staging.clear();
    return true;
}

OreOutline::SweepPlan OreOutline::currentSweep() const {
    std::lock_guard lock(mutex);
    return sweep;
}

void OreOutline::advanceSweep(uint64_t world, int32_t nextX, int32_t nextZ,
                              std::vector<Block>&& found, bool completed, Clock::time_point now) {
    std::lock_guard lock(mutex);
    if (!sweep.active || sweep.world != world || sweepConfigRevision != configRevision) return;
    staging.insert(staging.end(), found.begin(), found.end());
    sweep.nextX = nextX;
    sweep.nextZ = nextZ;
    if (committedWorld == world) lastActivity = now;
    if (!completed) return;

    const int32_t cx = sweep.centerX;
    const int32_t cy = sweep.centerY;
    const int32_t cz = sweep.centerZ;
    if (staging.size() > maxBlocks) {
        auto rank = [cx, cy, cz](const Block& left, const Block& right) {
            const uint8_t leftPrio = priority(left.kind);
            const uint8_t rightPrio = priority(right.kind);
            if (leftPrio != rightPrio) return leftPrio < rightPrio;
            const int64_t ldx = static_cast<int64_t>(left.x) - cx;
            const int64_t ldy = static_cast<int64_t>(left.y) - cy;
            const int64_t ldz = static_cast<int64_t>(left.z) - cz;
            const int64_t rdx = static_cast<int64_t>(right.x) - cx;
            const int64_t rdy = static_cast<int64_t>(right.y) - cy;
            const int64_t rdz = static_cast<int64_t>(right.z) - cz;
            return ldx * ldx + ldy * ldy + ldz * ldz < rdx * rdx + rdy * rdy + rdz * rdz;
        };
        std::nth_element(staging.begin(), staging.begin() + maxBlocks, staging.end(), rank);
        staging.resize(maxBlocks);
    }
    committed = std::move(staging);
    staging.clear();

    constexpr size_t kindCount = static_cast<size_t>(Kind::Coal) + 1;
    std::array<std::vector<render::VoxelPos>, kindCount> grouped;
    for (const Block& ore : committed) {
        grouped[static_cast<size_t>(ore.kind)].push_back({ore.x, ore.y, ore.z});
    }
    committedClusters.clear();
    for (size_t kindIndex = 1; kindIndex < kindCount; ++kindIndex) {
        if (grouped[kindIndex].empty()) continue;
        std::vector<render::VoxelCluster> built = render::buildVoxelClusters(grouped[kindIndex]);
        const Kind kind = static_cast<Kind>(kindIndex);
        for (render::VoxelCluster& cluster : built) {
            committedClusters.push_back({kind, std::move(cluster)});
        }
    }

    committedWorld = world;
    committedCenterX = cx;
    committedCenterY = cy;
    committedCenterZ = cz;
    lastSweepDone = now;
    lastActivity = now;
    sweep.active = false;
}

void OreOutline::append(uint64_t world, const std::array<float, 3>& cameraEye, Clock::time_point now,
                        std::vector<render::Primitive>& output, bool& depthTest) const {
    std::lock_guard lock(mutex);
    depthTest = !settings.throughWalls;
    if (settings.mode == Mode::Transparent || committedClusters.empty() || committedWorld != world ||
        now - lastActivity > sampleLifetime) return;

    const float width = static_cast<float>(settings.lineWidth);
    const render::WireMode currentWire = settings.wireMode;
    for (const OreCluster& entry : committedClusters) {
        render::appendCluster(entry.cluster, currentWire, cameraEye, color(entry.kind), width, output);
    }
}

void OreOutline::clear() {
    std::lock_guard lock(mutex);
    clearLocked();
}

void OreOutline::clearLocked() {
    sweep = {};
    staging.clear();
    committed.clear();
    committedClusters.clear();
    committedWorld = 0;
    lastSweepDone = {};
    lastActivity = {};
}

}
