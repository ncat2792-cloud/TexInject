R"JS(
(() => {
    const hostCall = globalThis.__call;
    delete globalThis.__call;
    const invoke = (name, ...args) => {
        const reply = JSON.parse(hostCall(JSON.stringify([name, ...args])));
        if (Object.hasOwn(reply, "error")) throw Object.assign(Error(reply.error), {code: reply.code});
        return reply.value;
    };
    const api = Object.fromEntries(invoke("$methods").map(name => [name, (...args) => invoke(name, ...args)]));
    const integer = (value, low, high) => {
        if (!Number.isInteger(value) || value < low || value > high) throw RangeError("integer out of range");
        return value;
    };
    const bytesOf = data => {
        if (data instanceof ArrayBuffer) return new Uint8Array(data);
        if (ArrayBuffer.isView(data)) return new Uint8Array(data.buffer, data.byteOffset, data.byteLength);
        throw TypeError("expected binary data");
    };
    const hex = data => {
        const bytes = bytesOf(data);
        if (bytes.length > 49152) throw RangeError("data exceeds 48 KiB");
        return Array.from(bytes, byte => byte.toString(16).padStart(2, "0")).join("");
    };
    const unhex = text => Uint8Array.from(text.match(/../g) || [], byte => parseInt(byte, 16)).buffer;
    const utf8Hex = text => encodeURIComponent(text).replace(/%([0-9A-F]{2})|./g,
        (match, byte) => byte || match.charCodeAt(0).toString(16).padStart(2, "0"));
    const fromUtf8 = buffer => {
        // Text reads use Java's UTF-8 replacement behavior, including embedded NUL.
        const bytes = new Uint8Array(buffer);
        let result = "";
        for (let i = 0; i < bytes.length;) {
            const first = bytes[i++];
            if (first < 128) { result += String.fromCharCode(first); continue; }
            const count = first >= 194 && first <= 223 ? 1 : first >= 224 && first <= 239 ? 2 : first >= 240 && first <= 244 ? 3 : 0;
            if (!count) { result += "\ufffd"; continue; }
            let code = first & ((1 << (6 - count)) - 1), read = 0;
            while (read < count && i < bytes.length && (bytes[i] & 192) === 128) {
                if (read === 0 && ((first === 224 && bytes[i] < 160) || (first === 240 && bytes[i] < 144) || (first === 244 && bytes[i] > 143))) break;
                code = code * 64 + (bytes[i++] & 63); read++;
            }
            result += read === count && !(code >= 0xd800 && code <= 0xdfff) ? String.fromCodePoint(code) : "\ufffd";
        }
        return result;
    };
    const readFile = api.scriptFsRead;
    api.scriptFsRead = (path, binary) => {
        integer(binary, 0, 1);
        const data = readFile(path, 1);
        return binary ? data : fromUtf8(unhex(data));
    };
    globalThis.JsBridge = Object.freeze(api);
    const log = (...items) => invoke("$log", items.map(item => typeof item === "object" ? JSON.stringify(item) : String(item)).join(" "));
    globalThis.console = Object.freeze({log, info: log, warn: log, error: log});
    const timers = new Map();
    let timerId = 0;
    const schedule = (repeat, fn, delay, args) => {
        if (typeof fn !== "function" || timers.size >= 64) throw Error("invalid timer or timer limit reached");
        const ms = Math.min(86400000, Math.max(10, Number(delay) || 0));
        const id = ++timerId;
        timers.set(id, {id, fn, args, ms, repeat, due: __now() + ms});
        return id;
    };
    globalThis.setTimeout = (fn, delay, ...args) => schedule(false, fn, delay, args);
    globalThis.setInterval = (fn, delay, ...args) => schedule(true, fn, delay, args);
    globalThis.clearTimeout = globalThis.clearInterval = id => { timers.delete(id); };
    function pump() {
        let next;
        for (const timer of timers.values()) if (!next || timer.due < next.due || (timer.due === next.due && timer.id < next.id)) next = timer;
        if (!next) return -1;
        const wait = next.due - __now();
        if (wait > 0) return wait;
        if (next.repeat) next.due = __now() + next.ms;
        else timers.delete(next.id);
        const callback = next.fn;
        callback(...next.args);
        return 0;
    }
    let tail = Promise.resolve();
    function query(start) {
        const run = async () => {
            const ticket = start();
            if (!ticket) throw Error("query_not_accepted");
            for (;;) {
                const result = JSON.parse(api.takeGameQueryResult(ticket));
                if (result.status === "done") return result.data;
                if (result.status !== "pending") throw Error(result.error || result.status);
                await new Promise(resolve => setTimeout(resolve, 100));
            }
        };
        const result = tail.then(run);
        tail = result.then(() => {}, () => {});
        return result.then(value => value);
    }
    const sp = {};
    for (const [kind, zero] of Object.entries({String: "", Int: 0, Long: 0n, Float: 0, Boolean: false})) {
        sp["get" + kind] = key => {
            const stored = api.scriptStoreGet(key);
            if (stored === null) return zero;
            if (stored.type !== kind) throw TypeError("stored value is " + stored.type);
            return kind === "Long" ? BigInt(stored.value) : kind === "Boolean" ? stored.value === "true" : kind === "String" ? stored.value : Number(stored.value);
        };
        sp["put" + kind] = (key, value) => {
            if (kind === "Int") integer(value, -2147483648, 2147483647);
            else if (kind === "Float") {
                if (typeof value !== "number" || !Number.isFinite(value = Math.fround(value))) throw RangeError("float");
            } else if (typeof value !== typeof zero || (kind === "Long" && BigInt.asIntN(64, value) !== value)) throw TypeError(kind);
            api.scriptStorePut(key, kind, String(value));
        };
    }
    Object.assign(sp, {contains: key => api.scriptStoreGet(key) !== null, remove: key => api.scriptStoreRemove(key), clear: () => api.scriptStoreClear()});
    const bigint = value => {
        if (typeof value !== "bigint") throw TypeError("expected a bigint");
        if (BigInt.asIntN(64, value) !== value) throw RangeError("bigint out of range");
        return String(value);
    };
    const fs = {
        absolute: path => api.scriptFsAbsolute(path), canonical: path => api.scriptFsCanonical(path, 0), weaklyCanonical: path => api.scriptFsCanonical(path, 1),
        relative: (path, base = "") => api.scriptFsRelative(path, base), proximate: (path, base = "") => api.scriptFsRelative(path, base),
        currentPath: path => path === undefined ? api.scriptFsCurrent() : api.scriptFsSetCurrent(path), tempDirectoryPath: () => api.scriptFsTemp(),
        status: path => api.scriptFsStatus(path), symlinkStatus: path => api.scriptFsStatus(path), exists: path => api.scriptFsStatus(path).type > 0,
        equivalent: (a, b) => api.scriptFsEquivalent(a, b), isEmpty: path => api.scriptFsEmpty(path), fileSize: path => BigInt(api.scriptFsSize(path)),
        lastWriteTime: (path, time) => time === undefined ? BigInt(api.scriptFsTime(path)) : api.scriptFsSetTime(path, bigint(time)),
        space: path => Object.fromEntries(Object.entries(api.scriptFsSpace(path)).map(([key, value]) => [key, BigInt(value)])),
        list: (path, options = 0) => api.scriptFsList(path, options).map(entry => ({...entry, size: BigInt(entry.size)})),
        read(path, encoding = "utf8") {
            if (encoding === "utf8" || encoding === "utf-8") return api.scriptFsRead(path, 0);
            if (encoding === "binary" || encoding === "bin") return unhex(api.scriptFsRead(path, 1));
            throw TypeError("unsupported file encoding");
        },
        write(path, data, append = false) {
            if (typeof append !== "boolean") throw TypeError("append must be a boolean");
            api.scriptFsWrite(path, typeof data === "string" ? utf8Hex(data) : hex(data), Number(append));
        },
        createDirectory: (path, attributes = "") => api.scriptFsMkdir(path, attributes, 0), createDirectories: path => api.scriptFsMkdir(path, "", 1),
        remove: path => api.scriptFsRemove(path, 0) > 0, removeAll: path => BigInt(api.scriptFsRemove(path, 1)),
        rename: (a, b) => { api.scriptFsRename(a, b); }, resizeFile: (path, size) => { api.scriptFsResize(path, bigint(size)); },
        copy: (a, b, options = 0) => { api.scriptFsCopy(a, b, options, 0); }, copyFile: (a, b, options = 0) => api.scriptFsCopy(a, b, options, 1)
    };
    for (const [name, type] of Object.entries({isRegularFile: 1, isDirectory: 2, isSymlink: 3, isBlockFile: 4, isCharacterFile: 5, isFifo: 6, isSocket: 7}))
        fs[name] = path => api.scriptFsStatus(path).type === type;
    fs.isOther = path => api.scriptFsStatus(path).type > 2;
)JS"
#include "Nbt.inc"
#include "InventoryActions.inc"
#include "Actions.inc"
#include "ChestPager.inc"
#include "Building.inc"
#include "Inventory.inc"
#include "Item.inc"
#include "Player.inc"
#include "Entities.inc"
#include "Screen.inc"
#include "Events.inc"
#include "Media.inc"
R"JS(
    const cipher = (operation, options) => {
        const size = {"aes-128-cbc": 16, "aes-192-cbc": 24, "aes-256-cbc": 32}[options.cipher];
        if (!size) throw Error("unsupported cipher");
        return unhex(api.scriptCodec(operation, hex(options.data), hex(options.key), hex(options.iv), size));
    };
    const crypto = {
        digest: (algorithm, data) => unhex(api.scriptCodec(algorithm.toLowerCase().replace("-", ""), hex(data), "", "", 0)),
        encrypt: options => cipher("encrypt", options), decrypt: options => cipher("decrypt", options),
        compress: (data, level = -1) => unhex(api.scriptCodec("compress", typeof data === "string" ? utf8Hex(data) : hex(data), "", "", level)),
        uncompress: data => unhex(api.scriptCodec("uncompress", hex(data), "", "", 0))
    };
    const thread = {getCurrentThreadId: () => api.scriptThreadInfo().id, getCurrentThreadName: () => api.scriptThreadInfo().name,
        setCurrentThreadName: name => api.scriptThreadName(name)};
    const app = {showToast: (message, ms = 0) => { api.showScriptToast(message, integer(ms, 0, 60000)); },
        hudState: () => query(() => api.requestHudState()), getRuntimeVersion: () => api.getRuntimeVersion(), isInGame};
    const playerQueries = {
        view: () => query(() => api.requestPlayerView()),
        miningState: () => query(() => api.requestMiningState()),
        itemUseState: () => query(() => api.requestItemUseState()),
        interactionRange: () => query(() => api.requestInteractionRange())
    };
    const actions = {
        ...playerQueries,
        ...playerActionWrites,
        aim({entityDetails = false} = {}) {
            if (typeof entityDetails !== "boolean") throw TypeError("entityDetails must be boolean");
            const request = entityDetails ? api.requestAimDetails : api.requestAim;
            return query(request);
        }
    };
    const modules = Object.freeze(Object.fromEntries(Object.entries({sp, fs, crypto, thread, app, nbt, inventory, item: {ItemStack}, v8: {gc},
        actions, media, entities, events, labels, draw, building,
        trajectory: {
            snapshot: () => invoke("$trajectorySnapshot"),
            launchState: () => invoke("$trajectoryLaunchState")
        },
        spatialAudio: {
            status: () => JSON.parse(api.getFeatureEnabled("spatialAudio")),
            toggle() {
                api.toggleSpatialAudio();
                return JSON.parse(api.getFeatureEnabled("spatialAudio"));
            },
            configure(values) {
                if (!values || typeof values !== "object" || Array.isArray(values)) throw TypeError("expected spatial audio settings");
                return invoke("$spatialAudio", JSON.stringify(values));
            }
        },
        visualEffects: {
            chunkGrid({offset = 0, limit = 0, revision = null} = {}) {
                integer(offset, 0, 468);
                integer(limit, 0, 96);
                if (typeof revision !== "string" && (revision !== null || offset !== 0)) throw RangeError("invalid chunk grid page");
                return invoke("$chunkGrid", offset, limit, revision);
            }
        },
        player: {
            ...playerQueries,
            getLocalPlayer: localPlayer,
            effects: () => query(() => api.requestPlayerEffects()),
            movementInput: () => query(() => api.requestMovementInput()),
            mount: () => query(() => api.requestMountState()),
            fishingFloat: () => query(() => api.requestFishingFloat())
        },
        world: {getClientWorld: () => level(checkedSnapshot(environment())), scanBlocks, standingColumns},
        camera: {getWorldPos: () => ({...present(checkedSnapshot(environment()).sample.camera, "camera")}),
            perspective: () => query(() => api.requestCameraPerspective())},
        resources: {activeStack: () => query(() => api.requestResourceState(0)),
            reloadState: () => query(() => api.requestResourceState(1))}}).map(([name, value]) => [name, Object.freeze(value)])));
    globalThis.require = name => {
        if (typeof name !== "string" || !Object.hasOwn(modules, name)) throw Error("unsupported module: " + String(name));
        return modules[name];
    };
    const kindOf = value => ({string: "String", number: "Double", boolean: "Boolean", bigint: "Long"}[typeof value]);
    globalThis.setData = (key, value) => {
        const kind = kindOf(value);
        if (!kind || (kind === "Double" && !Number.isFinite(value))) return false;
        if (kind === "Double") api.scriptStorePut(key, kind, String(value));
        else sp["put" + kind](key, value);
        return true;
    };
    globalThis.getData = (key, fallback) => {
        const stored = api.scriptStoreGet(key);
        if (stored === null) return fallback;
        if (typeof fallback === "number" && ["Double", "Int", "Float"].includes(stored.type)) return Number(stored.value);
        if (!kindOf(fallback) || kindOf(fallback) !== stored.type) throw TypeError("stored value is " + stored.type);
        return stored.type === "Boolean" ? stored.value === "true" : stored.type === "Long" ? BigInt(stored.value) : stored.value;
    };
    globalThis.getCurrentThreadName = thread.getCurrentThreadName;
    globalThis.isInGame = isInGame;
    globalThis.getCameraPos = modules.camera.getWorldPos;
    globalThis.getLocalPlayerUniqueID = () => localPlayer().getUniqueID();
    globalThis.getLocalPlayerRuntimeID = () => localPlayer().getRuntimeID();
    for (const [legacy, method] of Object.entries({getEntityPos: "getPos", getEntityIsGround: "isOnGround",
        getPlayerInventorySize: "getInventorySize", getPlayerHotBarSize: "getHotBarSize", getPlayerSelectItemSlot: "getSelectItemSlot"})) {
        globalThis[legacy] = id => {
            const player = localPlayer();
            if (player.getUniqueID() !== id) throw Error("local_player_only");
            return player[method]();
        };
    }
    globalThis.getRuntimeVersion = app.getRuntimeVersion;
    globalThis.showToast = message => api.showScriptToast(message, 0);
    const blockProperties = ["extinguished", "lit", "candles", "anchorCharge", "honeyLevel", "composterLevel",
        "hanging", "dripstoneThickness", "liquidDepth", "endPortalEye", "trialSpawnerState", "vaultState",
        "poweredBit", "torchFacing"];
    function queryBlocks(points, options, revision) {
        integer(Array.isArray(points) ? points.length : 0, 1, 8);
        const flat = [];
        const horizontal = revision ? 30000000 : 8, vertical = revision ? 4096 : 8;
        for (const {x, y, z} of points)
            flat.push(integer(x, -horizontal, horizontal), integer(y, -vertical, vertical), integer(z, -horizontal, horizontal));
        let fields = 0;
        if (options !== undefined) {
            if (!options || typeof options !== "object" || Array.isArray(options)) throw TypeError("expected block options");
            if (options.properties !== undefined) {
                if (!Array.isArray(options.properties)) throw TypeError("expected a property array");
                integer(options.properties.length, 0, blockProperties.length);
                for (const name of options.properties) {
                    const index = blockProperties.indexOf(name);
                    if (index < 0) throw RangeError("unknown block property");
                    fields |= 1 << index;
                }
            }
            for (const [name, bit] of [["climate", 14], ["blockEntity", 15], ["hardness", 16]]) {
                const value = options[name];
                if (value !== undefined && typeof value !== "boolean") throw TypeError(name + " must be boolean");
                if (value) fields |= 1 << bit;
            }
            if ((fields & 0x8000) && points.length !== 1) throw RangeError("block entity queries require one position");
        }
        const packed = JSON.stringify(flat);
        if (revision) return query(() => api.requestWorldBlockBatch(packed, fields, revision));
        return query(() => fields ? api.requestBlockDetails(packed, fields) : api.requestBlockBatch(packed));
    }
    function blocksAt(points, options) { return queryBlocks(points, options, null); }
    function blockRay(from, to) {
        const point = value => {
            if (!value || typeof value !== "object" || Array.isArray(value)) throw TypeError("expected ray point");
            const {x, y, z} = value;
            if (![x, y, z].every(Number.isFinite)) throw TypeError("expected finite ray coordinates");
            if (Math.abs(x) > 30000000 || Math.abs(y) > 4096 || Math.abs(z) > 30000000) throw RangeError("ray coordinate out of range");
            return [x, y, z];
        };
        const a = point(from), b = point(to);
        const length = Math.hypot(b[0] - a[0], b[1] - a[1], b[2] - a[2]);
        if (length <= 0 || length > 16) throw RangeError("ray length out of range");
        return query(() => api.requestBlockRay(...a, ...b));
    }
    function blocksAtWorld(points, worldRevision, options) {
        return queryBlocks(points, options, revisionToken(worldRevision));
    }
    function revisionToken(value) {
        if (typeof value !== "string" || !/^[1-9][0-9]{0,19}$/.test(value) || BigInt(value) > 18446744073709551615n)
            throw TypeError("invalid world revision");
        return value;
    }
    function columnsAt(offsets) {
        integer(Array.isArray(offsets) ? offsets.length : 0, 1, 8);
        const packed = JSON.stringify(offsets.flatMap(({x, z}) => [integer(x, -8, 8), integer(z, -8, 8)]));
        return query(() => api.requestColumnBatch(packed));
    }
    function standingColumns(positions, {worldRevision} = {}) {
        integer(Array.isArray(positions) ? positions.length : 0, 1, 8);
        const absolute = worldRevision !== undefined;
        const revision = absolute ? revisionToken(worldRevision) : "0";
        const packed = JSON.stringify(positions.flatMap(({x, y, z}) => [
            integer(x, absolute ? -30000000 : -8, absolute ? 30000000 : 8),
            integer(y, absolute ? -4096 : -8, absolute ? 4096 : 8),
            integer(z, absolute ? -30000000 : -8, absolute ? 30000000 : 8)]));
        return query(() => api.requestStandingColumns(packed, revision));
    }
    function scanBlocks(min, max, {worldRevision, offset = 0, limit = 64}) {
        const coordinates = point => [integer(point.x, -30000000, 30000000), integer(point.y, -2048, 2047), integer(point.z, -30000000, 30000000)];
        const low = coordinates(min), high = coordinates(max);
        const volume = high.reduce((product, coordinate, axis) => product * integer(coordinate - low[axis] + 1, 1, 16), 1);
        integer(offset, 0, volume - 1);
        integer(limit, 1, 64);
        const revision = revisionToken(worldRevision);
        return query(() => api.requestRegionBlocks(...low, ...high, offset, limit, revision));
    }
    async function columnSurfaces(positions, {worldRevision} = {}) {
        const count = integer(Array.isArray(positions) ? positions.length : 0, 1, 8);
        const limit = worldRevision === undefined ? 8 : 30000000;
        let revision = worldRevision === undefined ? "0" : revisionToken(worldRevision);
        let pending = positions.map(({x, z}, index) => ({index, x: integer(x, -limit, limit), z: integer(z, -limit, limit), nextY: 4096}));
        const columns = new Array(count), deadline = __now() + 20000;
        let origin;
        for (;;) {
            const packed = JSON.stringify(pending.flatMap(({x, z, nextY}) => [x, nextY, z]));
            const result = await query(() => api.requestSurfaceBatch(packed, revision));
            if (!result.ready) return result;
            if (revision !== "0" && result.worldRevision !== revision) return {ready: false, error: "world_changed"};
            revision = result.worldRevision;
            origin ??= result.sample.origin;
            const remaining = [];
            for (let index = 0; index < pending.length; ++index) {
                const destination = pending[index].index, row = result.sample.columns[index];
                if (row.state === "pending") remaining.push({index: destination, x: row.x, z: row.z, nextY: row.nextY});
                else columns[destination] = row;
            }
            if (!remaining.length) return {...result, sample: {origin, columns}};
            if (__now() >= deadline) return {ready: false, error: "surface_scan_timeout", worldRevision: revision};
            pending = remaining;
            await new Promise(resolve => setTimeout(resolve, 50));
        }
    }
    async function blockNeighbors(x = 0, y = 0, z = 0, options) {
        integer(x, -7, 7); integer(y, -7, 7); integer(z, -7, 7);
        const reply = await blocksAt([{x, y: y-1, z}, {x, y: y+1, z}, {x, y, z: z-1},
            {x, y, z: z+1}, {x: x-1, y, z}, {x: x+1, y, z}], options);
        if (!reply.ready) return reply;
        const {feetBlock, blocks: [down, up, north, south, west, east]} = reply.sample;
        return {...reply, sample: {feetBlock, neighbors: {down, up, north, south, west, east}}};
    }
    globalThis.Game = Object.freeze({heap: __heap, modules: () => Object.keys(modules), watchInventory, watchPlayer,
        chestPager: Object.freeze(chestPager),
        entityName: id => api.scriptEntityName(id),
        blockName: (id, aux = 0) => api.scriptBlockName(id, aux),
        structureCandidate(seed, type, x, z) {
            if (typeof seed !== "bigint" && typeof seed !== "string" && !Number.isSafeInteger(seed))
                throw TypeError("use a bigint or decimal string seed");
            return query(() => api.requestStructureCandidate(String(seed), type, x, z));
        },
        itemName: (id, aux = 0) => api.getItemDisplayName(id, aux),
        inventory: () => query(() => api.requestPlayerInventory()),
        environment: () => query(() => api.requestPlayerEnvironment()),
        blockAt: (dx, dy, dz) => query(() => api.requestBlockAtOffset(dx, dy, dz)),
        blockState: (dx, dy, dz, property) => query(() => api.requestBlockState(dx, dy, dz, property)),
        blocksAt, blocksAtWorld, blockNeighbors, blockRay, columnsAt, columnSurfaces,
        recipes: (id, aux = 0) => query(() => api.requestItemRecipes(id, aux)),
        recipeCatalog: () => query(() => api.requestRecipeCatalog()),
        recipeById: id => query(() => api.requestRecipeById(id)),
        stationRecipes: (station, offset = 0, limit = 32) => query(() => api.requestStationRecipes(station, offset, limit)),
        uses: (id, aux = 0, offset = 0, limit = 32) => query(() => api.requestRecipeUses(id, aux, offset, limit)),
        searchItems: (text, offset = 0, limit = 32) => query(() => api.requestCatalogSearch(text, offset, limit)),
        craftingPlan: (id, aux, quantity, bag) => query(() => api.requestCraftingPlan(id, aux, quantity, JSON.stringify(bag))),
        atlasTravel: () => query(() => api.requestAtlasTravelState()),
        chestMemory: (queryText = "", offset = 0, limit = 4) => query(() => api.requestChestMemoryPage(queryText, offset, limit)),
        featureEnabled: feature => JSON.parse(api.getFeatureEnabled(feature)),
        crosshair: () => JSON.parse(api.getCrosshairTarget()),
        recentSounds: () => JSON.parse(api.getRecentSounds()),
        toggleSoundSubtitles: () => api.toggleSoundSubtitles(),
        toggleSoundCompass: () => api.toggleSoundCompass(),
        toggleSoundShaping: () => api.toggleSoundShaping(),
        toggleSpatialAudio: () => api.toggleSpatialAudio(),
        toggleBarrelRoll: () => api.toggleBarrelRoll(),
        toggleDynamicLight: () => api.toggleDynamicLight(),
        toggleFreeCam: () => api.toggleFreeCam(),
        togglePlayerRender: () => api.togglePlayerRender(),
        toggleToolGlow: () => api.toggleToolGlow(),
        toggleDroppedItem3D: () => api.toggleDroppedItem3D(),
        toggleFirstPersonItemAnimation: () => api.toggleFirstPersonItemAnimation(),
        getPlayerRenderLayers: () => JSON.parse(api.getPlayerRenderLayers()),
        configurePlayerRenderLayers: (fill, wave, haloRadius) => api.configurePlayerRenderLayers(fill, wave, haloRadius),
        configureRenderScale: (name, percent) => api.configureRenderScale(name, percent),
        getRenderScale: name => api.getRenderScale(name),
        configureRenderStyle: (effect, color, glowPercent) => api.configureRenderStyle(effect, color, glowPercent),
        getRenderStyle: effect => JSON.parse(api.getRenderStyle(effect)),
        clientVisualSettings: () => JSON.parse(api.getClientVisualSettings()),
        configureClientVisuals: settings => api.configureClientVisuals(JSON.stringify(settings)),
        shulker: () => JSON.parse(api.getPreviewedShulker()),
        world: () => query(() => api.requestWorldIdentity()), packLibrary: () => query(() => api.requestPackLibrary())});
    return pump;
})()
)JS"
