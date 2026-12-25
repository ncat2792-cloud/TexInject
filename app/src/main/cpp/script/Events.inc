R"JS(
    const eventTypes = ["jump", "hurt", "attack", "weather", "sound", "fishingBite", "itemRelease", "farming",
        "breeding", "chestPager", "inventoryUi", "hotbarSelection", "inventoryServer", "entityHealth", "swing", "hotbarRefill"];
    const eventReaders = new Set();
    const eventStreams = new Map();
    const eventHistory = 32, eventBatch = 8, samplePeriod = 50, weatherPeriod = 1000;
    let eventTimer;

    function observeWeather(stream, {sample}) {
        const {raining, thundering} = sample;
        if (raining === undefined || thundering === undefined) throw Error("event_observer_unavailable");
        const before = stream.previous;
        stream.previous = {raining, thundering};
        if (before && (before.raining !== raining || before.thundering !== thundering)) return stream.previous;
    }

    function observeHealth(stream, snapshot) {
        const {entityLife: life, health, maxHealth, x, y, z} = snapshot.sample;
        if (life === undefined) throw Error("event_observer_unavailable");
        const before = stream.previous;
        stream.previous = {life, health};
        if (before?.life === life && before.health !== health)
            return {life, previousHealth: before.health, health, maxHealth, local: true, identifier: "minecraft:player", x, y, z};
    }

    function recordEvent(stream, snapshot, now) {
        const fields = stream.observe(stream, snapshot);
        stream.next = now + stream.period;
        if (!fields) return;
        ++stream.sequence;
        queueEvent(stream, {sequence: String(stream.sequence), ...fields});
    }

    function readInventoryEvents(stream, cursor) {
        const batch = invoke("$inventoryEvents", stream.type, stream.worldRevision, cursor);
        if (batch.worldRevision !== stream.worldRevision) return false;
        stream.cursor = batch.sequence;
        if (batch.dropped) {
            for (const reader of eventReaders) {
                if (reader.stream === stream) reader.dropped += batch.dropped;
            }
        }
        for (const event of batch.events) queueEvent(stream, event);
        return true;
    }

    function queueEvent(stream, fields) {
        const record = {type: stream.type, worldRevision: stream.worldRevision, ...fields};
        for (const reader of eventReaders) {
            if (reader.stream !== stream) continue;
            if (reader.queue.length === eventHistory) {
                reader.queue.shift();
                ++reader.dropped;
            }
            reader.queue.push(record);
        }
    }

    function cancelEvent(reader) {
        if (!eventReaders.delete(reader)) return false;
        if (reader.stream.type === "inventoryServer") invoke("$inventoryWatch", false);
        if (reader.stream.type === "hotbarSelection") invoke("$hotbarWatch", false);
        if (!eventReaders.size) timers.delete(eventTimer);
        return true;
    }

    function deliverEvents(reader) {
        const {callback, stream, dropped} = reader;
        reader.next = __now() + reader.interval;
        if (dropped) {
            reader.dropped = 0;
            callback({type: "overflow", dropped, worldRevision: stream.worldRevision});
        }
        for (const event of reader.queue.splice(0, eventBatch)) {
            if (!eventReaders.has(reader)) break;
            callback({...event});
        }
    }

    function eventSnapshot() {
        try {
            const snapshot = environment();
            if (!snapshot.ready && !["world_unavailable", "player_unavailable", "world_identity_unavailable"].includes(snapshot.error))
                throw Error(snapshot.error);
            return snapshot;
        }
        catch (error) {
            if (error.code === "game_world_changed") return {ready: false, error: "world_unavailable"};
            throw error;
        }
    }

    function pollEvents() {
        const readers = [...eventReaders];
        const now = __now();
        const due = new Set();
        for (const reader of readers) {
            const {stream, queue, next} = reader;
            if (!stream.observe) {
                if (now >= next) due.add(stream);
            } else if (now >= stream.next || (queue.length && now >= next)) due.add(stream);
        }
        if (!due.size) return;
        const expired = new Set();
        let snapshot;
        for (const stream of due) {
            if (!stream.observe) {
                if (!readInventoryEvents(stream, stream.cursor)) expired.add(stream);
                continue;
            }
            snapshot ??= eventSnapshot();
            if (!snapshot.ready || stream.worldRevision !== snapshot.worldRevision) expired.add(stream);
            else if (now >= stream.next) recordEvent(stream, snapshot, now);
        }
        for (const reader of readers) {
            const {stream, callback} = reader;
            if (!eventReaders.has(reader) || !due.has(stream)) continue;
            if (expired.has(stream)) {
                cancelEvent(reader);
                callback({type: "closed", reason: "session_expired"});
                continue;
            }
            if (now >= reader.next) deliverEvents(reader);
        }
    }

    function subscribeEvent(type, callback, interval = 100) {
        if (!eventTypes.includes(type) || typeof callback !== "function") throw TypeError("invalid event subscription");
        if (!Number.isInteger(interval) || interval < 50 || interval > 2000) throw RangeError("event interval must be 50..2000 ms");
        if (eventReaders.size >= 5) throw RangeError("event subscription limit");
        const snapshot = eventSnapshot();
        if (!snapshot.ready) throw Error("world_unavailable");
        let stream = eventStreams.get(type);
        if (!stream || stream.worldRevision !== snapshot.worldRevision) {
            stream = {type, worldRevision: snapshot.worldRevision, sequence: 0n};
            if (type === "weather") Object.assign(stream, {observe: observeWeather, period: weatherPeriod});
            else if (type === "entityHealth") Object.assign(stream, {observe: observeHealth, period: samplePeriod});
            eventStreams.set(type, stream);
        }
        const subscribed = [...eventReaders].some(reader => reader.stream === stream);
        if (!stream.observe) {
            // Bring existing readers up to the new subscriber's starting cursor before adding it.
            if (!readInventoryEvents(stream, subscribed ? stream.cursor : "")) throw Error("world_changed");
        } else if (!subscribed) {
            stream.previous = undefined;
            recordEvent(stream, snapshot, __now());
        }
        if (!eventReaders.size) eventTimer = schedule(true, pollEvents, samplePeriod, []);
        if (type === "inventoryServer") invoke("$inventoryWatch", true);
        if (type === "hotbarSelection") invoke("$hotbarWatch", true);
        const reader = {stream, callback, interval, next: __now() + interval, queue: [], dropped: 0};
        eventReaders.add(reader);
        return () => cancelEvent(reader);
    }
    const events = {types: () => eventTypes.slice(), subscribe: subscribeEvent};
)JS"
