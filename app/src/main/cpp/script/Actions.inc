R"JS(
    const actionCall = payload => invoke("$playerAction", JSON.stringify(payload));
    function actionCoord(value, limit) {
        return integer(value, -limit, limit);
    }
    function actionBlockFields(options) {
        const result = {
            x: actionCoord(options.x, 30000000),
            y: actionCoord(options.y, 4096),
            z: actionCoord(options.z, 30000000),
            face: options.face === undefined ? 0 : integer(options.face, 0, 5)
        };
        return result;
    }
    function actionClick(value) {
        if (value === undefined) return undefined;
        if (!Array.isArray(value) || value.length !== 3 || !value.every(n => typeof n === "number" && Number.isFinite(n) && n >= 0 && n <= 1))
            throw RangeError("click must be 3 numbers in 0..1");
        return value.slice();
    }
    function actionHeld(value) {
        if (value === undefined || value === null) return undefined;
        if (typeof value !== "object" || Array.isArray(value)) throw TypeError("held must be an object");
        return {slot: integer(value.slot, 0, 8), networkId: integer(value.networkId, 1, 2147483647)};
    }
    function actionEntity(handle) {
        if (handle === undefined || handle === null) return undefined;
        if (typeof handle !== "object" || Array.isArray(handle) || typeof handle.key !== "string" || typeof handle.worldRevision !== "string")
            throw TypeError("entity must be an entity handle");
        return {key: handle.key, worldRevision: handle.worldRevision};
    }
    function actionFinite(value, min, max, label) {
        if (typeof value !== "number" || !Number.isFinite(value) || value < min || value > max)
            throw RangeError(label + " out of range");
        return value;
    }
    const playerActionWrites = {
        capabilities: () => actionCall({command: "capabilities"}),
        status: ticket => actionCall({command: "status", ticket: inventoryReceipt(ticket)}),
        cancel: ticket => actionCall({command: "cancel", ticket: inventoryReceipt(ticket)}),
        look({yaw, pitch, frames = 1} = {}) {
            return actionCall({
                command: "submit", kind: "look",
                yaw: actionFinite(yaw, -3600, 3600, "yaw"),
                pitch: actionFinite(pitch, -90, 90, "pitch"),
                frames: integer(frames, 1, 60)
            });
        },
        move({forward = 0, strafe = 0, frames = 1} = {}) {
            return actionCall({
                command: "submit", kind: "move",
                forward: actionFinite(forward, -1, 1, "forward"),
                strafe: actionFinite(strafe, -1, 1, "strafe"),
                frames: integer(frames, 1, 60)
            });
        },
        jump({frames = 1} = {}) {
            return actionCall({command: "submit", kind: "jump", frames: integer(frames, 1, 20)});
        },
        mine(options = {}) {
            if (!options || typeof options !== "object" || Array.isArray(options)) throw TypeError("invalid mine options");
            const payload = {command: "submit", kind: "mine", frames: integer(options.frames ?? 1, 1, 60)};
            if (options.x !== undefined || options.y !== undefined || options.z !== undefined)
                Object.assign(payload, actionBlockFields(options));
            return actionCall(payload);
        },
        place(options = {}) {
            if (!options || typeof options !== "object" || Array.isArray(options)) throw TypeError("invalid place options");
            const payload = {command: "submit", kind: "place"};
            const click = actionClick(options.click);
            if (click) payload.click = click;
            const held = actionHeld(options.held);
            if (held) payload.held = held;
            if (options.x !== undefined || options.y !== undefined || options.z !== undefined)
                Object.assign(payload, actionBlockFields(options));
            return actionCall(payload);
        },
        use(options = {}) {
            if (!options || typeof options !== "object" || Array.isArray(options)) throw TypeError("invalid use options");
            const payload = {command: "submit", kind: "use", frames: integer(options.frames ?? 1, 1, 60)};
            const held = actionHeld(options.held);
            if (held) payload.held = held;
            return actionCall(payload);
        },
        attack(options = {}) {
            if (!options || typeof options !== "object" || Array.isArray(options)) throw TypeError("invalid attack options");
            const payload = {command: "submit", kind: "attack", restoreView: Boolean(options.restoreView)};
            const entity = actionEntity(options.entity);
            if (entity) payload.entity = entity;
            return actionCall(payload);
        },
        interact(options = {}) {
            if (!options || typeof options !== "object" || Array.isArray(options)) throw TypeError("invalid interact options");
            const payload = {command: "submit", kind: "interact", restoreView: Boolean(options.restoreView)};
            const click = actionClick(options.click);
            if (click) payload.click = click;
            const entity = actionEntity(options.entity);
            if (entity) payload.entity = entity;
            else if (options.x !== undefined || options.y !== undefined || options.z !== undefined)
                Object.assign(payload, actionBlockFields(options));
            return actionCall(payload);
        }
    };
)JS"
