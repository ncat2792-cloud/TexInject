R"JS(
    const nbt = (() => {
        const maxBytes = 49152;
        const numeric = {
            1: [1, "Int8"], 2: [2, "Int16"], 3: [4, "Int32"],
            4: [8, "BigInt64"], 5: [4, "Float32"], 6: [8, "Float64"]
        };
        const arrays = {
            7: {type: 1, constructor: Int8Array, prefix: "B", suffix: "b"},
            11: {type: 3, constructor: Int32Array, prefix: "I", suffix: ""},
            12: {type: 4, constructor: BigInt64Array, prefix: "L", suffix: "L"}
        };
        const tag = (type, value) => ({type, value});
        const typeId = (value, minimum = 1) => integer(value, minimum, 12);
        function visits() {
            let count = 0;
            return depth => {
                if (depth > 32 || ++count > 4096) throw RangeError("NBT nesting or tag limit exceeded");
            };
        }
        function integral(type, value) {
            if (type === 4) {
                bigint(value);
                return value;
            }
            const bound = 2 ** (numeric[type][0] * 8 - 1);
            return integer(value, -bound, bound - 1);
        }
        function field(fields, name, value) {
            if (Object.hasOwn(fields, name)) throw TypeError("duplicate NBT name");
            fields[name] = value;
        }
        function read(source) {
            const bytes = bytesOf(source);
            if (bytes.length > maxBytes) throw RangeError("NBT exceeds 48 KiB");
            const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
            const visit = visits();
            let position = 0;
            function take(size) {
                if (size > bytes.length - position) throw RangeError("truncated NBT");
                const start = position;
                position += size;
                return start;
            }
            const number = type => view["get" + numeric[type][1]](take(numeric[type][0]), true);
            const byte = () => view.getUint8(take(1));
            function string() {
                const size = view.getUint16(take(2), true);
                const start = take(size);
                return decodeURIComponent(hex(bytes.subarray(start, start + size)).replace(/../g, "%$&"));
            }
            function length(width) {
                const count = number(3);
                if (count < 0 || count > (bytes.length - position) / width) throw RangeError("invalid NBT length");
                return count;
            }
            function payload(type, depth) {
                visit(depth);
                if (type <= 6) {
                    const start = position;
                    const result = tag(type, number(type));
                    if (Number.isNaN(result.value)) result.nanBits = type === 5 ? view.getUint32(start, true) : view.getBigUint64(start, true);
                    return result;
                }
                if (type === 8) return tag(type, string());
                if (type === 9) {
                    const elementType = typeId(byte(), 0);
                    const count = length(1);
                    if (count > 4096 || (elementType === 0 && count > 0)) throw RangeError("invalid NBT list");
                    const value = Array.from({length: count}, () => payload(elementType, depth + 1));
                    return {type, elementType, value};
                }
                if (type === 10) {
                    const value = Object.create(null);
                    for (let child = byte(); child !== 0; child = byte()) {
                        typeId(child);
                        field(value, string(), payload(child, depth + 1));
                    }
                    return tag(type, value);
                }
                const spec = arrays[type];
                const count = length(numeric[spec.type][0]);
                const value = new spec.constructor(count);
                for (let i = 0; i < count; i++) value[i] = number(spec.type);
                return tag(type, value);
            }
            if (byte() !== 10) throw TypeError("expected named little-endian compound");
            const name = string();
            const root = {...payload(10, 0), name};
            if (position !== bytes.length) throw TypeError("trailing NBT bytes");
            return root;
        }
        function write(root) {
            if (root?.type !== 10 || typeof root.name !== "string") throw TypeError("expected named NBT compound");
            const buffer = new ArrayBuffer(maxBytes);
            const bytes = new Uint8Array(buffer);
            const view = new DataView(buffer);
            const visit = visits();
            let position = 0;
            function reserve(size) {
                if (size > maxBytes - position) throw RangeError("NBT exceeds 48 KiB");
                const start = position;
                position += size;
                return start;
            }
            const number = (type, value) => view["set" + numeric[type][1]](reserve(numeric[type][0]), value, true);
            const byte = value => view.setUint8(reserve(1), value);
            function string(value) {
                if (typeof value !== "string") throw TypeError("expected NBT string");
                const data = new Uint8Array(unhex(utf8Hex(value)));
                const start = reserve(2 + data.length);
                view.setUint16(start, data.length, true);
                bytes.set(data, start + 2);
            }
            function decimal(node) {
                const {type, value, nanBits} = node;
                if (typeof value !== "number") throw TypeError("expected NBT decimal");
                if (nanBits === undefined) {
                    if (type === 5 && Number.isFinite(value) && !Number.isFinite(Math.fround(value))) throw RangeError("NBT float overflow");
                    number(type, value);
                    return;
                }
                if (!Number.isNaN(value)) throw TypeError("NaN bits require a NaN value");
                if (type === 5) {
                    integer(nanBits, 0, 0xffffffff);
                    if ((nanBits & 0x7f800000) !== 0x7f800000 || !(nanBits & 0x7fffff)) throw TypeError("invalid float NaN bits");
                    view.setUint32(reserve(4), nanBits, true);
                } else {
                    if (typeof nanBits !== "bigint" || nanBits < 0n || nanBits > 0xffffffffffffffffn ||
                        (nanBits & 0x7ff0000000000000n) !== 0x7ff0000000000000n || !(nanBits & 0xfffffffffffffn)) throw TypeError("invalid double NaN bits");
                    view.setBigUint64(reserve(8), nanBits, true);
                }
            }
            function payload(node, depth) {
                visit(depth);
                const type = typeId(node?.type);
                const value = node.value;
                if (type <= 4) { number(type, integral(type, value)); return; }
                if (type <= 6) { decimal(node); return; }
                if (type === 8) { string(value); return; }
                if (type === 9) {
                    const elementType = typeId(node.elementType, 0);
                    if (!Array.isArray(value) || value.length > 4096 || (elementType === 0 && value.length > 0)) throw TypeError("invalid NBT list");
                    byte(elementType);
                    number(3, value.length);
                    for (const child of value) {
                        if (child?.type !== elementType) throw TypeError("mixed NBT list types");
                        payload(child, depth + 1);
                    }
                    return;
                }
                if (type === 10) {
                    if (!value || typeof value !== "object" || Array.isArray(value) || ArrayBuffer.isView(value)) throw TypeError("expected NBT compound fields");
                    for (const name of Object.keys(value)) {
                        const child = value[name];
                        byte(typeId(child?.type));
                        string(name);
                        payload(child, depth + 1);
                    }
                    byte(0);
                    return;
                }
                const spec = arrays[type];
                if (!Array.isArray(value) && !(value instanceof spec.constructor)) throw TypeError("expected NBT array");
                number(3, value.length);
                const [width, method] = numeric[spec.type];
                const start = reserve(value.length * width);
                for (let i = 0; i < value.length; i++) view["set" + method](start + i * width, integral(spec.type, value[i]), true);
            }
            byte(10);
            string(root.name);
            payload(root, 0);
            return buffer.slice(0, position);
        }
        function parse(text) {
            if (text.length > 524288) throw RangeError("Mojangson exceeds 512 KiB");
            const visit = visits();
            let position = 0;
            function peek() {
                while (/[ \t\r\n]/.test(text[position] || "x")) position++;
                return text[position];
            }
            function accept(character) {
                if (peek() !== character) return false;
                position++;
                return true;
            }
            function expect(character) {
                if (!accept(character)) throw SyntaxError("expected " + character + " in Mojangson");
            }
            function token() {
                peek();
                const start = position;
                while (position < text.length && /[A-Za-z0-9_.+-]/.test(text[position])) position++;
                if (position === start) throw SyntaxError("expected Mojangson token");
                return text.slice(start, position);
            }
            function string() {
                const quote = peek();
                if (quote !== '"' && quote !== "'") return token();
                position++;
                const parts = [];
                let start = position;
                while (position < text.length) {
                    const character = text[position++];
                    if (character === quote) return parts.concat(text.slice(start, position - 1)).join("");
                    if (character === "\\") {
                        const escaped = text[position++];
                        if (escaped !== quote && escaped !== "\\") throw SyntaxError("invalid Mojangson escape");
                        parts.push(text.slice(start, position - 2), escaped);
                        start = position;
                    }
                }
                throw SyntaxError("unterminated Mojangson string");
            }
            function scalar() {
                const word = token();
                if (/^(true|false)$/i.test(word)) return tag(1, word.toLowerCase() === "true" ? 1 : 0);
                const int = /^([+-]?\d+)([bsl])?$/i.exec(word);
                if (int) {
                    const type = {b: 1, s: 2, l: 4}[int[2]?.toLowerCase()] || 3;
                    const digits = int[1].replace(/^([+-]?)0+(?=\d)/, "$1");
                    if (digits.length > 20) throw RangeError("NBT integer overflow");
                    return tag(type, integral(type, type === 4 ? BigInt(digits) : Number(digits)));
                }
                const decimal = /^([+-]?(?:\d+(?:\.\d*)?|\.\d+)(?:e[+-]?\d+)?)([fd])?$/i.exec(word);
                if (!decimal) return tag(8, word);
                const type = decimal[2]?.toLowerCase() === "f" ? 5 : 6;
                const value = type === 5 ? Math.fround(Number(decimal[1])) : Number(decimal[1]);
                if (!Number.isFinite(value)) throw RangeError("NBT decimal overflow");
                return tag(type, value);
            }
            function sequence(end, append) {
                while (!accept(end)) {
                    append();
                    if (accept(end)) return;
                    expect(",");
                }
            }
            function payload(depth) {
                visit(depth);
                if (accept("{")) {
                    const value = Object.create(null);
                    sequence("}", () => {
                        const name = string();
                        expect(":");
                        field(value, name, payload(depth + 1));
                    });
                    return tag(10, value);
                }
                if (accept("[")) {
                    peek();
                    const prefix = /^([BIL])[ \t\r\n]*;/i.exec(text.slice(position));
                    if (prefix) {
                        position += prefix[0].length;
                        const type = {B: 7, I: 11, L: 12}[prefix[1].toUpperCase()];
                        const spec = arrays[type];
                        const value = [];
                        sequence("]", () => {
                            const child = scalar();
                            if (child.type !== spec.type) throw TypeError("wrong NBT array element type");
                            if (value.length >= maxBytes / numeric[spec.type][0]) throw RangeError("NBT array exceeds 48 KiB");
                            value.push(child.value);
                        });
                        return tag(type, value);
                    }
                    const value = [];
                    let elementType = 0;
                    sequence("]", () => {
                        const child = payload(depth + 1);
                        if (elementType === 0) elementType = child.type;
                        if (child.type !== elementType) throw TypeError("mixed NBT list types");
                        value.push(child);
                    });
                    return {type: 9, elementType, value};
                }
                const character = peek();
                return character === '"' || character === "'" ? tag(8, string()) : scalar();
            }
            const root = payload(0);
            if (root.type !== 10 || peek() !== undefined) throw SyntaxError("expected one Mojangson compound");
            return {...root, name: ""};
        }
        function mojangson(node) {
            const {type, value} = node;
            const quote = text => '"' + text.replace(/["\\]/g, "\\$&") + '"';
            if (type <= 4) return String(value) + ({1: "b", 2: "s", 3: "", 4: "L"}[type]);
            if (type <= 6) {
                if (!Number.isFinite(value)) throw RangeError("non-finite NBT requires typed or object format");
                return (Object.is(value, -0) ? "-0" : String(value)) + (type === 5 ? "f" : "d");
            }
            if (type === 8) return quote(value);
            if (type === 9) return "[" + value.map(mojangson).join(",") + "]";
            if (type === 10) return "{" + Object.entries(value).map(([name, child]) => quote(name) + ":" + mojangson(child)).join(",") + "}";
            const spec = arrays[type];
            return "[" + spec.prefix + ";" + Array.from(value, item => String(item) + spec.suffix).join(",") + "]";
        }
        function object(node) {
            if (node.type === 9) return node.value.map(object);
            if (node.type !== 10) return node.value;
            const value = Object.create(null);
            for (const [name, child] of Object.entries(node.value)) value[name] = object(child);
            return value;
        }
        function decode(bytes, format = "mojangson") {
            if (!["mojangson", "typed", "object"].includes(format)) throw TypeError("unsupported NBT format");
            const root = read(bytes);
            return format === "typed" ? root : format === "object" ? object(root) : mojangson(root);
        }
        return {
            encode: data => write(typeof data === "string" ? parse(data) : data),
            decode,
            loadData: (path, format = "mojangson") => decode(fs.read(path, "binary"), format),
            saveToFile(path, nbtData) {
                if (typeof nbtData !== "string") throw TypeError("expected Mojangson text");
                fs.write(path, write(parse(nbtData)));
            }
        };
    })();
)JS"
