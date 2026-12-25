#include "ChestPagerFeature.h"
#include "Startup.h"
#include "generated/Layout.h"
#include <cassert>
#include <charconv>

namespace infinite::game {
bool ChestPagerFeature::ready(const Startup& startup) {
    return startup.updateError.empty() && startup.clients.ready() && startup.worlds.ready() &&
        startup.inventoryReader.inspectionReady() && startup.inventoryPort.containers.ready() &&
        startup.inventoryPort.native.ready() && startup.containerScenes.ready() && startup.blockEntities.ready() &&
        startup.playerEnvironment.ready(PlayerEnvironment::Kind::Spatial) &&
        startup.playerEnvironment.ready(PlayerEnvironment::Kind::Blocks) &&
        startup.playerEnvironment.ready(PlayerEnvironment::Kind::Identifiers) &&
        startup.playerActionPort.ready(PlayerActions::Kind::Place) && startup.playerObservation.ready(PlayerObservation::Kind::Hud);
}

void ChestPagerFeature::toggle(Startup& startup) {
    std::lock_guard lock(mutex);
    if (!enabled && !ready(startup)) throw Error("feature_unavailable", "分页箱子需要原生容器模型和库存事务");
    enabled = !enabled;
    if (!enabled) { stop(startup.inventoryTransactions); cleanup = true; }
}

void ChestPagerFeature::reset(Startup& startup, FeatureReset reason) {
    std::lock_guard lock(mutex);
    stop(startup.inventoryTransactions);
    startup.nativeUiItems.hidePager();
    cleanup = true;
    ++revision;
    if (reason == FeatureReset::Session) enabled = false;
}

void ChestPagerFeature::sample(Startup& startup, void* player, uint64_t currentWorld, uint64_t connection) {
    const std::optional<InventoryTransactionPort::Container> current = startup.inventoryPort.container(currentWorld);
    if (!current || container != current) return;
    chest::Slots nextContents, nextBackpack;
    std::vector<NativeUiItemRenderer::Icon> nextChestIcons, nextBackpackIcons;
    const bool captureIcons = startup.nativeUiItems.ready();
    const bool visited = startup.inventoryPort.visitContainer(player, currentWorld, *current,
        [&](const ContainerReader::Borrowed& model) {
            if (captureIcons) {
                nextChestIcons.reserve(model.capacity);
                nextBackpackIcons.reserve(Transactions::Position::playerSlots);
            }
            for (uint16_t index = 0; index < model.capacity; ++index) {
                const void* stack = model.slot(index);
                nextContents.push_back(startup.inventoryReader.chestStock(stack, index));
                if (captureIcons) nextChestIcons.push_back(startup.nativeUiItems.cloneStack(stack));
            }
            void* component = startup.inventoryReader.inventoryComponent(player);
            void* inventory = field<void*>(component, abi::InventoryRead_containerOffset);
            for (uint16_t index = 0; index < Transactions::Position::playerSlots; ++index) {
                const void* stack = startup.inventoryReader.slot(inventory, index);
                nextBackpack.push_back(startup.inventoryReader.chestStock(stack, index));
                if (captureIcons) nextBackpackIcons.push_back(startup.nativeUiItems.cloneStack(stack));
            }
        });
    if (!visited) {
        stop(startup.inventoryTransactions);
        contents.clear();
        backpack.clear();
        error = "container_model_unavailable";
        pages[active].state = "failed";
        cleanup = true;
        return;
    }
    scope = Transactions::Session{currentWorld, connection};
    if (contents != nextContents || backpack != nextBackpack) ++revision;
    contents = std::move(nextContents);
    backpack = std::move(nextBackpack);
    assert(active >= 0);
    if (captureIcons) startup.nativeUiItems.updatePagerPage(session, active, nextChestIcons, nextBackpackIcons);
    pages[active].slots = contents;
    const bool firstRead = pages[active].state != "ready";
    pages[active].state = "ready";
    if (firstRead) event("pageReady");
    retain();
}

void ChestPagerFeature::tick(Startup& startup, void* game) {
    std::lock_guard lock(mutex);
    collect(startup.inventoryTransactions);
    if (!enabled && session == 0 && !cleanup) return;
    if (cleanup && pending && world == startup.worlds.revision()) return;
    if (cleanup) {
        if (finishVisit(startup)) retire(startup);
        return;
    }
    if (!enabled || !ready(startup) || !startup.visibleWorld || !startup.authentication.authorized()) {
        stop(startup.inventoryTransactions);
        cleanup = true;
        if (pending && world == startup.worlds.revision()) return;
        if (finishVisit(startup)) retire(startup);
        return;
    }
    const uint64_t currentWorld = startup.worlds.revision();
    const std::optional<uint64_t> connection = startup.worlds.connectionGeneration(currentWorld);
    if (!connection) return;
    void* client = startup.clients.primary(game);
    if (!client) return;
    void* player = startup.clients.player(client);
    if (!player) return;
    if (world != currentWorld) { retire(startup); world = currentWorld; }
    const std::optional<InventoryTransactionPort::Container> current = startup.inventoryPort.container(currentWorld);
    if (session == 0) {
        if (pending) return;
        if (current) adopt(startup, player, client, *current);
        return;
    }
    discover(startup, player, client);
    int target = requested;
    if (!moves.empty()) {
        target = moves.front().source.page;
        if (target == -1) target = moves.front().destination.page;
        if (target == -1) target = active;
    }
    if (preloading || (intent && intent->all)) {
        for (size_t index = 0; index < pages.size(); ++index) {
            if (pages[index].state == "unread") { target = static_cast<int>(index); break; }
        }
    }
    if (pending || phase == Visit::Opening || pages[active].state == "loading") target = active;
    if (target < 0) target = active;
    if (!visit(startup, player, client, target)) return;
    try { sample(startup, player, currentWorld, *connection); }
    catch (const Error& failure) {
        if (failure.code != "inventory_unavailable" && failure.code != "inventory_wire" &&
            failure.code != "container_stack_unavailable") throw;
        stop(startup.inventoryTransactions);
        contents.clear();
        backpack.clear();
        error = failure.code;
        pages[active].state = "failed";
        cleanup = true;
        return;
    }
    if (contents.empty() || backpack.empty()) return;
    plan();
    publish();
    if (!moves.empty() && (moves.front().source.page == -1 || moves.front().source.page == active) &&
        (moves.front().destination.page == -1 || moves.front().destination.page == active)) advance(startup.inventoryTransactions);
}

Feature ChestPagerFeature::descriptor() {
    Feature feature{"chestPager", "分页箱子", "容器",
        {{"status", ControlAccess::Authorized, [](const FeatureCall& call) {
              return call.game.chestPager.query(ready(call.game), call.name, call.args);
          }}}, {}};
    for (std::string_view name : {"pages", "page", "window", "inventory", "moveStatus"})
        feature.actions.push_back({name, ControlAccess::Authorized, [](const FeatureCall& call) {
            return call.game.chestPager.query(ready(call.game), call.name, call.args);
        }});
    for (std::string_view name : {"move", "sort", "fetch", "take", "put", "cancel", "select", "preload"})
        feature.actions.push_back({name, ControlAccess::Authorized, [](const FeatureCall& call) {
            return call.game.chestPager.command(call.game.inventoryTransactions, call.name, *call.args);
        }});
    feature.actions.push_back({"close", ControlAccess::Public, [](const FeatureCall& call) {
        return call.game.chestPager.command(call.game.inventoryTransactions, call.name, *call.args);
    }});
    feature.actions.push_back({"search", ControlAccess::Authorized, [](const FeatureCall& call) {
        return call.game.chestPager.search(*call.args, *call.loadNames());
    }});
    feature.actions.push_back({"toggle", ControlAccess::Authorized, [](const FeatureCall& call) {
        call.game.chestPager.toggle(call.game);
        return call.game.chestPager.query(ready(call.game), "status", nullptr);
    }});
    feature.actions.push_back({"presentIcons", ControlAccess::Public, [](const FeatureCall& call) {
        const cJSON* backdrop = cJSON_GetObjectItemCaseSensitive(call.args, "backdrop");
        if (cJSON_IsNumber(backdrop))
            call.game.nativeUiItems.setBackdropColor(static_cast<uint32_t>(backdrop->valuedouble));
        const std::string sessionText = optionalString(call.args, "session");
        const cJSON* slots = cJSON_GetObjectItemCaseSensitive(call.args, "slots");
        uint64_t sessionId = 0;
        if (!sessionText.empty()) {
            const char* end = sessionText.data() + sessionText.size();
            const std::from_chars_result parsed = std::from_chars(sessionText.data(), end, sessionId);
            if (parsed.ec != std::errc{} || parsed.ptr != end) sessionId = 0;
        }
        NativeUiItemRenderer::PagerMask mask{};
        if (sessionId == 0 || !cJSON_IsArray(slots) || cJSON_GetArraySize(slots) == 0) {
            call.game.nativeUiItems.hidePager();
        } else {
            const int pageIndex = static_cast<int>(integerField(call.args, "page"));
            NativeUiItemRenderer::PagerBounds bounds{};
            for (const cJSON* row = slots->child; row; row = row->next) {
                if (!cJSON_IsArray(row) || cJSON_GetArraySize(row) != 5) continue;
                const int code = cJSON_GetArrayItem(row, 0)->valueint;
                if (code < 0 || static_cast<size_t>(code) >= bounds.size()) continue;
                bounds[static_cast<size_t>(code)] = {
                    static_cast<float>(cJSON_GetArrayItem(row, 1)->valuedouble),
                    static_cast<float>(cJSON_GetArrayItem(row, 2)->valuedouble),
                    static_cast<float>(cJSON_GetArrayItem(row, 3)->valuedouble),
                    static_cast<float>(cJSON_GetArrayItem(row, 4)->valuedouble),
                };
            }
            mask = call.game.nativeUiItems.presentPager(sessionId, pageIndex, bounds);
        }
        Json response = object();
        cJSON* out = cJSON_AddArrayToObject(response.get(), "mask");
        for (uint32_t word : mask) cJSON_AddItemToArray(out, cJSON_CreateNumber(static_cast<double>(word)));
        return response;
    }});
    feature.reset = [](Startup& startup, FeatureReset reason) { startup.chestPager.reset(startup, reason); };
    feature.tick = [](Startup& startup, void* game) { startup.chestPager.tick(startup, game); };
    feature.scriptToggle = "toggleChestPager";
    feature.actions.push_back({"script", ControlAccess::Script, [](const FeatureCall& call) {
        return call.game.chestPager.script(call.game, *call.args);
    }, false, true});
    feature.actions.push_back({"retire", ControlAccess::Public, [](const FeatureCall& call) {
        return call.game.chestPager.retireOwner(call.game, *call.args);
    }, false, true});
    feature.eventType = "chestPager";
    feature.events = [](Startup& startup, const cJSON& args) { return startup.chestPager.events(startup, args); };
    return feature;
}

}
