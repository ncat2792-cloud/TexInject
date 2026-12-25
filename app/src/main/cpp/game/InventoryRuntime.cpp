#include "Startup.h"
#include "script/Scripts.h"

namespace infinite::game {

void Startup::prepareInventory(Signatures& signatures) {
    worlds.takeSyntheticPacket = [this](uint64_t revision, const void* connection, std::string& out) {
        return this->authentication.authorized() && inventoryPort.takeSyntheticPacket(revision, connection, out);
    };
    inventoryPort.native.packetObserver = [this](const void* packet) {
        playerRenderNative.observeOutgoingPacket(*this, packet);
    };
    miningObservation.intercept = [this](void* game, void* mode, const MiningObservation::Position& position, uint8_t face) {
        return autoFarmer.intercept(*this, game, mode, position, face);
    };
    hotbarSelection.selected = [this](uint64_t world, uint8_t from, uint8_t to, bool manual) {
        inventorySelection.hotbarSelected(world, from, to, manual);
    };
    try { inventoryReader.install(signatures); inventoryError.clear(); }
    catch (const Error& error) { inventoryError = error.what(); }
    try { inventoryReader.installInspection(signatures); inventoryInspectionError.clear(); }
    catch (const Error& error) { inventoryInspectionError = error.what(); }
    try { inventorySelection.install(signatures, hooks); inventorySelectionError.clear(); }
    catch (const Error& error) { inventorySelectionError = error.what(); }
    try { inventoryPort.native.install(signatures, hooks); inventoryRequestError.clear(); }
    catch (const Error& error) { inventoryRequestError = error.what(); }
    try { inventoryPort.containers.install(signatures); containerReadError.clear(); }
    catch (const Error& error) { containerReadError = error.what(); }
    try { containerScenes.install(signatures, hooks); containerSceneError.clear(); }
    catch (const Error& error) { containerSceneError = error.what(); }
    try { hotbarSelection.install(signatures, hooks); hotbarSelectionError.clear(); }
    catch (const Error& error) { hotbarSelectionError = error.what(); }
    try { inventoryReader.installMining(signatures); inventoryMiningError.clear(); }
    catch (const Error& error) { inventoryMiningError = error.what(); }
    try { miningObservation.install(signatures, hooks); miningObservationError.clear(); }
    catch (const Error& error) { miningObservationError = error.what(); }
    try { nativeBlockUse.install(signatures); blockUseError.clear(); }
    catch (const Error& error) { blockUseError = error.what(); }
    try { playerEnvironment.installBreeding(signatures); breedingError.clear(); }
    catch (const Error& error) { breedingError = error.what(); }
    try { nativeUiItems.install(signatures, hooks); nativeUiItemsError.clear(); }
    catch (const Error& error) { nativeUiItemsError = error.what(); }
    try { freeCamNative.install(signatures); } catch (const Error&) {}
    try { dynamicLightNative.install(signatures); } catch (const Error&) {}
    try { playerRenderNative.install(signatures); } catch (const Error&) {}
}

void Startup::beginInventoryFrame(void* game) {
    inventoryPort.native.beginFrame();
    const uint64_t world = worlds.revision();
    miningObservation.beginFrame(world);
    const std::shared_ptr<script::Scripts> owner = scripts.lock();
    const bool watch = owner && owner->watchingHotbar();
    hotbarSelection.beginFrame(world, [this, game, world] {
        if (!visibleWorld || !authentication.authorized() || worlds.revision() != world ||
            !inventoryPort.selectionAllowed(world) || !clients.ready()) return false;
        void* client = clients.primary(game);
        return client && playerObservation.ready(PlayerObservation::Kind::Hud) && playerObservation.controlAllowed(client);
    }, inventoryTransactions, watch);
}

void Startup::endInventoryFrame(void* game) {
    miningObservation.endFrame();
    const uint64_t currentIcons = reload.iconRevision();
    if (observedIconRevision != currentIcons) {
        observedIconRevision = currentIcons;
        nativeUiItems.invalidate();
    }
    nativeUiItems.collectOnTick();
    inventoryPort.observe(game, [this] { return visibleWorld && authentication.authorized(); });
    const uint64_t world = worlds.revision();
    std::function<uint8_t()> selected;
    if (clients.ready() && inventoryReader.ready() && visibleWorld && authentication.authorized()) {
        void* client = clients.primary(game);
        void* player = nullptr;
        if (client && playerObservation.ready(PlayerObservation::Kind::Hud) &&
            playerObservation.controlAllowed(client)) player = clients.player(client);
        if (player) selected = [this, player] { return inventoryReader.selectedHotbar(player); };
    }
    hotbarSelection.endFrame(world, selected, inventoryTransactions);
}

Json Startup::inventoryStatus() const {
    Json inventory = object();
    cJSON_AddBoolToObject(inventory.get(), "installed", inventoryReader.ready());
    setString(inventory.get(), "reason", inventoryError);
    cJSON_AddBoolToObject(inventory.get(), "inspection", inventoryReader.inspectionReady());
    setString(inventory.get(), "inspectionReason", inventoryInspectionError);
    cJSON_AddBoolToObject(inventory.get(), "selection", inventorySelection.ready());
    setString(inventory.get(), "selectionReason", inventorySelectionError);
    cJSON_AddBoolToObject(inventory.get(), "request", inventoryPort.native.ready());
    setString(inventory.get(), "requestReason", inventoryRequestError);
    cJSON_AddBoolToObject(inventory.get(), "containerRead", inventoryPort.containers.ready());
    setString(inventory.get(), "containerReadReason", containerReadError);
    cJSON_AddBoolToObject(inventory.get(), "containerScenes", containerScenes.ready());
    setString(inventory.get(), "containerSceneReason", containerSceneError);
    cJSON_AddBoolToObject(inventory.get(), "hotbarWrite", hotbarSelection.ready());
    setString(inventory.get(), "hotbarWriteReason", hotbarSelectionError);
    setString(inventory.get(), "serverError", inventorySelection.serverError());
    cJSON_AddBoolToObject(inventory.get(), "mining", inventoryReader.miningReady());
    setString(inventory.get(), "miningReason", inventoryMiningError);
    cJSON_AddBoolToObject(inventory.get(), "miningObservation", miningObservation.ready());
    setString(inventory.get(), "miningObservationReason", miningObservationError);
    cJSON_AddBoolToObject(inventory.get(), "blockUse", nativeBlockUse.ready());
    setString(inventory.get(), "blockUseReason", blockUseError);
    cJSON_AddBoolToObject(inventory.get(), "breeding", playerEnvironment.breedingReady());
    setString(inventory.get(), "breedingReason", breedingError);
    cJSON_AddBoolToObject(inventory.get(), "nativeUiItems", nativeUiItems.ready());
    setString(inventory.get(), "nativeUiItemsReason", nativeUiItemsError);
    return inventory;
}

}
