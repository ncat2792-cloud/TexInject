R"JS(
    const observedViews = new WeakSet();
    const entitySampleInterval = 100;
    let lastEntityQuery = -Infinity;

    function observeEntities(fields, key = "", world = "") {
        const now = __now();
        if (now - lastEntityQuery < entitySampleInterval) throw RangeError("entity sample limit");
        lastEntityQuery = now;
        return checkedSnapshot(invoke("$entities", fields, key, world));
    }

    function freezeEntity(row, worldRevision) {
        if (!row) return null;
        row.worldRevision = worldRevision;
        if (row.bounds) {
            Object.freeze(row.bounds.min);
            Object.freeze(row.bounds.max);
            Object.freeze(row.bounds);
        }
        return Object.freeze(row);
    }

    const entities = {
        snapshot(options = {}) {
            if (!options || typeof options !== "object" || Array.isArray(options)) throw TypeError("invalid entity snapshot options");
            const {bounds = false, identifiers = false, nameTags = false} = options;
            if (typeof bounds !== "boolean" || typeof identifiers !== "boolean" || typeof nameTags !== "boolean")
                throw TypeError("expected boolean entity options");
            const fields = Number(bounds) | (Number(identifiers) << 1) | (Number(nameTags) << 2);
            const {sample, worldRevision} = observeEntities(fields);
            const rows = sample.entities.map(row => freezeEntity(row, worldRevision));
            const view = Object.freeze({ready: true, worldRevision, entities: Object.freeze(rows)});
            observedViews.add(view);
            return view;
        },
        refresh(handle, options = {}) {
            if (!handle || typeof handle.key !== "string" || !/^[1-9][0-9]{0,19}$/.test(handle.key) ||
                BigInt(handle.key) >= 18446744073709551615n || typeof handle.worldRevision !== "string")
                throw TypeError("invalid entity handle");
            if (!options || typeof options !== "object" || Array.isArray(options))
                throw TypeError("invalid entity refresh options");
            const {nameTag = false} = options;
            if (typeof nameTag !== "boolean") throw TypeError("expected boolean nameTag option");
            const {sample, worldRevision} = observeEntities(nameTag ? 7 : 3, handle.key, handle.worldRevision);
            return Object.freeze({ready: true, worldRevision, entity: freezeEntity(sample.entity, worldRevision)});
        },
        nearest(view, point, radius) {
            if (!observedViews.has(view)) throw TypeError("expected observed entity snapshot");
            const {x, y, z} = point;
            if (![x, y, z].every(value => Number.isFinite(value) && Math.abs(value) <= 30000000) ||
                !Number.isFinite(radius) || radius < 0) throw RangeError("invalid search position or radius");
            let closest = null;
            for (const row of view.entities) {
                if (row.local) continue;
                const distance = Math.hypot(row.x - x, row.y - y, row.z - z);
                if (distance > radius || (closest && distance === radius)) continue;
                closest = row;
                radius = distance;
            }
            return closest;
        }
    };
)JS"
