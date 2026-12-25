R"JS(
    const audioHandles = new WeakMap();
    function audioFlag(value) {
        if (typeof value !== "boolean") throw TypeError("expected an audio flag");
        return Number(value);
    }
    function checkTimeUnit(unit) {
        if (unit !== 1) throw RangeError("script audio uses milliseconds");
    }
    function makeSound(source, mode) {
        const binary = typeof source !== "string";
        const record = api.scriptMediaCreate(binary ? hex(source) : source, Number(binary), mode);
        const sound = Object.freeze({
            getName: () => record.name,
            getLength(unit = 1) {
                checkTimeUnit(unit);
                return record.duration;
            },
            release() {
                if (!audioHandles.has(sound)) return;
                api.scriptMediaRelease(record.id);
                audioHandles.delete(sound);
            }
        });
        audioHandles.set(sound, record.id);
        return sound;
    }
    class System {
        createSound(source, mode = 0) { return makeSound(source, mode); }
        createStream(source, mode = 0) { return makeSound(source, mode); }
        playSound(sound, paused = false) {
            if (!audioHandles.has(sound)) throw TypeError("expected a live script audio sound");
            const id = api.scriptMediaPlay(audioHandles.get(sound), audioFlag(paused));
            return Object.freeze({
                isPlaying: () => api.scriptMediaIsPlaying(id),
                stop() { api.scriptMediaStop(id); },
                getMute: () => api.scriptMediaGetMute(id),
                setMute(muted) { api.scriptMediaSetMute(id, audioFlag(muted)); },
                getVolume: () => api.scriptMediaGetVolume(id),
                setVolume(gain) { api.scriptMediaSetVolume(id, gain); },
                getPaused: () => api.scriptMediaGetPaused(id),
                setPaused(value) { api.scriptMediaSetPaused(id, audioFlag(value)); },
                getPosition(unit = 1) {
                    checkTimeUnit(unit);
                    return api.scriptMediaGetPosition(id);
                },
                setPosition(value, unit = 1) {
                    checkTimeUnit(unit);
                    api.scriptMediaSetPosition(id, value);
                }
            });
        }
    }
    const media = {System};
)JS"
