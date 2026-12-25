R"JS(
    const projectionPages = new WeakMap();
    const buildingCall = (command, values = {}) => invoke("$building", JSON.stringify({command, ...values}));
    const building = {
        importProgress: () => buildingCall("importProgress"),
        exportProgress: () => buildingCall("exportProgress"),
        exportTravelTarget: () => buildingCall("exportTravelTarget"),
        printerProgress: () => buildingCall("printerProgress"),
        beginExport({minX, minY, minZ, maxX, maxY, maxZ, format = "ibuild"} = {}) {
            return buildingCall("beginExport", {
                minX: integer(minX, -30000000, 30000000),
                minY: integer(minY, -4096, 4096),
                minZ: integer(minZ, -30000000, 30000000),
                maxX: integer(maxX, -30000000, 30000000),
                maxY: integer(maxY, -4096, 4096),
                maxZ: integer(maxZ, -30000000, 30000000),
                format: String(format)
            });
        },
        cancelExport: () => buildingCall("cancelExport"),
        execution: () => buildingCall("execution"),
        resumeExecution: () => buildingCall("resumeExecution"),
        undoExecution: () => buildingCall("undoExecution"),
        cancelExecution: () => buildingCall("cancelExecution"),
        build({revision, anchor = "player", x, y, z, blocksPerSecond = 20}) {
            if (typeof revision !== "string" || (anchor !== "player" && anchor !== "coordinates") ||
                !Number.isInteger(blocksPerSecond) || blocksPerSecond < 1 || blocksPerSecond > 200000)
                throw TypeError("invalid building execution request");
            const request = {revision, anchor, blocksPerSecond};
            if (anchor === "coordinates") Object.assign(request, {x, y, z});
            return buildingCall("build", request);
        },
        projectionSettings: () => buildingCall("settings"),
        configureProjection(patch) {
            if (!patch || typeof patch !== "object" || Array.isArray(patch)) throw TypeError("expected projection settings");
            return buildingCall("configure", {patch});
        },
        projectionTargets(minimum, maximum, {limit = 64, after} = {}) {
            const position = ({x, y, z}) => [x, y, z];
            const low = position(minimum), high = position(maximum);
            const region = JSON.stringify([low, high]);
            const receipt = after === undefined ? undefined : projectionPages.get(after);
            if (after !== undefined && (!receipt || receipt.region !== region))
                throw RangeError("projection continuation belongs to another region or script");
            const request = {minimum: low, maximum: high, limit};
            if (receipt) Object.assign(request, {world: receipt.world, plan: receipt.plan, cursor: receipt.cursor});
            const result = buildingCall("targets", request);
            if (!result.ready) return result;
            const {nextCursor, ...page} = result;
            let next = page.state === "pending" ? after ?? null : null;
            if (nextCursor !== null) {
                next = Object.freeze({});
                projectionPages.set(next, {region, world: page.worldRevision, plan: page.planIdentity, cursor: nextCursor});
            }
            return {...page, next};
        }
    };
)JS"
