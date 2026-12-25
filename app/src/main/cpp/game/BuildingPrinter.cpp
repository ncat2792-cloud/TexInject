#include "BuildingFeature.h"
#include "BlockData.h"
#include "Startup.h"
#include "building/BlockTransform.h"
#include "generated/Layout.h"
#include "services/DisplayNames.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace infinite {
void saveFeatureSettings(const char* id, const cJSON& settings);
}

namespace infinite::game {
namespace {
using Transactions = InventoryTransactions;
constexpr Transactions::Owner printerOwner = Transactions::Owner::Building;
constexpr std::chrono::milliseconds attemptCooldown{650};
constexpr std::chrono::milliseconds statsRefreshInterval{400};
constexpr std::chrono::seconds queueLimit{2};
constexpr int32_t chunkEdge = building::ChunkedBlueprint::subchunkEdge;

struct SlotItem {
    std::string key;
    int32_t networkId = 0;
    uint16_t count = 0;
};

struct CandidateCell {
    uint64_t cellKey;
    uint32_t paletteIdx;
    std::array<int32_t, 3> worldPos;
    double distSq;
};

std::string resolvePrinterMaterialName(const DisplayNames* names, const std::string& canonicalKey,
    const std::string& bedrockId, uint16_t aux) {
    if (canonicalKey.empty()) return {};
    if (names != nullptr) {
        std::string found = names->item("minecraft:" + canonicalKey, 0);
        if (!found.empty()) return found;
        found = names->block("minecraft:" + canonicalKey, 0);
        if (!found.empty()) return found;
        if (!bedrockId.empty()) {
            const size_t bracket = bedrockId.find('[');
            std::string clean = bracket == std::string::npos ? bedrockId : bedrockId.substr(0, bracket);
            if (clean.find(':') == std::string::npos) clean.insert(0, "minecraft:");
            found = names->block(clean, aux);
            if (!found.empty()) return found;
        }
    }
    return canonicalKey;
}

bool readPlayerSlots(const Json& snap, uint8_t& selected, std::array<SlotItem, 36>& slots) {
    const cJSON* sel = cJSON_GetObjectItemCaseSensitive(snap.get(), "selectedSlot");
    if (!cJSON_IsNumber(sel) || sel->valueint < 0 || sel->valueint >= 9) return false;
    selected = static_cast<uint8_t>(sel->valueint);
    const cJSON* items = cJSON_GetObjectItemCaseSensitive(snap.get(), "items");
    if (!cJSON_IsArray(items)) return true;
    for (const cJSON* row = items->child; row != nullptr; row = row->next) {
        const cJSON* s = cJSON_GetObjectItemCaseSensitive(row, "slot");
        const cJSON* id = cJSON_GetObjectItemCaseSensitive(row, "id");
        const cJSON* count = cJSON_GetObjectItemCaseSensitive(row, "count");
        if (!cJSON_IsNumber(s) || s->valueint < 0 || s->valueint >= 36 || !cJSON_IsString(id) || !cJSON_IsNumber(count))
            continue;
        const cJSON* aux = cJSON_GetObjectItemCaseSensitive(row, "aux");
        const cJSON* net = cJSON_GetObjectItemCaseSensitive(row, "networkId");
        const uint16_t auxVal = cJSON_IsNumber(aux) && aux->valueint >= 0 ? static_cast<uint16_t>(aux->valueint) : 0;
        const building::MaterialRequirement req = building::projectionMaterialKey(id->valuestring, auxVal);
        SlotItem& dst = slots[static_cast<size_t>(s->valueint)];
        dst.key = req.key;
        dst.count = static_cast<uint16_t>(std::clamp(count->valueint, 0, 255));
        dst.networkId = cJSON_IsNumber(net) ? net->valueint : 0;
    }
    return true;
}

std::optional<uint8_t> chooseTransferDestination(const std::array<SlotItem, 36>& slots, uint8_t selected) {
    std::optional<uint8_t> fallback;
    for (int i = 8; i >= 0; --i) {
        if (static_cast<uint8_t>(i) == selected) continue;
        if (slots[static_cast<size_t>(i)].count == 0) return static_cast<uint8_t>(i);
        if (!fallback && slots[static_cast<size_t>(i)].networkId > 0) fallback = static_cast<uint8_t>(i);
    }
    return fallback;
}
} // namespace

void BuildingFeature::resetPrinterRuntime() {
    printer.enabled = false;
    printer.state = ProjectionPrinter::State::Off;
    printer.counters = {};
    printer.statusText.clear();
    printer.missingKey.clear();
    printer.missingBedrockId.clear();
    printer.missingAux = 0;
    printer.pending.reset();
    printer.movedSlot.reset();
    printer.nextStep = {};
    printer.nextStats = {};
    printer.cellCooldowns.clear();
}

void BuildingFeature::cancelPrinterWork(Startup& startup) {
    if (printer.pending) {
        startup.inventoryTransactions.cancel(printer.pending->ticket);
        if (!printer.pending->isTransfer)
            startup.inventoryTransactions.interruptSelection(printer.pending->ticket);
        printer.pending.reset();
    }
    printer.movedSlot.reset();
    startup.inventoryTransactions.release(printerOwner);
}

Json BuildingFeature::printerStatus(const LoadNames& loadNames) const {
    PrinterRuntime copy;
    int rate = ProjectionPrinter::defaultRate;
    bool pullFromBackpack = true;
    bool activeProjection = false;
    {
        std::lock_guard lock(mutex);
        copy.enabled = printer.enabled;
        copy.state = printer.state;
        copy.counters = printer.counters;
        copy.statusText = printer.statusText;
        copy.missingKey = printer.missingKey;
        copy.missingBedrockId = printer.missingBedrockId;
        copy.missingAux = printer.missingAux;
        rate = settings.printerRate;
        pullFromBackpack = settings.printerPullFromBackpack;
        activeProjection = projecting;
    }
    std::string missingDisplay;
    if (!copy.missingKey.empty()) {
        const std::shared_ptr<const DisplayNames> names = loadNames ? loadNames() : nullptr;
        missingDisplay = resolvePrinterMaterialName(names.get(), copy.missingKey, copy.missingBedrockId, copy.missingAux);
    }
    std::string status = copy.statusText;
    if (copy.state == ProjectionPrinter::State::WaitingMaterial && !missingDisplay.empty())
        status = "缺少材料：" + missingDisplay;

    Json result = object();
    cJSON_AddBoolToObject(result.get(), "ready", activeProjection);
    cJSON_AddBoolToObject(result.get(), "enabled", copy.enabled);
    cJSON_AddNumberToObject(result.get(), "rate", rate);
    cJSON_AddBoolToObject(result.get(), "pullFromBackpack", pullFromBackpack);
    setString(result.get(), "state", ProjectionPrinter::stateName(copy.state));
    cJSON_AddNumberToObject(result.get(), "stateCode", static_cast<int>(copy.state));
    setString(result.get(), "status", status);
    setString(result.get(), "missingMaterial", missingDisplay);
    cJSON_AddNumberToObject(result.get(), "total", static_cast<double>(copy.counters.total));
    cJSON_AddNumberToObject(result.get(), "placed", static_cast<double>(copy.counters.placed));
    cJSON_AddNumberToObject(result.get(), "skipped", static_cast<double>(copy.counters.skipped));
    return result;
}

Json BuildingFeature::configurePrinter(const cJSON& arguments, const LoadNames& loadNames) {
    if (!cJSON_IsObject(&arguments)) throw Error("invalid_argument", "投影打印机设置需要对象");
    {
        std::lock_guard lock(mutex);
        bool persistSettings = false;
        building::ProjectionSettings next = settings;
        if (const cJSON* enabled = cJSON_GetObjectItemCaseSensitive(&arguments, "enabled")) {
            if (!cJSON_IsBool(enabled)) throw Error("invalid_argument", "enabled 需要布尔值");
            printer.enabled = cJSON_IsTrue(enabled);
            if (!printer.enabled) {
                printer.state = ProjectionPrinter::State::Off;
                printer.statusText.clear();
                printer.missingKey.clear();
            } else {
                printer.state = projecting ? ProjectionPrinter::State::Idle : ProjectionPrinter::State::Off;
                printer.nextStep = {};
                printer.nextStats = {};
            }
        }
        if (const cJSON* rate = cJSON_GetObjectItemCaseSensitive(&arguments, "rate")) {
            const int64_t val = integerField(&arguments, "rate");
            if (val < ProjectionPrinter::minimumRate || val > ProjectionPrinter::maximumRate)
                throw Error("invalid_argument", "打印速度超出 1..20 方块/秒");
            next.printerRate = static_cast<int>(val);
            persistSettings = true;
        }
        if (const cJSON* pull = cJSON_GetObjectItemCaseSensitive(&arguments, "pullFromBackpack")) {
            if (!cJSON_IsBool(pull)) throw Error("invalid_argument", "pullFromBackpack 需要布尔值");
            next.printerPullFromBackpack = cJSON_IsTrue(pull);
            persistSettings = true;
        }
        if (persistSettings) {
            saveFeatureSettings("building", *next.json());
            settings = next;
        }
    }
    return printerStatus(loadNames);
}

void BuildingFeature::advanceProjectionPrinter(Startup& startup, void* game) {
    const ProjectionPrinter::Time now = ProjectionPrinter::Clock::now();
    std::shared_ptr<building::ChunkedProjection> source;
    building::Document::Position anchor{};
    building::ProjectionSettings style;
    bool enabled = false;
    {
        std::lock_guard lock(mutex);
        if (printer.pending) {
            const std::optional<Transactions::Result> res = startup.inventoryTransactions.takeResult(printer.pending->ticket);
            if (res) {
                const PrinterPending done = *printer.pending;
                printer.pending.reset();
                if (res->state == Transactions::State::Confirmed && done.isTransfer) {
                    printer.movedSlot = done.targetSlot;
                } else if (res->state != Transactions::State::Confirmed) {
                    printer.nextStep = now + std::chrono::milliseconds{300};
                    startup.inventoryTransactions.release(printerOwner);
                }
            }
        }
        if (!projecting || projection == nullptr) {
            if (printer.pending) cancelPrinterWork(startup);
            return;
        }
        if (now >= printer.nextStats) {
            printer.counters = projection->printerCounters(origin, settings);
            printer.nextStats = now + statsRefreshInterval;
        }
        enabled = printer.enabled;
        if (!enabled) {
            if (printer.pending) cancelPrinterWork(startup);
            printer.state = ProjectionPrinter::State::Off;
            printer.missingKey.clear();
            return;
        }
        if (printer.pending || now < printer.nextStep) return;
        source = projection;
        anchor = origin;
        style = settings;
    }

    const uint64_t worldRev = startup.worlds.revision();
    const std::optional<uint64_t> connGen = startup.worlds.connectionGeneration(worldRev);
    if (!connGen || startup.inventoryPort.manualWindowOpen(worldRev)) {
        std::lock_guard lock(mutex);
        cancelPrinterWork(startup);
        printer.state = ProjectionPrinter::State::Idle;
        printer.statusText = "打开界面时自动暂停打印";
        return;
    }
    if (!startup.nativeBlockUse.ready() || !startup.inventoryReader.inspectionReady() ||
        !startup.hotbarSelection.ready() || !startup.inventoryPort.native.ready() ||
        !startup.playerEnvironment.ready(PlayerEnvironment::Kind::Blocks) ||
        !startup.playerEnvironment.ready(PlayerEnvironment::Kind::Spatial)) {
        std::lock_guard lock(mutex);
        printer.state = ProjectionPrinter::State::Error;
        printer.statusText = "方块放置或背包服务不可用";
        return;
    }

    void* client = startup.clients.primary(game);
    void* player = (client && startup.playerObservation.controlAllowed(client)) ? startup.clients.player(client) : nullptr;
    if (!player) return;

    const Transactions::Session scope{worldRev, *connGen};
    {
        std::lock_guard lock(mutex);
        if (printer.movedSlot) {
            const uint8_t dst = *printer.movedSlot;
            printer.movedSlot.reset();
            if (startup.inventoryReader.selectedHotbar(player) != dst) {
                if (startup.inventoryTransactions.acquire(scope, printerOwner)) {
                    const Transactions::Select select{dst, startup.hotbarSelection.userSequence()};
                    const Transactions::EnqueueResult adm = startup.inventoryTransactions.enqueue(
                        scope, printerOwner, select, now + queueLimit);
                    if (adm.admission == Transactions::Admission::Queued) {
                        printer.pending = PrinterPending{*adm.ticket, worldRev, false, dst};
                        printer.state = ProjectionPrinter::State::Running;
                        return;
                    }
                }
            }
        }
    }

    uint8_t selectedSlot = 0;
    std::array<SlotItem, 36> invSlots{};
    try {
        const Json snap = startup.inventoryReader.capture(player);
        if (!readPlayerSlots(snap, selectedSlot, invSlots)) return;
    } catch (const Error& failure) {
        if (failure.code != "inventory_unavailable" && failure.code != "inventory_wire") throw;
        return;
    }

    PlayerEnvironment& env = startup.playerEnvironment;
    const PlayerEnvironment::Position feet = env.playerPosition(player);
    const std::array<double, 3> playerFeet{feet.point[0], feet.feetY, feet.point[2]};
    const std::array<double, 3> eyePos{feet.point[0], feet.feetY + 1.62, feet.point[2]};
    void* dim = reinterpret_cast<void*(*)(void*)>(env.dimension)(player);
    const PlayerEnvironment::BlockSource blocks = env.openBlocks(client, dim);
    if (blocks.error != nullptr) return;

    const building::ChunkedBlueprint& bp = source->blueprint();
    const building::BlockTransform xform(style.rotateX, style.rotateY, bp.minimum(), bp.maximum());
    const building::Document::Position effOrigin = xform.effectiveOrigin(anchor);
    const auto& palette = bp.palette();
    const int64_t bottom = int64_t{anchor[1]} + xform.anchoredMin()[1];
    const int32_t relPx = static_cast<int32_t>(std::floor(eyePos[0])) - effOrigin[0];
    const int32_t relPy = static_cast<int32_t>(std::floor(eyePos[1])) - effOrigin[1];
    const int32_t relPz = static_cast<int32_t>(std::floor(eyePos[2])) - effOrigin[2];
    const int32_t pcx = building::ChunkedBlueprint::floorDiv16(relPx);
    const int32_t pcy = building::ChunkedBlueprint::floorDiv16(relPy);
    const int32_t pcz = building::ChunkedBlueprint::floorDiv16(relPz);

    std::vector<CandidateCell> candidates;
    candidates.reserve(64);
    for (int32_t dy = -1; dy <= 1; ++dy) {
        for (int32_t dz = -1; dz <= 1; ++dz) {
            for (int32_t dx = -1; dx <= 1; ++dx) {
                const std::array<int32_t, 3> origC = xform.inverseCoord({pcx + dx, pcy + dy, pcz + dz});
                const std::optional<uint32_t> dir = bp.findChunk(origC[0], origC[1], origC[2]);
                if (!dir) continue;
                const std::optional<building::ChunkedProjection::ResidentSnapshot> snap =
                    source->snapshotChunk(*dir, true);
                if (!snap) continue;
                const std::array<int32_t, 3> rc = xform.applyCoord(snap->data->coord);
                const int32_t bx = rc[0] * chunkEdge;
                const int32_t by = rc[1] * chunkEdge;
                const int32_t bz = rc[2] * chunkEdge;
                for (uint16_t localIdx : snap->data->nonAirIndices) {
                    if (snap->matches[localIdx] != building::MatchState::Pending) continue;
                    const uint32_t palId = snap->data->grid[localIdx];
                    if (palId == 0u || !palette[palId - 1u].placeable) continue;
                    const std::array<int32_t, 3> rlc = xform.applyLocal(
                        {localIdx & 15, (localIdx >> 8) & 15, (localIdx >> 4) & 15});
                    const std::array<int32_t, 3> wp{
                        effOrigin[0] + bx + rlc[0],
                        effOrigin[1] + by + rlc[1],
                        effOrigin[2] + bz + rlc[2]
                    };
                    if (!style.layer(wp[1], bottom)) continue;
                    const double cdx = wp[0] + 0.5 - eyePos[0];
                    const double cdy = wp[1] + 0.5 - eyePos[1];
                    const double cdz = wp[2] + 0.5 - eyePos[2];
                    const double dSq = cdx * cdx + cdy * cdy + cdz * cdz;
                    if (dSq > 26.0) continue;
                    const uint64_t cellKey = (static_cast<uint64_t>(*dir) << 16) | localIdx;
                    candidates.push_back({cellKey, palId - 1u, wp, dSq});
                }
            }
        }
    }

    std::sort(candidates.begin(), candidates.end(), [](const CandidateCell& a, const CandidateCell& b) {
        if (a.worldPos[1] != b.worldPos[1]) return a.worldPos[1] < b.worldPos[1];
        return a.distSq < b.distSq;
    });

    const auto validSupport = [&](const std::array<int32_t, 3>& sp) -> bool {
        const PlayerEnvironment::BlockView view = env.readBlock(blocks, {sp[0], sp[1], sp[2]});
        if (view.error != nullptr || view.block == nullptr) return false;
        const void* legacy = field<const void*>(view.block, abi::PlayerEnvironment_blockLegacy);
        if (!legacy) return false;
        const std::string_view name = blockName(legacy);
        if (building::isProjectionAir(name)) return false;
        const uint16_t aux = field<uint16_t>(view.block, abi::PlayerEnvironment_blockData);
        return !ProjectionPrinter::isUnsafeSupport(building::canonicalizeProjectionBlock(name, aux).name);
    };

    const std::set<int32_t> fenced = startup.inventoryTransactions.stackFences();
    bool sawWaitingSupport = false;
    std::string missingKey, missingBedrockId;
    uint16_t missingAux = 0;

    for (const CandidateCell& cand : candidates) {
        {
            std::lock_guard lock(mutex);
            const auto cit = printer.cellCooldowns.find(cand.cellKey);
            if (cit != printer.cellCooldowns.end() && now < cit->second) continue;
        }
        const PlayerEnvironment::BlockView current = env.readBlock(blocks, {cand.worldPos[0], cand.worldPos[1], cand.worldPos[2]});
        if (current.error != nullptr || current.block == nullptr) continue;
        const void* curLegacy = field<const void*>(current.block, abi::PlayerEnvironment_blockLegacy);
        if (curLegacy != nullptr && !building::isProjectionAir(blockName(curLegacy))) continue;

        const building::ChunkedBlueprint::PaletteEntry& mat = palette[cand.paletteIdx];
        if (mat.shape.kind == building::ShapeKind::Boxes &&
            ProjectionPrinter::intersectsPlayerAabb(cand.worldPos, playerFeet)) {
            sawWaitingSupport = true;
            continue;
        }
        const std::optional<ProjectionPrinter::SupportPlacement> support =
            ProjectionPrinter::chooseSupport(cand.worldPos, eyePos, validSupport);
        if (!support) {
            sawWaitingSupport = true;
            continue;
        }

        const building::MaterialRequirement req = building::projectionMaterialKey(mat.bedrockId, mat.bedrockAux);
        std::optional<uint8_t> hotbarSlot;
        if (invSlots[selectedSlot].count > 0 && invSlots[selectedSlot].key == req.key && invSlots[selectedSlot].networkId > 0) {
            hotbarSlot = selectedSlot;
        } else {
            for (uint8_t s = 0; s < 9; ++s) {
                if (invSlots[s].count > 0 && invSlots[s].key == req.key && invSlots[s].networkId > 0) {
                    hotbarSlot = s;
                    break;
                }
            }
        }
        if (hotbarSlot) {
            if (*hotbarSlot != selectedSlot) {
                if (!startup.inventoryTransactions.acquire(scope, printerOwner)) return;
                const Transactions::Select select{*hotbarSlot, startup.hotbarSelection.userSequence()};
                const Transactions::EnqueueResult adm = startup.inventoryTransactions.enqueue(
                    scope, printerOwner, select, now + queueLimit);
                if (adm.admission == Transactions::Admission::Queued) {
                    std::lock_guard lock(mutex);
                    printer.pending = PrinterPending{*adm.ticket, worldRev, false, *hotbarSlot};
                    printer.state = ProjectionPrinter::State::Running;
                    printer.statusText = "切换快捷栏准备放置…";
                    printer.missingKey.clear();
                }
                return;
            }
            if (!startup.inventoryPort.native.hasSender()) return;
            PlayerActions::Request placeReq{worldRev, PlayerActions::Kind::Place};
            placeReq.targeting = PlayerActions::Targeting::ExplicitBlock;
            placeReq.block = PlayerActions::Block{support->supportPos[0], support->supportPos[1], support->supportPos[2], support->face};
            placeReq.click = support->click;
            placeReq.held = PlayerActions::Request::HeldStack{selectedSlot, invSlots[selectedSlot].networkId};
            const PlayerActions::Result placed = startup.nativeBlockUse.place(player, client, placeReq,
                [&] { return startup.visibleWorld && startup.authentication.authorized() && startup.worlds.revision() == worldRev; });
            std::lock_guard lock(mutex);
            if (printer.cellCooldowns.size() > 128) {
                std::erase_if(printer.cellCooldowns, [&](const auto& kv) { return now >= kv.second; });
            }
            printer.cellCooldowns[cand.cellKey] = now + attemptCooldown;
            printer.nextStep = now + ProjectionPrinter::stepInterval(style.printerRate);
            printer.missingKey.clear();
            if (placed.state == PlayerActions::State::Submitted) {
                printer.state = ProjectionPrinter::State::Running;
                printer.statusText = "正在自动放置合法方块";
            } else {
                printer.state = ProjectionPrinter::State::Idle;
                printer.statusText = placed.reason ? std::string("等待确认：") + placed.reason : "等待下一次放置";
            }
            startup.inventoryTransactions.release(printerOwner);
            return;
        }

        if (style.printerPullFromBackpack) {
            std::optional<uint16_t> backpackSlot;
            for (uint16_t s = 9; s < 36; ++s) {
                if (invSlots[s].count > 0 && invSlots[s].key == req.key && invSlots[s].networkId > 0 &&
                    !fenced.contains(invSlots[s].networkId)) {
                    backpackSlot = s;
                    break;
                }
            }
            if (backpackSlot) {
                const std::optional<uint8_t> dst = chooseTransferDestination(invSlots, selectedSlot);
                if (dst && startup.inventoryTransactions.acquire(scope, printerOwner)) {
                    const SlotItem& src = invSlots[*backpackSlot];
                    const SlotItem& to = invSlots[*dst];
                    const Transactions::Transfer::Kind kind = to.count > 0
                        ? Transactions::Transfer::Kind::Swap : Transactions::Transfer::Kind::WholeMove;
                    const Transactions::Transfer move{kind,
                        {{Transactions::Position::playerInventory, *backpackSlot}, src.networkId, src.count},
                        {{Transactions::Position::playerInventory, *dst}, to.networkId, to.count},
                        to.count > 0 ? uint16_t{0} : src.count};
                    const Transactions::EnqueueResult adm = startup.inventoryTransactions.enqueue(
                        scope, printerOwner, move, now + queueLimit);
                    if (adm.admission == Transactions::Admission::Queued) {
                        std::lock_guard lock(mutex);
                        printer.pending = PrinterPending{*adm.ticket, worldRev, true, *dst};
                        printer.state = ProjectionPrinter::State::Running;
                        printer.statusText = "正在从背包提取材料…";
                        printer.missingKey.clear();
                    }
                    return;
                }
            }
        }
        if (missingKey.empty()) {
            missingKey = req.key;
            missingBedrockId = mat.bedrockId;
            missingAux = mat.bedrockAux;
        }
    }

    std::lock_guard lock(mutex);
    if (printer.counters.total > 0 && printer.counters.placed >= printer.counters.total) {
        printer.state = ProjectionPrinter::State::Complete;
        printer.statusText = "当前显示范围内的可打印方块已完成";
        printer.missingKey.clear();
    } else if (!missingKey.empty()) {
        printer.state = ProjectionPrinter::State::WaitingMaterial;
        printer.missingKey = missingKey;
        printer.missingBedrockId = missingBedrockId;
        printer.missingAux = missingAux;
    } else if (sawWaitingSupport) {
        printer.state = ProjectionPrinter::State::WaitingSupport;
        printer.statusText = "附近目标缺少可点击支撑面或与玩家重叠";
        printer.missingKey.clear();
    } else {
        printer.state = ProjectionPrinter::State::Idle;
        printer.statusText = "靠近未放置的投影方块后将自动打印";
        printer.missingKey.clear();
    }
    printer.nextStep = now + std::chrono::milliseconds{150};
    startup.inventoryTransactions.release(printerOwner);
}

}
