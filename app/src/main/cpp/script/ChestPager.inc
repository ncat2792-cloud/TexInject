R"JS(
    const chestCall = request => invoke("$chestPager", JSON.stringify(request));
    function chestMove(command, page, from, to, count, area) {
        if (!page?.ready || !Array.isArray(page.slots) || !Array.isArray(page.playerSlots))
            throw TypeError("expected a synchronized chest page");
        const sourceLimit = command === "put" || area === "inventory" ? 35 : page.capacity - 1;
        const destinationLimit = command === "put" || area === "chest" ? page.capacity - 1 : 35;
        const source = integer(from, 0, sourceLimit);
        const destination = integer(to, 0, destinationLimit);
        if (command === "move" && source === destination)
            throw RangeError("source and destination are the same slot");
        return chestCall({command, session: inventoryReceipt(page.session), revision: inventoryReceipt(page.revision),
            page: integer(page.index, 0, 2147483647), from: source, to: destination,
            count: integer(count, 1, 255), area});
    }
    const chestPager = Object.freeze({
        status: () => JSON.parse(api.readChestPagerStatus()),
        pages: () => JSON.parse(api.listChestPagerPages()),
        window: (first, session) => JSON.parse(api.readChestPagerWindow(integer(first, 0, 2147483647), inventoryReceipt(session))),
        inventory: session => JSON.parse(api.readChestPagerInventory(inventoryReceipt(session))),
        page: (index, session) => JSON.parse(api.readChestPagerPage(integer(index, 0, 2147483647), inventoryReceipt(session))),
        take: (page, from, to, count) => chestMove("take", page, from, to, count),
        put: (page, from, to, count) => chestMove("put", page, from, to, count),
        moveInChest: (page, from, to, count) => chestMove("move", page, from, to, count, "chest"),
        moveInInventory: (page, from, to, count) => chestMove("move", page, from, to, count, "inventory"),
        moveStatus: ticket => chestCall({command: "moveStatus", ticket: inventoryReceipt(ticket)}),
        cancelMove: ticket => chestCall({command: "cancel", ticket: inventoryReceipt(ticket)})
    });
)JS"
