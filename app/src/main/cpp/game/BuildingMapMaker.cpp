#include "BuildingMapMaker.h"
#include "Startup.h"
#include "platform/net/BuildingRpc.h"
#include "services/ChestDiscovery.h"
#include <algorithm>
#include <android/log.h>
#include <cctype>
#include <cmath>

namespace infinite::game {
namespace {

constexpr int32_t mapTileSize = 128;
constexpr int32_t mapGridOffset = 64;
constexpr size_t slotsPerChest = 27;
constexpr int32_t chestExteriorMargin = 2;
constexpr int32_t chestSpacingZ = 2;
constexpr int32_t tileHoverOffsetY = 2;
constexpr std::chrono::milliseconds buildSiteSettle{400};
constexpr std::chrono::milliseconds platformSettle{450};
constexpr std::chrono::milliseconds containerBlockSettle{300};
constexpr std::chrono::milliseconds tileLoadSettle{900};
constexpr std::chrono::milliseconds mapRenderHold{3500};
constexpr std::chrono::milliseconds anvilArriveSettle{500};
constexpr std::chrono::seconds stepTimeout{12};
constexpr std::chrono::seconds teleportTimeout{30};
constexpr std::chrono::seconds buildSiteTimeout{180};
constexpr std::chrono::seconds teleportRetry{10};

int32_t floorDiv(int32_t a, int32_t b) {
    int32_t q = a / b;
    int32_t r = a % b;
    if (r != 0 && ((r < 0) != (b < 0))) --q;
    return q;
}

int32_t tileCoord(int32_t blockCoord) { return floorDiv(blockCoord + mapGridOffset, mapTileSize); }

std::string canonicalItemName(std::string_view id) {
    constexpr std::string_view prefix = "minecraft:";
    std::string out;
    out.reserve(id.size());
    for (unsigned char ch : id) out.push_back(static_cast<char>(std::tolower(ch)));
    if (out.starts_with(prefix)) out.erase(0, prefix.size());
    return out;
}

bool isEmptyMapId(std::string_view id) {
    const std::string name = canonicalItemName(id);
    return name == "empty_map" || name == "emptymap" || name == "empty_locator_map";
}

bool isFilledMapId(std::string_view id) {
    const std::string name = canonicalItemName(id);
    return name == "filled_map" || name == "locator_map" || name == "map";
}

struct InventoryScan {
    int emptyMapSlot = -1;
    std::array<int, 36> filledPerSlot{};
    int firstEmptyHotbarSlot = -1;
    int occupiedSlots = 0;
};

InventoryScan scanPlayerInventory(const cJSON* snapshot) {
    InventoryScan result;
    const cJSON* items = cJSON_GetObjectItemCaseSensitive(snapshot, "items");
    if (!cJSON_IsArray(items)) return result;
    std::array<bool, 9> hotbarOccupied{};
    for (const cJSON* entry = items->child; entry; entry = entry->next) {
        const cJSON* slotField = cJSON_GetObjectItemCaseSensitive(entry, "slot");
        const cJSON* idField = cJSON_GetObjectItemCaseSensitive(entry, "id");
        const cJSON* countField = cJSON_GetObjectItemCaseSensitive(entry, "count");
        if (!cJSON_IsNumber(slotField) || !cJSON_IsString(idField) || !cJSON_IsNumber(countField)) continue;
        const int slot = slotField->valueint;
        const int count = countField->valueint;
        if (slot < 0 || slot >= 36 || count <= 0) continue;
        ++result.occupiedSlots;
        if (slot < 9) hotbarOccupied[static_cast<size_t>(slot)] = true;
        const std::string_view id(idField->valuestring);
        if (isEmptyMapId(id) && (result.emptyMapSlot < 0 || (slot < 9 && result.emptyMapSlot >= 9))) {
            result.emptyMapSlot = slot;
        }
        if (isFilledMapId(id)) {
            result.filledPerSlot[static_cast<size_t>(slot)] += count;
        }
    }
    for (int i = 0; i < 9; ++i) {
        if (!hotbarOccupied[static_cast<size_t>(i)]) {
            result.firstEmptyHotbarSlot = i;
            break;
        }
    }
    return result;
}

} // namespace

std::array<int32_t, 3> BuildingMapMaker::alignOriginToMapGrid(
    const std::array<int32_t, 3>& origin,
    const std::array<int32_t, 3>& localMin) {
    const int32_t alignedMinX = tileCoord(origin[0] + localMin[0]) * mapTileSize - mapGridOffset;
    const int32_t alignedMinZ = tileCoord(origin[2] + localMin[2]) * mapTileSize - mapGridOffset;
    return {alignedMinX - localMin[0], origin[1], alignedMinZ - localMin[2]};
}

BuildingMapMaker::Plan BuildingMapMaker::buildPlan(
    const std::array<int32_t, 3>& worldMin,
    const std::array<int32_t, 3>& worldMax,
    uint64_t worldRev,
    uint64_t authorization) {
    Plan plan;
    plan.worldRev = worldRev;
    plan.authorization = authorization;
    plan.maxY = worldMax[1];
    const int32_t minCol = tileCoord(worldMin[0]);
    const int32_t maxCol = tileCoord(worldMax[0]);
    const int32_t minRow = tileCoord(worldMin[2]);
    const int32_t maxRow = tileCoord(worldMax[2]);
    plan.minCol = minCol;
    plan.minRow = minRow;
    for (int32_t row = minRow; row <= maxRow; ++row) {
        for (int32_t col = minCol; col <= maxCol; ++col) {
            plan.tiles.push_back({col, row});
        }
    }
    return plan;
}

void BuildingMapMaker::arm(Plan nextPlan) {
    std::lock_guard lock(mutex);
    plan = std::move(nextPlan);
    cursor = 0;
    phase = plan.tiles.empty() ? Phase::Idle : Phase::Armed;
    errorText.clear();
    invTicket.reset();
    actionHandle.reset();
    filledMapSlot = -1;
    currentMapUuid = -1;
    arrivedReady = false;
    containerRetried = false;
    feedbackMutedByMaker = false;
    if (containerArmed) { pendingRetire = true; containerArmed = false; }
}

bool BuildingMapMaker::begin() {
    std::lock_guard lock(mutex);
    if (phase != Phase::Armed || plan.tiles.empty()) return false;
    phase = Phase::TeleportBuildSite;
    cursor = 0;
    errorText.clear();
    arrivedReady = false;
    containerRetried = false;
    return true;
}

void BuildingMapMaker::cancel(Startup* startup) {
    std::lock_guard lock(mutex);
    if (actionHandle) actionHandle->cancel();
    actionHandle.reset();
    if (startup && invTicket) startup->inventoryTransactions.cancel(*invTicket);
    invTicket.reset();
    if (containerArmed) { pendingRetire = true; containerArmed = false; }
    feedbackMutedByMaker = false;
    phase = Phase::Idle;
    errorText.clear();
}

void BuildingMapMaker::reset() { cancel(nullptr); }

bool BuildingMapMaker::armed() const {
    std::lock_guard lock(mutex);
    return phase == Phase::Armed;
}

bool BuildingMapMaker::active() const {
    std::lock_guard lock(mutex);
    return phase != Phase::Idle && phase != Phase::Armed &&
        phase != Phase::Complete && phase != Phase::Failed;
}

BuildingMapMaker::Status BuildingMapMaker::status() const {
    std::lock_guard lock(mutex);
    Status out;
    out.active = phase != Phase::Idle && phase != Phase::Armed &&
        phase != Phase::Complete && phase != Phase::Failed;
    out.finished = phase == Phase::Complete;
    out.failed = phase == Phase::Failed;
    out.completedTiles = cursor;
    out.totalTiles = plan.tiles.size();
    out.stageDetail = stageTextLocked();
    out.error = errorText;
    return out;
}

std::array<int32_t, 3> BuildingMapMaker::chestPositionFor(size_t tileIndex) const {
    const int32_t chestIdx = static_cast<int32_t>(tileIndex / slotsPerChest);
    const int32_t x = plan.minCol * mapTileSize - mapGridOffset - chestExteriorMargin;
    const int32_t y = plan.maxY + 1;
    const int32_t z = plan.minRow * mapTileSize - mapGridOffset + chestIdx * chestSpacingZ;
    return {x, y, z};
}

std::array<int32_t, 3> BuildingMapMaker::anvilPosition() const {
    const std::array<int32_t, 3> chest0 = chestPositionFor(0);
    return {chest0[0], chest0[1], chest0[2] - 1};
}

std::array<int32_t, 3> BuildingMapMaker::anvilStandPosition() const {
    const std::array<int32_t, 3> chest0 = chestPositionFor(0);
    return {chest0[0] - 1, chest0[1], chest0[2]};
}

std::array<int32_t, 3> BuildingMapMaker::chestStandPositionFor(size_t tileIndex) const {
    const std::array<int32_t, 3> chest = chestPositionFor(tileIndex);
    return {chest[0] - 1, chest[1], chest[2]};
}

bool BuildingMapMaker::sendCommands(Startup& startup, void* player, uint64_t worldRev,
    const std::optional<uint64_t>& connection, uint64_t authorization,
    std::span<const std::string> batch) {
    if (!startup.inventoryPort.native.hasSender()) return false;
    const std::string uuid = std::string(net::buildingUuidPrefix) + "map_" + std::to_string(++commandSeq);
    return startup.buildingRpc.send(player, batch, uuid,
        [&](size_t, const std::function<void()>& transmit) {
            bool sent = false;
            try {
                startup.authentication.publishResources(authorization, [&] {
                    if (!startup.visibleWorld || startup.worlds.revision() != worldRev ||
                        startup.worlds.connectionGeneration(worldRev) != connection) return;
                    transmit();
                    sent = true;
                });
            } catch (const Error& error) {
                if (error.code != "auth_required" && error.code != "auth_capability" && error.code != "auth_changed") throw;
            }
            return sent;
        });
}

void BuildingMapMaker::failLocked(Startup* startup, std::string reason) {
    __android_log_print(ANDROID_LOG_WARN, "InfiniteMapMaker",
        "failed tile=%zu/%zu phase=%u reason=%s",
        cursor + 1, plan.tiles.size(), static_cast<unsigned>(phase), reason.c_str());
    if (actionHandle) actionHandle->cancel();
    actionHandle.reset();
    if (startup && invTicket) startup->inventoryTransactions.cancel(*invTicket);
    invTicket.reset();
    if (startup) startup->inventoryPort.clearAnvilInput();
    if (containerArmed) {
        if (startup && GameUpdate::active()) startup->containerScenes.retire(true);
        else pendingRetire = true;
        containerArmed = false;
    }
    feedbackMutedByMaker = false;
    errorText = std::move(reason);
    phase = Phase::Failed;
}

void BuildingMapMaker::tick(Startup& startup, void* game,
    const std::optional<BuildingCommands::Scope>& scope,
    bool admitted, uint64_t worldRev,
    const std::optional<uint64_t>& connection) {
    std::lock_guard lock(mutex);
    if (pendingRetire) {
        startup.containerScenes.retire(true);
        pendingRetire = false;
    }
    if (phase == Phase::Idle || phase == Phase::Armed || phase == Phase::Complete || phase == Phase::Failed) return;
    if (!admitted || !scope || !connection || worldRev != plan.worldRev) {
        failLocked(&startup, "世界或授权状态变化，已中断自动制图");
        return;
    }
    void* client = startup.clients.primary(game);
    const std::optional<WorldSession::Snapshot> identity = startup.worlds.snapshot(game);
    if (!client || !identity) return;
    void* player = identity->player;
    const auto now = std::chrono::steady_clock::now();
    const InventoryTransactions::Session invSession{worldRev, *connection};

    switch (phase) {
    case Phase::TeleportBuildSite: {
        if (!startup.containerScenes.ready() || !startup.nativeBlockUse.ready() ||
            !startup.inventoryReader.inspectionReady() || !startup.inventoryPort.native.ready()) {
            failLocked(&startup, "静默铁砧与存箱原生入口未就绪");
            return;
        }
        if (cursor % slotsPerChest != 0) { phase = Phase::TeleportTile; return; }
        const std::array<int32_t, 3> stand = chestStandPositionFor(cursor);
        std::vector<std::string> cmds;
        if (!feedbackMutedByMaker) {
            cmds.push_back("/gamerule sendcommandfeedback false");
            cmds.push_back("/gamemode c @s");
        }
        cmds.push_back(tpCenteredCommand(stand));
        if (!sendCommands(startup, player, worldRev, connection, plan.authorization, cmds)) return;
        feedbackMutedByMaker = true;
        arrivedReady = false;
        retryAt = now + teleportRetry;
        deadline = now + buildSiteTimeout;
        phase = Phase::WaitBuildSite;
        return;
    }
    case Phase::WaitBuildSite: {
        const std::array<int32_t, 3> stand = chestStandPositionFor(cursor);
        const std::array<int32_t, 3> floorCell{stand[0], stand[1] - 1, stand[2]};
        if (!arrivedReady) {
            const bool near = playerNear(startup, player, stand, 2.0f);
            if (near && blockMatches(startup, player, client, floorCell, "")) {
                arrivedReady = true;
                waitUntil = now + buildSiteSettle;
            } else if (!near && now >= retryAt && now < deadline) {
                const std::array<std::string, 1> tp{tpCenteredCommand(stand)};
                if (sendCommands(startup, player, worldRev, connection, plan.authorization, tp))
                    retryAt = now + teleportRetry;
            } else if (now >= deadline) {
                failLocked(&startup, "传送至箱子建造平台超时");
            }
            return;
        }
        if (now >= waitUntil) phase = Phase::PlacePlatform;
        return;
    }
    case Phase::PlacePlatform: {
        const std::array<int32_t, 3> chest = chestPositionFor(cursor);
        const std::array<int32_t, 3> stand = chestStandPositionFor(cursor);
        const int32_t minX = stand[0] - 1;
        const int32_t minZ = cursor == 0 ? chest[2] - 1 : chest[2];
        const std::array<std::string, 2> cmds{
            "/fill " + std::to_string(minX) + " " + std::to_string(chest[1] - 1) + " " + std::to_string(minZ) +
                " " + std::to_string(chest[0]) + " " + std::to_string(chest[1] - 1) + " " + std::to_string(chest[2]) + " stone",
            "/fill " + std::to_string(minX) + " " + std::to_string(chest[1]) + " " + std::to_string(minZ) +
                " " + std::to_string(chest[0]) + " " + std::to_string(chest[1] + 1) + " " + std::to_string(chest[2]) + " air"
        };
        if (!sendCommands(startup, player, worldRev, connection, plan.authorization, cmds)) return;
        waitUntil = now + platformSettle;
        phase = Phase::WaitPlatform;
        return;
    }
    case Phase::WaitPlatform: if (now >= waitUntil) { containerRetried = false; phase = Phase::PlaceContainers; } return;
    case Phase::PlaceContainers: {
        const std::array<int32_t, 3> chest = chestPositionFor(cursor);
        std::vector<std::string> cmds;
        cmds.push_back("/setblock " + std::to_string(chest[0]) + " " + std::to_string(chest[1]) + " " + std::to_string(chest[2]) + " chest");
        if (cursor == 0) {
            const std::array<int32_t, 3> anvil = anvilPosition();
            cmds.push_back("/setblock " + std::to_string(anvil[0]) + " " + std::to_string(anvil[1]) + " " + std::to_string(anvil[2]) + " anvil");
        }
        if (!sendCommands(startup, player, worldRev, connection, plan.authorization, cmds)) return;
        arrivedReady = false;
        retryAt = now + std::chrono::seconds(3);
        deadline = now + stepTimeout;
        phase = Phase::WaitContainersPlaced;
        return;
    }
    case Phase::WaitContainersPlaced: {
        const bool chestReady = blockMatches(startup, player, client, chestPositionFor(cursor), "chest");
        const bool anvilReady = cursor != 0 || blockMatches(startup, player, client, anvilPosition(), "anvil");
        if (!arrivedReady) {
            if (chestReady && anvilReady) {
                arrivedReady = true;
                waitUntil = now + containerBlockSettle;
            } else if (!containerRetried && now >= retryAt) {
                containerRetried = true;
                phase = Phase::PlaceContainers;
            } else if (now >= deadline) {
                failLocked(&startup, "未能确认存图箱子或铁砧放置成功");
            }
            return;
        }
        if (now >= waitUntil) phase = Phase::TeleportTile;
        return;
    }
    case Phase::TeleportTile: {
        const Tile& tile = plan.tiles[cursor];
        const std::array<int32_t, 3> target{tile.col * mapTileSize, plan.maxY + tileHoverOffsetY, tile.row * mapTileSize};
        const Json inv = startup.inventoryReader.capture(player);
        const InventoryScan scan = scanPlayerInventory(inv.get());
        if (scan.emptyMapSlot < 0 && scan.occupiedSlots >= 36) {
            failLocked(&startup, "背包已满，请至少空出 1 格后再自动制图");
            return;
        }
        std::vector<std::string> cmds;
        cmds.push_back(tpCenteredCommand(target));
        if (scan.emptyMapSlot < 0) cmds.push_back("/give @s minecraft:empty_map 1");
        if (!sendCommands(startup, player, worldRev, connection, plan.authorization, cmds)) return;
        arrivedReady = false;
        currentMapUuid = -1;
        retryAt = now + teleportRetry;
        deadline = now + teleportTimeout;
        phase = Phase::WaitTileLoad;
        return;
    }
    case Phase::WaitTileLoad: {
        const Tile& tile = plan.tiles[cursor];
        const std::array<int32_t, 3> target{tile.col * mapTileSize, plan.maxY + tileHoverOffsetY, tile.row * mapTileSize};
        if (!arrivedReady) {
            if (playerNear(startup, player, target, 3.0f)) {
                arrivedReady = true;
                waitUntil = now + tileLoadSettle;
            } else if (now >= retryAt && now < deadline) {
                const std::array<std::string, 1> tp{tpCenteredCommand(target)};
                if (sendCommands(startup, player, worldRev, connection, plan.authorization, tp))
                    retryAt = now + teleportRetry;
            } else if (now >= deadline) {
                failLocked(&startup, "传送至图格中心超时");
            }
            return;
        }
        if (now >= waitUntil) { deadline = now + stepTimeout; phase = Phase::EquipEmptyMap; }
        return;
    }
    case Phase::EquipEmptyMap: {
        const Json inv = startup.inventoryReader.capture(player);
        const InventoryScan scan = scanPlayerInventory(inv.get());
        if (scan.emptyMapSlot < 0) {
            if (now >= deadline) failLocked(&startup, "背包中未找到空白地图（empty_map）");
            return;
        }
        const EquipResult equip = enqueueEquipToHotbar(startup, player, invSession, scan.emptyMapSlot, scan.firstEmptyHotbarSlot);
        if (equip.step == EquipStep::Ready) {
            filledCountsBefore = scan.filledPerSlot;
            deadline = now + stepTimeout;
            phase = Phase::UseEmptyMap;
            return;
        }
        if (equip.step != EquipStep::Queued) {
            if (now >= deadline) failLocked(&startup, "切换空白地图请求未能入队");
            return;
        }
        invTicket = equip.ticket;
        deadline = now + stepTimeout;
        phase = Phase::WaitEquip;
        return;
    }
    case Phase::WaitEquip:
    case Phase::WaitHoldEquip:
    case Phase::WaitRenamedEquip: {
        const Phase retryPhase = phase == Phase::WaitEquip ? Phase::EquipEmptyMap
            : (phase == Phase::WaitHoldEquip ? Phase::HoldFilledMapEquip : Phase::EquipRenamedMap);
        const std::string label = phase == Phase::WaitEquip ? "切换空白地图"
            : (phase == Phase::WaitHoldEquip ? "手持已绘制地图" : "切出已改名地图");
        if (!invTicket) { phase = retryPhase; return; }
        const auto res = startup.inventoryTransactions.takeResult(*invTicket);
        if (!res) { if (now >= deadline) failLocked(&startup, label + "超时"); return; }
        invTicket.reset();
        if (res->state != InventoryTransactions::State::Confirmed && !(res->error == "hotbar_selection_superseded" && now < deadline)) {
            failLocked(&startup, label + "失败：" + res->error);
            return;
        }
        phase = retryPhase;
        return;
    }
    case Phase::UseEmptyMap: {
        const uint8_t selected = startup.inventoryReader.selectedHotbar(player);
        const auto held = startup.inventoryReader.transactionSlot(player,
            {InventoryTransactions::Position::playerInventory, selected});
        if (!held || !startup.nativeBlockUse.useAir(player, selected, held->stackId)) {
            if (now >= deadline) failLocked(&startup, "发送使用空白地图请求超时");
            return;
        }
        deadline = now + stepTimeout;
        phase = Phase::WaitFilledMap;
        return;
    }
    case Phase::WaitFilledMap: {
        const Json inv = startup.inventoryReader.capture(player);
        const InventoryScan scan = scanPlayerInventory(inv.get());
        for (int i = 0; i < 36; ++i) {
            if (scan.filledPerSlot[static_cast<size_t>(i)] > filledCountsBefore[static_cast<size_t>(i)]) {
                filledMapSlot = i;
                actionHandle.reset();
                deadline = now + stepTimeout;
                phase = Phase::HoldFilledMapEquip;
                return;
            }
        }
        if (now >= deadline) failLocked(&startup, "使用空白地图后未检测到已绘制地图");
        return;
    }
    case Phase::HoldFilledMapEquip: {
        const Json inv = startup.inventoryReader.capture(player);
        const InventoryScan scan = scanPlayerInventory(inv.get());
        const EquipResult equip = enqueueEquipToHotbar(startup, player, invSession, filledMapSlot, scan.firstEmptyHotbarSlot);
        if (equip.step == EquipStep::Ready) {
            waitUntil = now + mapRenderHold;
            phase = Phase::HoldFilledMap;
            return;
        }
        if (equip.step != EquipStep::Queued) {
            if (now >= deadline) failLocked(&startup, "切换已绘制地图请求未能入队");
            return;
        }
        filledMapSlot = equip.nextSlot;
        invTicket = equip.ticket;
        deadline = now + stepTimeout;
        phase = Phase::WaitHoldEquip;
        return;
    }
    case Phase::HoldFilledMap: {
        if (currentMapUuid == -1) {
            if (const std::optional<atlas::HeldMap> held = startup.inventoryReader.heldMap(player))
                currentMapUuid = held->id;
        }
        if (now >= waitUntil) phase = Phase::TeleportAnvil;
        return;
    }
    case Phase::TeleportAnvil: {
        const std::array<std::string, 2> cmds{tpCenteredCommand(anvilStandPosition()), "/xp 1L @s"};
        if (!sendCommands(startup, player, worldRev, connection, plan.authorization, cmds)) return;
        arrivedReady = false;
        retryAt = now + teleportRetry;
        deadline = now + teleportTimeout;
        phase = Phase::WaitAtAnvil;
        return;
    }
    case Phase::WaitAtAnvil: {
        if (!arrivedReady) {
            const bool near = playerNear(startup, player, anvilStandPosition(), 2.0f);
            if (near && blockMatches(startup, player, client, anvilPosition(), "anvil")) {
                arrivedReady = true;
                waitUntil = now + anvilArriveSettle;
            } else if (!near && now >= retryAt && now < deadline) {
                const std::array<std::string, 1> tp{tpCenteredCommand(anvilStandPosition())};
                if (sendCommands(startup, player, worldRev, connection, plan.authorization, tp))
                    retryAt = now + teleportRetry;
            } else if (now >= deadline) {
                failLocked(&startup, "传送至铁砧位置或加载铁砧超时");
            }
            return;
        }
        if (now >= waitUntil) { deadline = now + stepTimeout; phase = Phase::OpenAnvil; }
        return;
    }
    case Phase::OpenAnvil:
    case Phase::WaitAnvilOpen:
    case Phase::PutAnvilMap:
    case Phase::WaitAnvilInput:
    case Phase::RenameAnvilMap:
    case Phase::WaitAnvilRename:
    case Phase::TakeAnvilResult:
    case Phase::WaitAnvilResult:
    case Phase::CloseAnvil:
    case Phase::WaitAnvilClosed:
    case Phase::WaitAnvilToChest:
        tickAnvil(startup, player, worldRev, now);
        return;

    case Phase::EquipRenamedMap:
    case Phase::TeleportChest:
    case Phase::WaitAtChest:
    case Phase::OpenChest:
    case Phase::WaitChestOpen:
    case Phase::StoreMap:
    case Phase::WaitStoreConfirm:
    case Phase::CloseChest:
    case Phase::WaitChestClosed:
        tickChestStorage(startup, client, player, worldRev, connection, invSession, now);
        return;
    default:
        return;
    }
}

} // namespace infinite::game
