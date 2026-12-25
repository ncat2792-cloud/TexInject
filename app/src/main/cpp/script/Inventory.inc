R"JS(
    function inspectInventory(snapshot) {
        if (snapshot?.ready === false)
            throw Error(typeof snapshot.error === "string" && snapshot.error ? snapshot.error : "inventory_unavailable");
        if (snapshot?.ready !== true) throw TypeError("invalid inventory snapshot");
        const {worldId, dimension, generation, selectedSlot, items} = snapshot;
        const inRange = (value, low, high) => Number.isInteger(value) && value >= low && value <= high;
        const validId = value => typeof value === "string" && value.length <= 256 && /^[a-z0-9_.-]+:[a-z0-9_./-]+$/.test(value);
        if (typeof worldId !== "string" || !worldId || worldId === "unknown" ||
            !inRange(dimension, -2147483648, 2147483647) || !inRange(generation, 1, Number.MAX_SAFE_INTEGER) ||
            !inRange(selectedSlot, 0, 8) || !Array.isArray(items) || items.length > 36)
            throw TypeError("invalid inventory snapshot");
        const slots = new Array(36).fill(null);
        for (const row of items) {
            if (!row || typeof row !== "object" || Array.isArray(row) || !inRange(row.slot, 0, 35) || !validId(row.id) ||
                !inRange(row.aux, 0, 65535) || !inRange(row.count, 1, 255)) throw TypeError("invalid inventory stack");
            if (slots[row.slot] !== null) throw TypeError("duplicate inventory slot");
            const copy = {slot: row.slot, id: row.id, aux: row.aux, count: row.count};
            for (const key of ["numericId", "networkId"]) {
                if (row[key] === undefined) continue;
                if (!inRange(row[key], -2147483648, 2147483647))
                    throw TypeError(key === "numericId" ? "invalid inventory numeric ID" : "invalid inventory network ID");
                copy[key] = row[key];
            }
            if (row.damage !== undefined || row.maxDamage !== undefined) {
                if (!inRange(row.maxDamage, -2147483648, 2147483647) || !inRange(row.damage, 0, row.maxDamage))
                    throw TypeError("invalid inventory durability");
                copy.damage = row.damage;
                copy.maxDamage = row.maxDamage;
            }
            slots[row.slot] = Object.freeze(copy);
        }
        const bounds = area => {
            if (area === "all") return [0, 36];
            if (area === "hotbar") return [0, 9];
            if (area === "main") return [9, 36];
            throw RangeError("inventory area must be all, hotbar or main");
        };
        const batch = (input, limit) => {
            if (!Array.isArray(input)) throw TypeError("expected an inventory query array");
            if (input.length > limit) throw RangeError("inventory query limit is " + limit);
        };
        return Object.freeze({
            worldId, dimension, generation, selectedSlot,
            slots(indices) {
                batch(indices, 36);
                return Array.from(indices, index => {
                    if (!inRange(index, 0, 35)) throw RangeError("inventory slot must be 0..35");
                    return slots[index];
                });
            },
            query(selectors, area = "all") {
                batch(selectors, 64);
                const [start, end] = bounds(area);
                return Array.from(selectors, input => {
                    const selector = typeof input === "string" ? {id: input} : input;
                    if (!selector || typeof selector !== "object" || Array.isArray(selector)) throw TypeError("invalid item selector");
                    let {id, aux = -1} = selector;
                    if (typeof id !== "string" || !id.length || id.length > 256) throw TypeError("invalid item identifier");
                    if (!id.includes(":")) id = "minecraft:" + id;
                    if (!validId(id)) throw TypeError("invalid item identifier");
                    if (!inRange(aux, -1, 65535)) throw RangeError("item aux must be -1 or 0..65535");
                    const found = [];
                    let count = 0;
                    for (let index = start; index < end; ++index) {
                        const row = slots[index];
                        if (row && row.id === id && (aux === -1 || row.aux === aux)) {
                            found.push(index);
                            count += row.count;
                        }
                    }
                    return {id, aux, count, slots: found};
                });
            },
            stats(area = "all") {
                const [start, end] = bounds(area);
                let usedSlots = 0, itemCount = 0;
                for (let index = start; index < end; ++index) {
                    if (slots[index]) { ++usedSlots; itemCount += slots[index].count; }
                }
                return {slotCount: end - start, usedSlots, emptySlots: end - start - usedSlots, itemCount};
            },
            emptySlots(area = "all") {
                const [start, end] = bounds(area);
                const empty = [];
                for (let index = start; index < end; ++index) if (slots[index] === null) empty.push(index);
                return empty;
            }
        });
    }
    function equipmentGroup(region) {
        if (region === "armor") return 1;
        if (region === "offhand") return 2;
        if (region === "all") return 3;
        throw RangeError("equipment region must be armor, offhand or all");
    }
    async function equipmentQuery(start) {
        const result = await query(start);
        if (result.ready && result.sample.error)
            return {ready: false, error: result.sample.error, worldRevision: result.worldRevision};
        return result;
    }
    function watchEquipment(region, callback, interval = 500) {
        const group = equipmentGroup(region);
        if (typeof callback !== "function") throw TypeError("expected equipment callback");
        integer(interval, 250, 60000);
        let active = true, timer, previous, identity, lastError;
        async function sample() {
            let next;
            try { next = await equipmentQuery(() => active ? api.requestEquipment(group) : ""); }
            catch (error) { next = {ready: false, error: String(error.message || error)}; }
            if (!active) return;
            if (!next.ready) {
                previous = undefined;
                identity = undefined;
                const changed = lastError !== next.error;
                lastError = next.error;
                if (changed) callback({type: "unavailable", error: next.error});
            } else {
                lastError = undefined;
                const {worldId, dimension, generation, worldRevision} = next;
                const initial = !identity || identity.worldId !== worldId || identity.dimension !== dimension ||
                    identity.generation !== generation || identity.worldRevision !== worldRevision;
                const before = initial ? undefined : previous;
                const current = {armor: next.sample.armor?.map(row => JSON.stringify(row)),
                    offhand: JSON.stringify(next.sample.offhand)};
                const armor = [];
                for (let index = 0; index < 4; ++index)
                    if (before?.armor?.[index] !== current.armor?.[index]) armor.push(index);
                const offhand = before?.offhand !== current.offhand;
                previous = current;
                identity = {worldId, dimension, generation, worldRevision};
                if (initial || armor.length || offhand)
                    callback({type: initial ? "initial" : "changed", equipment: next, changed: {armor, offhand}});
            }
            if (active) timer = setTimeout(sample, interval);
        }
        timer = setTimeout(sample, 10);
        return () => { active = false; clearTimeout(timer); };
    }
    const inventory = {...inventoryWrites, snapshot: () => JSON.parse(api.readScriptInventory()), inspect: inspectInventory,
        equipment(region = "all") {
            const group = equipmentGroup(region);
            return equipmentQuery(() => api.requestEquipment(group));
        },
        inspectEquipment(region, slot) {
            if (region === "armor") {
                integer(slot, 0, 3);
                return equipmentQuery(() => api.requestEquipmentInspection(1, slot));
            }
            if (region === "offhand" && slot === undefined)
                return equipmentQuery(() => api.requestEquipmentInspection(2, 1));
            throw TypeError("expected armor slot or offhand");
        },
        enchantments(slot) {
            integer(slot, 0, 35);
            return equipmentQuery(() => api.requestInventoryEnchantments(slot));
        },
        rarity(slot) {
            integer(slot, 0, 35);
            return equipmentQuery(() => api.requestInventoryRarity(slot));
        },
        customName(slot) {
            integer(slot, 0, 35);
            return equipmentQuery(() => api.requestInventoryCustomName(slot));
        },
        useProperties(slot) {
            integer(slot, 0, 35);
            return equipmentQuery(() => api.requestInventoryUseProperties(slot));
        },
        stackInfo(first, second = null) {
            integer(first, 0, 35);
            if (second !== null) {
                integer(second, 0, 35);
                if (first === second) throw RangeError("stack inspection requires distinct slots");
            }
            return equipmentQuery(() => api.requestInventoryStackInfo(first, second ?? -1));
        },
        blockMapping(slot) {
            integer(slot, 0, 35);
            return equipmentQuery(() => api.requestInventoryBlockMapping(slot));
        },
        blockRestrictions(slot) {
            integer(slot, 0, 35);
            return equipmentQuery(() => api.requestInventoryBlockRestrictions(slot));
        },
        shulkerContents(slot) {
            integer(slot, 0, 35);
            return equipmentQuery(() => api.requestInventoryShulkerContents(slot));
        },
        crossbowCharge(slot) {
            integer(slot, 0, 35);
            return equipmentQuery(() => api.requestInventoryCrossbowCharge(slot));
        },
        watchEquipment};
    function watchInventory(callback, interval = 500) {
        if (typeof callback !== "function") throw TypeError("expected callback");
        integer(interval, 250, 60000);
        let active = true, timer, previous, identity, selected;
        async function sample() {
            const next = await Game.inventory();
            if (!active) return;
            if (!next.ready) {
                previous = undefined;
                identity = undefined;
                callback({type: "unavailable", error: next.error});
            } else {
                const json = JSON.stringify(next);
                const initial = !identity || identity.worldId !== next.worldId ||
                    identity.dimension !== next.dimension || identity.generation !== next.generation;
                const before = previous, wasSelected = selected;
                identity = {worldId: next.worldId, dimension: next.dimension, generation: next.generation};
                previous = json;
                selected = next.selectedSlot;
                if (initial) callback({type: "initial", inventory: next});
                else if (before !== json) {
                    const delta = JSON.parse(api.diffInventory(before, json));
                    if (wasSelected !== selected || delta.changes?.length) callback({type: "changed", delta, inventory: next});
                }
            }
            if (active) timer = setTimeout(sample, interval);
        }
        timer = setTimeout(sample, 10);
        return () => { active = false; clearTimeout(timer); };
    }
)JS"
