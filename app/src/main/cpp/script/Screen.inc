R"JS(
    const primitiveLimit = 192;
    const labelLimit = 12;
    function visualWorldRevision(source) {
        const current = checkedSnapshot(environment());
        const world = present(current.worldRevision, "world_revision");
        if (source == null) return world;
        if (!source.ready || (source.worldRevision != null && source.worldRevision !== world))
            throw Error("world_changed");
        if (!observedViews.has(source)) boundSnapshot(source, current);
        return world;
    }
    function inverseProjection(matrix) {
        const rows = Array.from({length:4}, (_, row) => [
            matrix[row], matrix[4 + row], matrix[8 + row], matrix[12 + row],
            Number(row === 0), Number(row === 1), Number(row === 2), Number(row === 3)
        ]);
        for (let col = 0; col < 4; ++col) {
            let pivot = col;
            for (let i = col + 1; i < 4; ++i) {
                if (Math.abs(rows[i][col]) > Math.abs(rows[pivot][col])) pivot = i;
            }
            const divisor = rows[pivot][col];
            if (divisor === 0) return null;
            [rows[col], rows[pivot]] = [rows[pivot], rows[col]];
            rows[col] = rows[col].map(value => value / divisor);
            for (let i = 0; i < 4; ++i) {
                if (i === col) continue;
                const scale = rows[i][col];
                rows[i] = rows[i].map((value, j) => value - scale * rows[col][j]);
            }
        }
        return rows.map(row => row.slice(4));
    }
    function drawingView() {
        const worldRevision = visualWorldRevision();
        const sample = invoke("$drawView", worldRevision);
        if (sample === null) return null;
        const {matrix, eye, worldDrawCount, width, height, ageMs} = sample;
        const camera = Object.freeze({x:eye[0], y:eye[1], z:eye[2]});
        let inverse;
        function project(point) {
            const x = point.x - camera.x, y = point.y - camera.y, z = point.z - camera.z;
            const clip = [0,1,2,3].map(i => matrix[i]*x + matrix[4+i]*y + matrix[8+i]*z + matrix[12+i]);
            if (!(clip[3] > 0)) return null;
            const [u,v,d] = clip.map(value => value / clip[3]);
            const visible = Math.abs(u) <= 1 && Math.abs(v) <= 1 && Math.abs(d) <= 1;
            return {x:(u+1)/2, y:(1-v)/2, depth:(d+1)/2, visible};
        }
        function relative(point, depth) {
            const [x,y] = screenPoint(point);
            if (!Number.isFinite(depth) || depth < 0 || depth > 1) throw RangeError("invalid depth");
            if (inverse === undefined) inverse = inverseProjection(matrix);
            if (inverse === null) return null;
            const clip = [2*x - 1, 1 - 2*y, 2*depth - 1, 1];
            const homogeneous = inverse.map(row => row.reduce((sum, value, i) => sum + value*clip[i], 0));
            const w = homogeneous.pop();
            if (!(w > 0) || !Number.isFinite(w)) return null;
            const local = homogeneous.map(value => value / w);
            if (!local.every(Number.isFinite)) return null;
            return local;
        }
        function absolute(local) {
            const [x,y,z] = local.map((value, i) => value + eye[i]);
            if (![x,y,z].every(Number.isFinite)) return null;
            return {x,y,z};
        }
        function unproject(point, depth) {
            const local = relative(point, depth);
            return local && absolute(local);
        }
        function ray(point) {
            const middle = relative(point, .5);
            if (!middle) return null;
            // The inverse Z column gives the perspective center. Parallel rays start on the near plane.
            const w = inverse[3][2];
            const start = w === 0 ? relative(point, 0) : inverse.slice(0,3).map(row => row[2] / w);
            if (!start) return null;
            const origin = absolute(start);
            const delta = middle.map((value, i) => value - start[i]);
            const length = Math.hypot(...delta);
            if (!origin || !Number.isFinite(length) || length === 0) return null;
            const [x,y,z] = delta.map(value => value / length);
            return {origin, direction:{x,y,z}};
        }
        return Object.freeze({worldRevision, worldDrawCount, width, height, ageMs, camera, project, unproject, ray});
    }
    function screenPoint({x, y}) {
        if (!Number.isFinite(x) || !Number.isFinite(y) || x < 0 || x > 1 || y < 0 || y > 1)
            throw RangeError("invalid point");
        return [x, y];
    }
    function screenColor(color) {
        if (typeof color !== "string" || !/^#[0-9a-f]{6}([0-9a-f]{2})?$/i.test(color))
            throw TypeError("expected #RRGGBB or #RRGGBBAA");
        const alpha = color.length === 9 ? color.slice(7) : "ff";
        return parseInt(alpha + color.slice(1, 7), 16);
    }
    function screenPublisher(command) {
        let timer;
        function clear() {
            invoke(command);
            timers.delete(timer);
            timer = undefined;
        }
        function publish(world, rows, duration, anchor = "") {
            integer(duration, 16, 30000);
            if (rows.length === 0) throw Error(command === "$labels" ? "labels are empty" : "drawing is empty");
            const next = schedule(false, clear, duration, []);
            try {
                invoke(command, world, duration, rows, anchor);
            } catch (error) {
                timers.delete(next);
                throw error;
            }
            timers.get(next).due = __now() + duration;
            timers.delete(timer);
            timer = next;
        }
        return {clear, publish};
    }
    const labelPublisher = screenPublisher("$labels");
    const drawingPublisher = screenPublisher("$drawing");
    function labelText(text) {
        if (typeof text !== "string" || text.length > 128 || !text.trim() ||
            /[\u0000-\u001f\u007f-\u009f\u2028\u2029]/.test(text)) throw TypeError("expected a printable label");
        const characters = Array.from(text);
        if (characters.length > 64) throw RangeError("label exceeds 64 characters");
        if (characters.some(character => /^[\ud800-\udfff]$/.test(character))) throw TypeError("invalid label Unicode");
        return text;
    }
    function entityAnchor(handle, world) {
        if (!handle || typeof handle.key !== "string" || !/^[1-9][0-9]{0,19}$/.test(handle.key) ||
            BigInt(handle.key) >= 18446744073709551615n || typeof handle.worldRevision !== "string")
            throw TypeError("invalid entity handle");
        if (handle.worldRevision !== world) throw Error("world_changed");
        return handle.key;
    }
    function beginLabels(source) {
        const world = visualWorldRevision(source);
        const labels = [];
        function append(point, text, {size = 16, color = "#ffffff"} = {}, space = "screen", anchor = "") {
            const points = space === "screen" ? screenPoint(point) : worldPoint(point);
            if (!Number.isFinite(size) || size < 8 || size > 48) throw RangeError("label size outside 8..48 sp");
            if (labels.length === labelLimit) throw RangeError("labels exceed 12 entries");
            labels.push({points, size, color: screenColor(color), text: labelText(text), space, anchor});
            return batch;
        }
        const batch = Object.freeze({
            screen: (point, text, style) => append(point, text, style),
            world: (point, text, style) => append(point, text, style, "world"),
            player: (offset, text, style) => append(offset, text, style, "world", "player"),
            entity(handle, offset, text, style) {
                return append(offset, text, style, "world", entityAnchor(handle, world));
            },
            count: () => labels.length,
            present: (ms = 1000) => labelPublisher.publish(world, labels, ms)
        });
        return batch;
    }
    const labels = {begin: beginLabels, clear: labelPublisher.clear};
    const screenMeshes = new WeakMap();
    function meshCoordinate(n) {
        if (!Number.isFinite(n) || Math.abs(n) > 30000000) throw RangeError("invalid point");
        return n;
    }
    function createMesh(vertices, indices, topology = "triangles") {
        if (topology !== "lines" && topology !== "triangles") throw TypeError("invalid mesh topology");
        if (!Array.isArray(vertices) || !Array.isArray(indices)) throw TypeError("expected mesh arrays");
        const arity = topology === "lines" ? 2 : 3;
        const vertexCount = integer(vertices.length, 1, primitiveLimit * arity);
        const primitiveCount = integer(indices.length / arity, 1, primitiveLimit);
        const points = Array.from(vertices, ({x, y, z = 0}) => {
            return worldPoint({x,y,z});
        });
        const order = Array.from(indices, index => integer(index, 0, vertexCount - 1));
        const handle = Object.freeze({topology, vertexCount, primitiveCount});
        screenMeshes.set(handle, {points, order, arity});
        return handle;
    }
    function worldPoint({x,y,z}) {
        return [meshCoordinate(x), meshCoordinate(y), meshCoordinate(z)];
    }
    function screenCorners(lo, hi) {
        const [left, top] = screenPoint(lo);
        const [right, bottom] = screenPoint(hi);
        return [[left, top], [right, top], [right, bottom], [left, bottom]];
    }
    function segmentsOf(points, closed) {
        const segments = [];
        for (let i = 1; i < points.length; ++i) segments.push([...points[i - 1], ...points[i]]);
        if (closed) segments.push([...points[points.length - 1], ...points[0]]);
        return segments;
    }
    function beginDrawing(world, anchor = "") {
        const drawing = [];
        function capacity(count) {
            if (drawing.length + count > primitiveLimit) throw RangeError("drawing exceeds 192 primitives");
        }
        function add(primitives, color, width, space = "screen") {
            if (!Number.isFinite(width) || width < 1 || width > 16) throw RangeError("line width outside 1..16 px");
            const argb = screenColor(color);
            capacity(primitives.length);
            for (const points of primitives) drawing.push({points, width, color: argb, space});
            return batch;
        }
        function line(a, b, color = "#ffffff", width = 2) {
            return add([[...worldPoint(a), ...worldPoint(b)]], color, width, "world");
        }
        function triangle(a, b, c, color) {
            const end = c ? worldPoint(c) : [0,0,0];
            return add([[...worldPoint(a), ...worldPoint(b), ...end]], color, 1, "world");
        }
        function quad(a,b,c,d,color) {
            const p = worldPoint(a), q = worldPoint(b), r = worldPoint(c);
            const s = d ? worldPoint(d) : [0,0,0];
            return add([[...p,...q,...r], [...p,...r,...s]], color, 1, "world");
        }
        function path(space, points, color = "#ffffff", width = 2, closed = false) {
            if (!Array.isArray(points)) throw TypeError("expected path points");
            integer(points.length, 2, primitiveLimit + 1);
            const point = space === "screen" ? screenPoint : worldPoint;
            return add(segmentsOf(Array.from(points, point), closed), color, width, space);
        }
        function cuboid(lo, hi, filled, color, width) {
            const [x,y,z] = worldPoint(lo), [X,Y,Z] = worldPoint(hi);
            const base = [[x,y,z],[X,y,z],[X,y,Z],[x,y,Z]];
            const top = base.map(([u,_,v]) => [u,Y,v]);
            const primitives = [];
            function face(a,b,c,d) {
                primitives.push([...a,...b,...c], [...a,...c,...d]);
            }
            if (filled) {
                face(...base);
                face(...top.slice().reverse());
            }
            for (let i = 0; i < 4; ++i) {
                const j = (i+1) % 4;
                if (filled) face(base[i],top[i],top[j],base[j]);
                else primitives.push([...base[i],...base[j]], [...top[i],...top[j]], [...base[i],...top[i]]);
            }
            return add(primitives, color, width, "world");
        }
        function circle(center, radius, color, width, segments, filled) {
            if (!Number.isFinite(radius) || radius <= 0) throw RangeError("invalid circle radius");
            integer(segments, 3, primitiveLimit);
            capacity(segments);
            const pivot = worldPoint(center);
            const [x,y,z] = pivot;
            const rim = Array.from({length:segments}, (_, i) => {
                const phase = 2 * Math.PI * i / segments;
                return worldPoint({x:x + radius*Math.cos(phase),y,z:z - radius*Math.sin(phase)});
            });
            const sides = segmentsOf(rim, true);
            if (filled) return add(sides.map(pair => [...pivot,...pair]), color, 1, "world");
            return add(sides, color, width, "world");
        }
        function rect(lo, hi, color) {
            const [a, b, c, d] = screenCorners(lo, hi);
            return add([[...a, ...b, ...c], [...a, ...c, ...d]], color, 1);
        }
        function strokeRect(lo, hi, color = "#ffffff", width = 2) {
            return add(segmentsOf(screenCorners(lo, hi), true), color, width);
        }
        function mesh(space, handle, {offset, scale = 1, rotation, color = "#ffffff", width = 2} = {}) {
            const model = screenMeshes.get(handle);
            if (!model) throw TypeError("expected a draw.mesh handle");
            if (!Number.isFinite(scale) || scale === 0) throw RangeError("invalid mesh scale");
            const screen = space === "screen";
            if (rotation !== undefined && (screen ? !Number.isFinite(rotation) : !rotation || typeof rotation !== "object" || Array.isArray(rotation)))
                throw TypeError("expected screen angle or world rotation object");
            const dx = offset === undefined ? 0 : meshCoordinate(offset.x);
            const dy = offset === undefined ? 0 : meshCoordinate(offset.y);
            const dz = screen ? 0 : meshCoordinate(offset?.z ?? 0);
            const angles = screen ? [0,0,rotation ?? 0] : [rotation?.x ?? 0,rotation?.y ?? 0,rotation?.z ?? 0];
            if (!angles.every(Number.isFinite)) throw RangeError("invalid rotation");
            const [cx,cy,cz] = angles.map(Math.cos), [sx,sy,sz] = angles.map(Math.sin);
            const points = model.points.map(([x,y,z]) => {
                const y1 = y*cx - z*sx, z1 = z*cx + y*sx;
                const x2 = x*cy + z1*sy, z2 = z1*cy - x*sy;
                const result = {x:dx + scale*(x2*cz - y1*sz), y:dy + scale*(x2*sz + y1*cz), z:dz + scale*z2};
                return screen ? screenPoint(result) : worldPoint(result);
            });
            const primitives = [];
            for (let i = 0; i < model.order.length; i += model.arity) {
                const indices = model.order.slice(i, i + model.arity);
                primitives.push(indices.flatMap(index => points[index]));
            }
            return add(primitives, color, model.arity === 2 ? width : 1, space);
        }
        function dashed(space, a, b, {dash = space === "screen" ? .015 : .4, gap = space === "screen" ? .01 : .2,
                color = "#ffffff", width = 2} = {}) {
            const point = space === "screen" ? screenPoint : worldPoint;
            const from = point(a), to = point(b);
            const period = dash + gap;
            if (!Number.isFinite(period) || dash <= 0 || gap <= 0) throw RangeError("invalid dash or gap length");
            const delta = to.map((value,i) => value - from[i]);
            const length = Math.hypot(...delta);
            const at = distance => from.map((value,i) => value + delta[i] * distance / length);
            const lines = [];
            for (let index = 0; index * period < length; ++index) {
                capacity(index + 1);
                const start = index * period;
                const end = start + dash < length ? at(start + dash) : to;
                lines.push([...at(start), ...end]);
            }
            return add(lines, color, width, space);
        }
        function quadratic(space, a, control, b, {segments = 16, color = "#ffffff", width = 2} = {}) {
            integer(segments, 2, primitiveLimit);
            const point = space === "screen" ? screenPoint : worldPoint;
            const start = point(a), middle = point(control), end = point(b);
            const points = [start];
            for (let i = 1; i < segments; ++i) {
                const t = i / segments, u = 1 - t;
                points.push(start.map((value, axis) => u * u * value + 2 * t * u * middle[axis] + t * t * end[axis]));
            }
            points.push(end);
            return add(segmentsOf(points, false), color, width, space);
        }
        function arc(space, center, radius, {start = 0, sweep = 2 * Math.PI, thickness = radius / 4, aspect = 1, plane = "xz",
                segments = 24, color = "#ffffff"} = {}) {
            const screen = space === "screen";
            const [x,y,z] = screen ? screenPoint(center) : worldPoint(center);
            if (!screen && !["xy","xz","yz"].includes(plane)) throw RangeError("unknown arc plane");
            if (!Number.isFinite(radius) || !Number.isFinite(thickness) || thickness <= 0 || thickness > radius)
                throw RangeError("invalid arc radius or thickness");
            if (!Number.isFinite(start) || !Number.isFinite(sweep) || Math.abs(sweep) > 2 * Math.PI)
                throw RangeError("invalid arc angle");
            if (!Number.isFinite(aspect) || aspect <= 0) throw RangeError("invalid arc aspect ratio");
            integer(segments, 3, primitiveLimit);
            if (sweep === 0) return add([], color, 1);
            const filled = radius === thickness;
            capacity(filled ? segments : segments * 2);
            function vertex(index, distance) {
                const angle = start % (2 * Math.PI) + sweep * index / segments;
                const u = distance * Math.sin(angle) / aspect, v = distance * Math.cos(angle);
                if (screen) return screenPoint({x:x+u,y:y-v});
                if (plane === "xz") return worldPoint({x:x+u,y,z:z-v});
                if (plane === "xy") return worldPoint({x:x+u,y:y+v,z});
                return worldPoint({x,y:y+v,z:z+u});
            }
            const triangles = [];
            let outer = vertex(0, radius), inner = vertex(0, radius - thickness);
            for (let i = 1; i <= segments; ++i) {
                const index = i === segments && Math.abs(sweep) === 2 * Math.PI ? 0 : i;
                const nextOuter = vertex(index, radius), nextInner = vertex(index, radius - thickness);
                triangles.push([...inner, ...outer, ...nextOuter]);
                if (!filled) triangles.push([...inner, ...nextOuter, ...nextInner]);
                inner = nextInner;
                outer = nextOuter;
            }
            return add(triangles, color, 1, space);
        }
        const batch = Object.freeze({
            line, triangle, quad, rect, strokeRect,
            box: (lo,hi,color="#ffffff",width=2) => cuboid(lo,hi,false,color,width),
            solidBox: (lo,hi,color) => cuboid(lo,hi,true,color,1),
            ring: (center,radius,color="#ffffff",width=2,segments=24) => circle(center,radius,color,width,segments,false),
            disk: (center,radius,color,segments=24) => circle(center,radius,color,1,segments,true),
            path: path.bind(null, "world"), mesh: mesh.bind(null, "world"),
            dashedLine: dashed.bind(null, "world"), quadraticCurve: quadratic.bind(null, "world"), arc: arc.bind(null, "world"),
            screenLine(a,b,color="#ffffff",width=2) {
                return add([[...screenPoint(a),...screenPoint(b)]], color, width);
            },
            screenTriangle(a,b,c,color) {
                const end = c ? screenPoint(c) : [0,0];
                return add([[...screenPoint(a),...screenPoint(b),...end]], color, 1);
            },
            screenPath: path.bind(null, "screen"), screenMesh: mesh.bind(null, "screen"),
            screenDashedLine: dashed.bind(null, "screen"), screenQuadraticCurve: quadratic.bind(null, "screen"),
            screenArc: arc.bind(null, "screen"),
            count: () => drawing.length,
            present: (ms = 1000) => drawingPublisher.publish(world, drawing, ms, anchor)
        });
        return batch;
    }
    const draw = {view: drawingView, begin: source => beginDrawing(visualWorldRevision(source)), entities: entities.snapshot,
        mesh: createMesh, clear: drawingPublisher.clear, followPlayer: () => beginDrawing(visualWorldRevision(), "player"),
        followEntity(handle) {
            const world = visualWorldRevision();
            return beginDrawing(world, entityAnchor(handle, world));
        },
        outline(handle, {color = "#ffffff", width = 2, ms = 1000} = {}) {
            const world = visualWorldRevision();
            const anchor = entityAnchor(handle, world);
            if (!handle.bounds) throw TypeError("entity handle has no bounds");
            return beginDrawing(world, anchor).box(handle.bounds.min, handle.bounds.max, color, width).present(ms);
        }};
)JS"
