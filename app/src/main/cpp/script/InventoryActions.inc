R"JS(
    function inventoryReceipt(value) {
        if (typeof value !== "string" || !/^[1-9][0-9]*$/.test(value) || BigInt(value) > 18446744073709551615n)
            throw TypeError("invalid receipt");
        return value;
    }
    function inventoryRows(snapshot, source, destination) {
        if (!snapshot?.ready || !Array.isArray(snapshot.items) || snapshot.items.length > 36)
            throw Error("inventory_snapshot_required");
        const from = snapshot.items.find(row => row.slot === source);
        const to = snapshot.items.find(row => row.slot === destination);
        const identified = row => row && Number.isInteger(row.networkId) && row.networkId > 0 &&
            row.networkId <= 2147483647 && Number.isInteger(row.count) && row.count > 0 && row.count <= 255;
        if (!identified(from)) throw Error("source_identity_unavailable");
        if (to && !identified(to)) throw Error("destination_identity_unavailable");
        return {from, to};
    }
    const inventoryWrite = request => invoke("$inventoryWrite", JSON.stringify(request));
    function inventoryTransfer(operation, snapshot, source, destination, quantity) {
        const {from, to} = inventoryRows(snapshot, source, destination);
        const revision = inventoryReceipt(snapshot.worldRevision);
        if (source === destination) return {state: "failed", error: "same_slot"};
        if (operation === "move" && quantity !== from.count) return {state: "failed", error: "whole_stack_required"};
        if (operation !== "transfer" && (source < 9 || destination > 8))
            return {state: "failed", error: "unsupported_slot_range"};
        if (operation !== "transfer" && snapshot.selectedSlot === destination)
            return {state: "failed", error: "destination_selected"};
        if (operation === "move" && to) return {state: "failed", error: "destination_occupied"};
        if (operation === "swap" && !to) return {state: "failed", error: "destination_empty"};
        if (operation !== "swap" && quantity > from.count) return {state: "failed", error: "source_insufficient"};
        return inventoryWrite({command: "submit", operation, worldRevision: revision,
            source: {slot: source, networkId: from.networkId, count: from.count},
            destination: {slot: destination, networkId: to?.networkId ?? 0, count: to?.count ?? 0}, quantity});
    }
    const inventoryWrites = {
        selectHotbar(snapshot, slot) {
            integer(slot, 0, 8);
            if (!snapshot?.ready) throw Error("inventory_snapshot_required");
            return inventoryWrite({command: "select", worldRevision: inventoryReceipt(snapshot.worldRevision), slot});
        },
        selectHotbarStatus: ticket => inventoryWrite({command: "selectionState", ticket: inventoryReceipt(ticket)}),
        cancelHotbarSelection: ticket => inventoryWrite({command: "selectionCancel", ticket: inventoryReceipt(ticket)}),
        move(snapshot, source, destination, count) {
            integer(source, 0, 35);
            integer(destination, 0, 35);
            integer(count, 1, 255);
            return inventoryTransfer("move", snapshot, source, destination, count);
        },
        swap(snapshot, source, destination) {
            integer(source, 0, 35);
            integer(destination, 0, 35);
            return inventoryTransfer("swap", snapshot, source, destination, 0);
        },
        transfer(snapshot, source, destination, quantity) {
            integer(source, 0, 35);
            integer(destination, 0, 35);
            integer(quantity, 1, 255);
            return inventoryTransfer("transfer", snapshot, source, destination, quantity);
        },
        moveStatus: ticket => inventoryWrite({command: "state", ticket: inventoryReceipt(ticket)}),
        cancelMove: ticket => inventoryWrite({command: "cancel", ticket: inventoryReceipt(ticket)}),
        rankTools(target, {includeBackpack = true} = {}) {
            if (!target || typeof target !== "object" || Array.isArray(target))
                throw TypeError("expected block target {x, y, z}");
            if (typeof includeBackpack !== "boolean") throw TypeError("includeBackpack must be boolean");
            const request = {
                x: integer(target.x, -30000000, 30000000),
                y: integer(target.y, -4096, 4096),
                z: integer(target.z, -30000000, 30000000),
                includeBackpack
            };
            if (target.worldRevision !== undefined) request.worldRevision = inventoryReceipt(target.worldRevision);
            return invoke("$rankTools", JSON.stringify(request));
        }
    };
)JS"
