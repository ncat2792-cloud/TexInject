R"JS(
    function cachedSnapshot(read) {
        let value;
        return () => {
            if (value === undefined || __now() - value.sampledAt >= 50) {
                value = JSON.parse(read());
                value.sampledAt = __now();
            }
            return value;
        };
    }
    const environment = cachedSnapshot(() => api.readScriptEnvironment(0, 0, 0));
    const playerInventory = cachedSnapshot(() => api.readScriptInventory());
    const checkedSnapshot = snapshot => {
        if (!snapshot.ready) throw Error(snapshot.error || "world_unavailable");
        return snapshot;
    };
    function boundSnapshot(receipt, snapshot) {
        checkedSnapshot(snapshot);
        if (receipt.worldId !== snapshot.worldId || receipt.dimension !== snapshot.dimension || receipt.generation !== snapshot.generation)
            throw Error("world_changed");
        return snapshot;
    }
    const blockFrom = block => Object.freeze({
        getData: () => block.aux,
        getNamespace: () => block.id.split(":")[0],
        getIdentifier: () => block.id,
        getDescriptionName: () => api.getItemDisplayName(block.id, block.aux) || block.id,
        getBlockLight: () => present(block.blockLight, "block_light"),
        getSkyLight: () => present(block.skyLight, "sky_light"),
        getTemperature: () => present(block.temperature, "temperature"),
        getLegacyId: () => block.legacyId
    });
    function dimension(receipt) {
        return Object.freeze({
            getDimensionId: () => boundSnapshot(receipt, environment()).dimension,
            getBlock(pos) {
                const base = boundSnapshot(receipt, environment()).sample;
                const delta = ["x", "y", "z"].map(axis => integer(pos[axis] - base.feetBlock[axis], -8, 8));
                const sample = delta.every(value => value === 0) ? base :
                    boundSnapshot(receipt, JSON.parse(api.readScriptEnvironment(...delta))).sample;
                if (!sample.block) {
                    if (sample.blockError && !["chunk_unloaded", "block_out_of_world"].includes(sample.blockError))
                        throw Error(sample.blockError);
                    return null;
                }
                const block = sample.block;
                if (block.x !== pos.x || block.y !== pos.y || block.z !== pos.z) throw Error("player_moved");
                return blockFrom(block);
            }
        });
    }
    function level(receipt) {
        const read = () => boundSnapshot(receipt, environment());
        return Object.freeze({
            getDimension(id) {
                const current = read().dimension;
                return id === current || id === ["overworld", "nether", "the_end"][current] ? dimension(receipt) : null;
            },
            getRainLevel: () => present(read().sample.rainLevel, "rain_level"),
            getLightningLevel: () => present(read().sample.lightningLevel, "lightning_level"),
            getTimeOfDay: () => present(read().sample.timeOfDay, "time_of_day"),
            getWorldId: () => read().worldId
        });
    }
    function localPlayer() {
        const receipt = checkedSnapshot(environment());
        const sample = () => boundSnapshot(receipt, environment()).sample;
        const bag = () => boundSnapshot(receipt, playerInventory());
        const stack = (snapshot, slot) => ItemStack.from(snapshot.items.find(row => row.slot === slot));
        const actor = {};
        for (const [method, field] of Object.entries({getUniqueID: "uniqueId", getRuntimeID: "runtimeId", getHealth: "health",
            getMaxHealth: "maxHealth", getHunger: "hunger", getGameType: "gameType", isGliding: "gliding",
            isUsingItem: "usingItem", isSprinting: "sprinting", isSwimming: "swimming", isSleeping: "sleeping"}))
            actor[method] = () => present(sample()[field], field);
        return Object.freeze({
            ...actor,
            getRotation: () => ({...present(sample().rotation, "rotation")}),
            getRotationPrev: () => ({...present(sample().rotationPrev, "rotationPrev")}),
            getStatusFlag(flag) {
                integer(flag, 0, 76);
                const field = {3: "sprinting", 32: "gliding", 56: "swimming", 76: "sleeping"}[flag];
                if (!field) throw RangeError("unsupported_status_flag");
                return present(sample()[field], field);
            },
            getPos: () => { const {x, y, z} = sample(); return {x, y, z}; },
            getAABB: () => { const {lower, upper} = sample().aabb; return {lower: {...lower}, upper: {...upper}}; },
            getSize: () => { const {lower, upper} = sample().aabb; return {x: upper.x - lower.x, y: upper.y - lower.y}; },
            isOnGround: () => sample().onGround,
            isHeadInWater: () => present(sample().headInWater, "water_state"),
            getAirTicks: () => present(sample().airTicks, "air_supply"),
            getDimensionId: () => boundSnapshot(receipt, environment()).dimension,
            getDimension: () => dimension(receipt),
            getWorld: () => level(receipt),
            getInventoryItem: slot => stack(bag(), integer(slot, 0, 35)),
            getCarriedItem: () => { const snapshot = bag(); return stack(snapshot, snapshot.selectedSlot); },
            getArmorItem(slot) {
                integer(slot, 0, 3);
                return ItemStack.from(present(bag().armor, "armor")[slot]);
            },
            getOffhandItem() {
                const snapshot = bag();
                if (!Object.hasOwn(snapshot, "offhand")) throw Error("offhand_unavailable");
                return ItemStack.from(snapshot.offhand);
            },
            getInventorySize: () => { bag(); return 36; },
            getHotBarSize: () => { bag(); return 9; },
            getSelectItemSlot: () => bag().selectedSlot,
            getEmptySlotsCount: () => 36 - bag().items.length,
            getFirstEmptySlot: () => {
                const used = new Set(bag().items.map(row => row.slot));
                for (let slot = 0; slot < 36; ++slot) if (!used.has(slot)) return slot;
                return -1;
            }
        });
    }
    function isInGame() {
        const snapshot = environment();
        if (snapshot.ready) return true;
        if (["world_unavailable", "player_unavailable"].includes(snapshot.error)) return false;
        throw Error(snapshot.error || "game_state_unavailable");
    }
    const watchablePlayerFields = new Set(["x", "y", "z", "feetY", "health", "maxHealth", "hunger",
        "onGround", "sprinting", "swimming", "headInWater", "airTicks", "gliding", "usingItem", "sleeping",
        "gameType", "raining", "thundering", "timeOfDay"]);
    function watchPlayer(fields, callback, interval = 500) {
        if (!Array.isArray(fields) || fields.length === 0 || fields.length > watchablePlayerFields.size ||
            fields.some(field => !watchablePlayerFields.has(field)) || typeof callback !== "function")
            throw TypeError("invalid player subscription");
        integer(interval, 250, 60000);
        const keys = [...new Set(fields)];
        let active = true, timer, previous, identity, lastError;
        function poll() {
            const snapshot = environment();
            if (snapshot.ready) {
                lastError = undefined;
                const values = Object.fromEntries(keys.map(key => [key, snapshot.sample[key] ?? null]));
                const initial = !identity || snapshot.worldId !== identity.worldId ||
                    snapshot.dimension !== identity.dimension || snapshot.generation !== identity.generation ||
                    snapshot.worldRevision !== identity.worldRevision;
                const changed = initial ? keys.slice() : keys.filter(key => values[key] !== previous[key]);
                identity = snapshot;
                previous = values;
                if (changed.length) callback({type: initial ? "initial" : "changed", worldId: snapshot.worldId,
                    dimension: snapshot.dimension, values: {...values}, changed});
            } else {
                identity = undefined;
                previous = undefined;
                const error = snapshot.error || "unavailable";
                if (lastError !== error) callback({type: "unavailable", error});
                lastError = error;
            }
            if (active) timer = setTimeout(poll, interval);
        }
        timer = setTimeout(poll, 10);
        return () => { active = false; clearTimeout(timer); };
    }
)JS"
