#include "BuildingMapMaker.h"
#include "ContainerScenes.h"
#include "Startup.h"
#include "services/ChestDiscovery.h"
#include <algorithm>
#include <android/log.h>
#include <cassert>
#include <cctype>

namespace infinite::game {
namespace {

std::string normalizeBlockName(std::string_view id) {
    std::string out;
    out.reserve(id.size());
    for (unsigned char ch : id) out.push_back(static_cast<char>(std::tolower(ch)));
    if (out.starts_with("minecraft:")) out.erase(0, 10);
    return out;
}

constexpr size_t slotsPerChest = 27;
constexpr std::chrono::milliseconds anvilActionRetry{150};
constexpr std::chrono::milliseconds anvilCloseFallback{1000};
constexpr std::chrono::milliseconds anvilToChestSettle{800};
constexpr std::chrono::milliseconds chestArriveSettle{400};
constexpr std::chrono::seconds anvilStepTimeout{10};
constexpr std::chrono::seconds chestStepTimeout{12};
constexpr std::chrono::seconds chestTeleportTimeout{30};
constexpr std::chrono::seconds chestTeleportRetry{8};

int findFirstEmptyHotbar(const cJSON* snapshot) {
    std::array<bool, 9> used{};
    const cJSON* items = cJSON_GetObjectItemCaseSensitive(snapshot, "items");
    if (cJSON_IsArray(items)) {
        for (const cJSON* entry = items->child; entry; entry = entry->next) {
            const cJSON* slot = cJSON_GetObjectItemCaseSensitive(entry, "slot");
            const cJSON* count = cJSON_GetObjectItemCaseSensitive(entry, "count");
            if (cJSON_IsNumber(slot) && cJSON_IsNumber(count) && slot->valueint >= 0 && slot->valueint < 9 && count->valueint > 0)
                used[static_cast<size_t>(slot->valueint)] = true;
        }
    }
    for (int i = 0; i < 9; ++i) if (!used[static_cast<size_t>(i)]) return i;
    return -1;
}

} // namespace

std::string BuildingMapMaker::tpCenteredCommand(const std::array<int32_t, 3>& pos) {
    return "/tp @s " + std::to_string(pos[0]) + ".5 " + std::to_string(pos[1]) + " " + std::to_string(pos[2]) + ".5";
}

bool BuildingMapMaker::submitOpenBlock(Startup& startup, void* player, uint64_t worldRev,
    const std::array<int32_t, 3>& blockPos, PlayerActions::Handle& out) {
    const uint8_t selected = startup.inventoryReader.selectedHotbar(player);
    const auto held = startup.inventoryReader.transactionSlot(player,
        {InventoryTransactions::Position::playerInventory, selected});
    if (!held) return false;
    PlayerActions::Request req{worldRev, PlayerActions::Kind::Place};
    req.targeting = PlayerActions::Targeting::ExplicitBlock;
    req.block = PlayerActions::Block{blockPos[0], blockPos[1], blockPos[2], 1};
    req.held = PlayerActions::Request::HeldStack{selected, held->stackId};
    out = startup.playerActions.submit(std::move(req));
    return true;
}

BuildingMapMaker::EquipResult BuildingMapMaker::enqueueEquipToHotbar(Startup& startup, void* player,
    const InventoryTransactions::Session& invSession, int sourceSlot, int firstEmptyHotbarSlot) {
    if (sourceSlot < 9) {
        const uint8_t targetHotbar = static_cast<uint8_t>(sourceSlot);
        if (startup.inventoryReader.selectedHotbar(player) == targetHotbar) {
            return {EquipStep::Ready, std::nullopt, sourceSlot};
        }
        const auto enq = startup.inventoryTransactions.enqueue(
            invSession, InventoryTransactions::Owner::Building,
            InventoryTransactions::Select{targetHotbar, startup.hotbarSelection.userSequence()});
        if (enq.admission != InventoryTransactions::Admission::Queued || !enq.ticket) return {};
        return {EquipStep::Queued, *enq.ticket, sourceSlot};
    }
    const uint8_t selected = startup.inventoryReader.selectedHotbar(player);
    uint16_t dstHotbar = firstEmptyHotbarSlot >= 0 ? static_cast<uint16_t>(firstEmptyHotbarSlot) : 0;
    if (dstHotbar == selected) dstHotbar = static_cast<uint16_t>((selected + 1) % 9);
    const auto src = startup.inventoryReader.transactionSlot(player,
        {InventoryTransactions::Position::playerInventory, static_cast<uint16_t>(sourceSlot)});
    const auto dst = startup.inventoryReader.transactionSlot(player,
        {InventoryTransactions::Position::playerInventory, dstHotbar});
    if (!src || !dst) return {};
    const auto kind = dst->count == 0
        ? InventoryTransactions::Transfer::Kind::WholeMove
        : InventoryTransactions::Transfer::Kind::Swap;
    const uint16_t qty = kind == InventoryTransactions::Transfer::Kind::Swap ? 0 : src->count;
    const auto enq = startup.inventoryTransactions.enqueue(
        invSession, InventoryTransactions::Owner::Building,
        InventoryTransactions::Transfer{kind, *src, *dst, qty});
    if (enq.admission != InventoryTransactions::Admission::Queued || !enq.ticket) return {};
    return {EquipStep::Queued, *enq.ticket, static_cast<int>(dstHotbar)};
}

bool BuildingMapMaker::playerNear(Startup& startup, void* player, const std::array<int32_t, 3>& target, float maxDist) {
    if (!startup.playerEnvironment.ready(PlayerEnvironment::Kind::Spatial)) return true;
    try {
        const PlayerEnvironment::Position pos = startup.playerEnvironment.playerPosition(player);
        const float dx = pos.point[0] - (static_cast<float>(target[0]) + 0.5f);
        const float dz = pos.point[2] - (static_cast<float>(target[2]) + 0.5f);
        return (dx * dx + dz * dz) <= maxDist * maxDist;
    } catch (const Error&) {
        return false;
    }
}

bool BuildingMapMaker::blockMatches(Startup& startup, void* player, void* client,
    const std::array<int32_t, 3>& pos, std::string_view expected) {
    const std::optional<std::string> name = startup.playerEnvironment.readBlockName(
        player, client, {pos[0], pos[1], pos[2]});
    if (!name) return false;
    if (expected.empty()) return true;
    return normalizeBlockName(*name).find(expected) != std::string::npos;
}

std::string BuildingMapMaker::formatMapTileName(const Tile& tile, const Plan& plan) {
    const int32_t row = tile.row - plan.minRow + 1;
    const int32_t col = tile.col - plan.minCol + 1;
    std::string formatted = "地图 " + std::to_string(row) + "行" + std::to_string(col) + "列";
    assert(formatted.size() <= 22);
    return formatted;
}

std::string BuildingMapMaker::stageTextLocked() const {
    const std::string progress = std::to_string(std::min(cursor + 1, plan.tiles.size())) +
        "/" + std::to_string(plan.tiles.size());
    switch (phase) {
    case Phase::TeleportBuildSite:
    case Phase::WaitBuildSite:
    case Phase::PlacePlatform:
    case Phase::WaitPlatform:
    case Phase::PlaceContainers:
    case Phase::WaitContainersPlaced: return "自动制图 " + progress + " · 搭建存图平台与箱子铁砧";
    case Phase::TeleportTile:
    case Phase::WaitTileLoad: return "自动制图 " + progress + " · 传送至图格中心加载区块";
    case Phase::EquipEmptyMap:
    case Phase::WaitEquip: return "自动制图 " + progress + " · 切换空白地图";
    case Phase::UseEmptyMap:
    case Phase::WaitFilledMap:
    case Phase::HoldFilledMapEquip:
    case Phase::WaitHoldEquip:
    case Phase::HoldFilledMap: return "自动制图 " + progress + " · 创建并等待地图渲染";
    case Phase::TeleportAnvil:
    case Phase::WaitAtAnvil: return "自动制图 " + progress + " · 传送至铁砧旁";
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
    case Phase::WaitAnvilToChest: return "自动制图 " + progress + " · 铁砧静默改名（" + formatMapTileName(plan.tiles[cursor], plan) + "）";
    case Phase::EquipRenamedMap:
    case Phase::WaitRenamedEquip:
    case Phase::TeleportChest:
    case Phase::WaitAtChest: return "自动制图 " + progress + " · 准备存入目标箱子";
    case Phase::OpenChest:
    case Phase::WaitChestOpen: return "自动制图 " + progress + " · 静默打开箱子";
    case Phase::StoreMap:
    case Phase::WaitStoreConfirm: return "自动制图 " + progress + " · 存入已改名地图";
    case Phase::CloseChest:
    case Phase::WaitChestClosed: return "自动制图 " + progress + " · 关闭箱子";
    case Phase::Complete: return "像素画与地图存箱已完成（共 " + std::to_string(plan.tiles.size()) + " 张地图）";
    case Phase::Failed: return errorText.empty() ? "自动制图存箱失败" : errorText;
    default: return "准备自动制图";
    }
}

bool BuildingMapMaker::tickAnvil(Startup& startup, void* player, uint64_t worldRev,
    std::chrono::steady_clock::time_point now) {
    const std::array<int32_t, 3> anvilPos = anvilPosition();
    switch (phase) {
    case Phase::OpenAnvil: {
        if (startup.inventoryPort.anvil(worldRev) && startup.containerScenes.heldAnvil()) {
            deadline = now + anvilStepTimeout;
            phase = Phase::PutAnvilMap;
            return true;
        }
        const chest::Location loc{anvilPos, std::nullopt};
        if (!startup.containerScenes.arm(worldRev, loc, player, startup.inventoryPort,
                ContainerScenes::anvilContainerType)) {
            if (now >= deadline) failLocked(&startup, "无法静默拦截铁砧界面");
            return true;
        }
        containerArmed = true;
        if (!submitOpenBlock(startup, player, worldRev, anvilPos, actionHandle)) {
            startup.containerScenes.retire(false);
            containerArmed = false;
            return true;
        }
        retryAt = now;
        deadline = now + anvilStepTimeout;
        phase = Phase::WaitAnvilOpen;
        return true;
    }
    case Phase::WaitAnvilOpen: {
        const auto open = startup.inventoryPort.anvil(worldRev);
        if (open && open->position == anvilPos && startup.containerScenes.heldAnvil()) {
            actionHandle.reset();
            deadline = now + anvilStepTimeout;
            phase = Phase::PutAnvilMap;
            return true;
        }
        if (actionHandle) {
            const PlayerActions::Result state = actionHandle->status();
            if ((state.state == PlayerActions::State::Rejected || state.state == PlayerActions::State::Cancelled) &&
                now >= retryAt && now < deadline) {
                retryAt = now + anvilActionRetry;
                submitOpenBlock(startup, player, worldRev, anvilPos, actionHandle);
                return true;
            }
        }
        if (now >= deadline) failLocked(&startup, "静默打开铁砧超时");
        return true;
    }
    case Phase::PutAnvilMap: {
        if (filledMapSlot < 0 || filledMapSlot >= 36) {
            failLocked(&startup, "待改名地图槽位无效");
            return true;
        }
        const auto srcSlot = startup.inventoryReader.transactionSlot(player,
            {InventoryTransactions::Position::playerInventory, static_cast<uint16_t>(filledMapSlot)});
        if (!srcSlot || srcSlot->count != 1 || srcSlot->stackId <= 0) {
            failLocked(&startup, "背包中找不到待改名的单张地图");
            return true;
        }
        startup.inventoryPort.clearAnvilInput();
        if (!startup.inventoryPort.sendAnvilInput(player, worldRev, static_cast<uint16_t>(filledMapSlot), 1, srcSlot->stackId)) {
            if (now >= deadline) failLocked(&startup, "发送地图放入铁砧请求失败");
            return true;
        }
        deadline = now + anvilStepTimeout;
        phase = Phase::WaitAnvilInput;
        return true;
    }
    case Phase::WaitAnvilInput: {
        startup.containerScenes.tickHeldAnvil();
        const auto state = startup.inventoryPort.anvilInputState(worldRev);
        if (state == InventoryTransactionPort::AnvilInputState::Rejected) {
            failLocked(&startup, "服务端拒绝将地图放入铁砧");
            return true;
        }
        if (state == InventoryTransactionPort::AnvilInputState::Accepted &&
            startup.containerScenes.anvilInputOccupied(startup.inventoryReader)) {
            deadline = now + anvilStepTimeout;
            phase = Phase::RenameAnvilMap;
            return true;
        }
        if (now >= deadline) failLocked(&startup, "等待地图进入铁砧超时");
        return true;
    }
    case Phase::RenameAnvilMap: {
        const std::string title = formatMapTileName(plan.tiles[cursor], plan);
        if (!startup.containerScenes.renameHeldAnvil(title)) {
            failLocked(&startup, "静默设置铁砧名称失败");
            return true;
        }
        deadline = now + anvilStepTimeout;
        phase = Phase::WaitAnvilRename;
        return true;
    }
    case Phase::WaitAnvilRename: {
        startup.containerScenes.tickHeldAnvil();
        const std::string title = formatMapTileName(plan.tiles[cursor], plan);
        if (startup.containerScenes.anvilPreviewReady(startup.inventoryReader, title, currentMapUuid)) {
            deadline = now + anvilStepTimeout;
            phase = Phase::TakeAnvilResult;
            return true;
        }
        if (now >= deadline) failLocked(&startup, "等待铁砧改名预览与配方就绪超时");
        return true;
    }
    case Phase::TakeAnvilResult:
        if (!startup.containerScenes.takeHeldAnvilResult()) {
            failLocked(&startup, "静默触发铁砧改名产出失败");
            return true;
        }
        // Tick the held AnvilScreenController so queued 3-action ItemStackRequest flushes immediately.
        startup.containerScenes.tickHeldAnvil();
        deadline = now + anvilStepTimeout;
        phase = Phase::WaitAnvilResult;
        return true;
    case Phase::WaitAnvilResult: {
        startup.containerScenes.tickHeldAnvil();
        const std::string title = formatMapTileName(plan.tiles[cursor], plan);
        if (!startup.containerScenes.anvilInputOccupied(startup.inventoryReader)) {
            if (const std::optional<int> renamed =
                    startup.inventoryReader.findRenamedMapSlot(player, currentMapUuid, title)) {
                filledMapSlot = *renamed;
                __android_log_print(ANDROID_LOG_INFO, "InfiniteMapMaker",
                    "renamed tile=%zu/%zu name=%s slot=%d uuid=%lld",
                    cursor + 1, plan.tiles.size(), title.c_str(), filledMapSlot,
                    static_cast<long long>(currentMapUuid));
                phase = Phase::CloseAnvil;
                return true;
            }
        }
        if (now >= deadline) failLocked(&startup, "铁砧静默改名超时（请确认处于创造模式或拥有足够经验）");
        return true;
    }
    case Phase::CloseAnvil:
        startup.inventoryPort.clearAnvilInput();
        if (containerArmed) {
            startup.containerScenes.retire(true);
            containerArmed = false;
        }
        closeFallbackAt = now + anvilCloseFallback;
        deadline = now + anvilStepTimeout;
        phase = Phase::WaitAnvilClosed;
        return true;
    case Phase::WaitAnvilClosed:
        if (startup.containerScenes.heldAnvil()) {
            if (now >= deadline) failLocked(&startup, "关闭静默铁砧场景超时");
            return true;
        }
        if (startup.inventoryPort.anvil(worldRev)) {
            if (now >= closeFallbackAt) startup.inventoryPort.clearAnvilWindow(worldRev);
            else return true;
        }
        waitUntil = now + anvilToChestSettle;
        phase = Phase::WaitAnvilToChest;
        return true;
    case Phase::WaitAnvilToChest:
        if (now >= waitUntil) {
            deadline = now + anvilStepTimeout;
            phase = Phase::EquipRenamedMap;
        }
        return true;
    default:
        return false;
    }
}

bool BuildingMapMaker::tickChestStorage(Startup& startup, void* client, void* player, uint64_t worldRev,
    const std::optional<uint64_t>& connection, const InventoryTransactions::Session& invSession,
    std::chrono::steady_clock::time_point now) {
    switch (phase) {
    case Phase::EquipRenamedMap: {
        if (filledMapSlot >= 0 && filledMapSlot < 9) {
            phase = cursor >= slotsPerChest ? Phase::TeleportChest : Phase::OpenChest;
            deadline = now + chestStepTimeout;
            return true;
        }
        const Json inv = startup.inventoryReader.capture(player);
        const EquipResult equip = enqueueEquipToHotbar(startup, player, invSession, filledMapSlot, findFirstEmptyHotbar(inv.get()));
        if (equip.step == EquipStep::Ready) {
            phase = cursor >= slotsPerChest ? Phase::TeleportChest : Phase::OpenChest;
            deadline = now + chestStepTimeout;
            return true;
        }
        if (equip.step != EquipStep::Queued) {
            if (now >= deadline) failLocked(&startup, "移入改名地图至快捷栏失败");
            return true;
        }
        filledMapSlot = equip.nextSlot;
        invTicket = equip.ticket;
        deadline = now + chestStepTimeout;
        phase = Phase::WaitRenamedEquip;
        return true;
    }
    case Phase::TeleportChest: {
        const std::array<std::string, 1> cmds{tpCenteredCommand(chestStandPositionFor(cursor))};
        if (!sendCommands(startup, player, worldRev, connection, plan.authorization, cmds)) return true;
        arrivedReady = false;
        retryAt = now + chestTeleportRetry;
        deadline = now + chestTeleportTimeout;
        phase = Phase::WaitAtChest;
        return true;
    }
    case Phase::WaitAtChest: {
        if (!arrivedReady) {
            const bool near = playerNear(startup, player, chestStandPositionFor(cursor), 2.0f);
            if (near && blockMatches(startup, player, client, chestPositionFor(cursor), "chest")) {
                arrivedReady = true;
                waitUntil = now + chestArriveSettle;
            } else if (!near && now >= retryAt && now < deadline) {
                const std::array<std::string, 1> tp{tpCenteredCommand(chestStandPositionFor(cursor))};
                if (sendCommands(startup, player, worldRev, connection, plan.authorization, tp))
                    retryAt = now + chestTeleportRetry;
            } else if (now >= deadline) {
                failLocked(&startup, "传送至目标箱子位置超时");
            }
            return true;
        }
        if (now >= waitUntil) { deadline = now + chestStepTimeout; phase = Phase::OpenChest; }
        return true;
    }
    case Phase::OpenChest: {
        const auto chestPos = chestPositionFor(cursor);
        if (const auto open = startup.inventoryPort.container(worldRev)) {
            if (open->position == chestPos) { phase = Phase::StoreMap; return true; }
            if (now >= deadline) failLocked(&startup, "已有其他容器窗口打开");
            return true;
        }
        const chest::Location loc{chestPos, std::nullopt};
        if (!startup.containerScenes.arm(worldRev, loc, player, startup.inventoryPort)) return true;
        containerArmed = true;
        if (!submitOpenBlock(startup, player, worldRev, chestPos, actionHandle)) {
            startup.containerScenes.retire(false);
            containerArmed = false;
            return true;
        }
        retryAt = now;
        deadline = now + chestStepTimeout;
        phase = Phase::WaitChestOpen;
        return true;
    }
    case Phase::WaitChestOpen: {
        const auto chestPos = chestPositionFor(cursor);
        const auto open = startup.inventoryPort.container(worldRev);
        if (open && open->position == chestPos) { actionHandle.reset(); phase = Phase::StoreMap; return true; }
        if (actionHandle) {
            const PlayerActions::Result state = actionHandle->status();
            if ((state.state == PlayerActions::State::Rejected || state.state == PlayerActions::State::Cancelled) &&
                now >= retryAt && now < deadline) {
                retryAt = now + anvilActionRetry;
                submitOpenBlock(startup, player, worldRev, chestPos, actionHandle);
                return true;
            }
        }
        if (now >= deadline) failLocked(&startup, "打开存图箱子超时");
        return true;
    }
    case Phase::StoreMap: {
        const auto open = startup.inventoryPort.container(worldRev);
        if (!open || open->position != chestPositionFor(cursor)) { failLocked(&startup, "存图箱子窗口已关闭"); return true; }
        if (filledMapSlot < 0 || filledMapSlot >= 36) { failLocked(&startup, "地图槽位索引无效"); return true; }
        const uint16_t targetIndex = static_cast<uint16_t>(cursor % slotsPerChest);
        std::optional<InventoryTransactions::Slot> dstSlot;
        const bool visited = startup.inventoryPort.visitContainer(player, worldRev, *open,
            [&](const ContainerReader::Borrowed& model) {
                if (targetIndex < model.capacity) {
                    const auto slot = startup.inventoryReader.transactionStack(model.slot(targetIndex), {open->opening, targetIndex});
                    if (slot && slot->count == 0) dstSlot = slot;
                }
            });
        if (!visited || !dstSlot) { failLocked(&startup, "存图箱子目标槽位被占用或不可读"); return true; }
        const auto srcSlot = startup.inventoryReader.transactionSlot(player,
            {InventoryTransactions::Position::playerInventory, static_cast<uint16_t>(filledMapSlot)});
        if (!srcSlot || srcSlot->count == 0) { failLocked(&startup, "背包中找不到待存入的已改名地图"); return true; }
        const auto enq = startup.inventoryTransactions.enqueue(
            invSession, InventoryTransactions::Owner::Building,
            InventoryTransactions::Transfer{InventoryTransactions::Transfer::Kind::Move, *srcSlot, *dstSlot, srcSlot->count});
        if (enq.admission != InventoryTransactions::Admission::Queued || !enq.ticket) {
            if (now >= deadline) failLocked(&startup, "存入地图事务入队失败");
            return true;
        }
        invTicket = *enq.ticket;
        deadline = now + chestStepTimeout;
        phase = Phase::WaitStoreConfirm;
        return true;
    }
    case Phase::WaitStoreConfirm: {
        if (!invTicket) { phase = Phase::CloseChest; return true; }
        const auto res = startup.inventoryTransactions.takeResult(*invTicket);
        if (!res) { if (now >= deadline) failLocked(&startup, "存入地图至箱子超时"); return true; }
        invTicket.reset();
        if (res->state != InventoryTransactions::State::Confirmed) {
            const std::string detail = !res->error.empty() ? res->error
                : (res->state == InventoryTransactions::State::Ambiguous ? "readback_timeout" : "rejected");
            failLocked(&startup, "存入地图至箱子失败：" + detail);
            return true;
        }
        __android_log_print(ANDROID_LOG_INFO, "InfiniteMapMaker",
            "stored tile=%zu/%zu into chest=%zu slot=%zu",
            cursor + 1, plan.tiles.size(), cursor / slotsPerChest, cursor % slotsPerChest);
        phase = Phase::CloseChest;
        return true;
    }
    case Phase::CloseChest: {
        if (containerArmed) {
            startup.containerScenes.retire(true);
            containerArmed = false;
        } else {
            const chest::Location loc{chestPositionFor(cursor), std::nullopt};
            startup.containerScenes.pop(client, player, loc);
        }
        closeFallbackAt = now + anvilCloseFallback;
        deadline = now + chestStepTimeout;
        phase = Phase::WaitChestClosed;
        return true;
    }
    case Phase::WaitChestClosed: {
        if (startup.inventoryPort.container(worldRev)) {
            if (now >= closeFallbackAt) startup.inventoryPort.clearChestWindow(worldRev);
            else return true;
        }
        ++cursor;
        if (cursor >= plan.tiles.size()) {
            if (feedbackMutedByMaker) {
                static const std::array<std::string, 1> kRestore{"/gamerule sendcommandfeedback true"};
                sendCommands(startup, player, worldRev, connection, plan.authorization, kRestore);
                feedbackMutedByMaker = false;
            }
            phase = Phase::Complete;
        } else {
            phase = Phase::TeleportBuildSite;
        }
        return true;
    }
    default:
        return false;
    }
}

} // namespace infinite::game
