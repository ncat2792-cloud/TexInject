#include "SoundEventObserver.h"
#include "HookManager.h"
#include "Signatures.h"
#include <cassert>

namespace infinite::game {
namespace {

std::atomic<SoundEventObserver*> active{nullptr};
constexpr float percentScale = 100.0f;

}

void SoundEventObserver::install(Signatures& signatures, HookManager& hooks) {
    if (ready()) return;
    const uintptr_t play3D = signatures.resolve("SoundEngine_play3D");
    const uintptr_t play2D = signatures.resolve("SoundEngine_play2D");
    SoundEventObserver* expected = nullptr;
    if (!active.compare_exchange_strong(expected, this, std::memory_order_acq_rel) && expected != this)
        throw Error("hook_conflict", "声音观察入口已有其他所有者");
    hooks.install(play3D, reinterpret_cast<void*>(&SoundEventObserver::hook3D),
        reinterpret_cast<void**>(&original3D));
    hooks.install(play2D, reinterpret_cast<void*>(&SoundEventObserver::hook2D),
        reinterpret_cast<void**>(&original2D));
    {
        std::lock_guard lock(mutex);
        failure.clear();
    }
    installed.store(true, std::memory_order_release);
}

void SoundEventObserver::failed(const Error& error) {
    std::lock_guard lock(mutex);
    failure = error.what();
}

void SoundEventObserver::setWorld(uint64_t world) {
    worldRevision.store(world, std::memory_order_release);
    history.selectWorld(world);
}

void SoundEventObserver::setListener(std::optional<SoundHistory::Listener> value) {
    std::lock_guard lock(mutex);
    listener = value;
}

void SoundEventObserver::reset(bool session) {
    history.clear();
    if (!session) return;
    std::lock_guard lock(mutex);
    subtitlesEnabled = false;
    compassEnabled = false;
    shapingEnabled = false;
}

Json SoundEventObserver::status(Kind kind, uint64_t) const {
    if (kind == Kind::Spatial) return spatialAudio.status(spatialReady());
    std::lock_guard lock(mutex);
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "ready", ready());
    bool current = shapingEnabled;
    if (kind == Kind::Subtitles) current = subtitlesEnabled;
    if (kind == Kind::Compass) current = compassEnabled;
    cJSON_AddBoolToObject(result.get(), "enabled", current);
    setString(result.get(), "reason", failure);
    cJSON_AddNumberToObject(result.get(), "rejectedNames", static_cast<double>(rejectedNames));
    if (kind == Kind::Shaping) {
        cJSON_AddNumberToObject(result.get(), ambient.key, shapingSettings.ambientPercent);
        cJSON_AddNumberToObject(result.get(), mob.key, shapingSettings.mobPercent);
        cJSON_AddNumberToObject(result.get(), interface.key, shapingSettings.interfacePercent);
        cJSON_AddNumberToObject(result.get(), combat.key, shapingSettings.combatPercent);
        cJSON_AddNumberToObject(result.get(), pitch.key, shapingSettings.pitchPercent);
    }
    return result;
}

bool SoundEventObserver::spatialReady() const {
    std::lock_guard lock(mutex);
    return ready() && listener.has_value();
}

bool SoundEventObserver::enabled(Kind kind) const {
    if (kind == Kind::Spatial) return spatialAudio.enabled();
    std::lock_guard lock(mutex);
    if (kind == Kind::Subtitles) return subtitlesEnabled;
    if (kind == Kind::Compass) return compassEnabled;
    return shapingEnabled;
}
Json SoundEventObserver::setEnabled(Kind kind, bool next) {
    if (kind == Kind::Spatial) return spatialAudio.setEnabled(spatialReady(), next);
    if (next && !ready()) throw Error("feature_unavailable", "声音观察 Hook 不可用");
    {
        std::lock_guard lock(mutex);
        if (kind == Kind::Subtitles) subtitlesEnabled = next;
        if (kind == Kind::Compass) compassEnabled = next;
        if (kind == Kind::Shaping) shapingEnabled = next;
    }
    return status(kind, worldRevision.load(std::memory_order_acquire));
}

Json SoundEventObserver::toggle(Kind kind) {
    if (kind == Kind::Spatial) return spatialAudio.toggle(spatialReady());
    bool next = false;
    {
        std::lock_guard lock(mutex);
        if (kind == Kind::Subtitles) next = !subtitlesEnabled;
        if (kind == Kind::Compass) next = !compassEnabled;
        if (kind == Kind::Shaping) next = !shapingEnabled;
        if (next && !ready()) throw Error("feature_unavailable", "声音观察 Hook 不可用");
        if (kind == Kind::Subtitles) subtitlesEnabled = next;
        if (kind == Kind::Compass) compassEnabled = next;
        if (kind == Kind::Shaping) shapingEnabled = next;
    }
    return status(kind, worldRevision.load(std::memory_order_acquire));
}

int SoundEventObserver::setting(const cJSON& request, const Field& field) {
    const int64_t value = integerField(&request, field.key);
    if (value < field.minimum || value > field.maximum)
        throw Error("invalid_argument", std::string(field.label) + " 超出允许范围");
    return static_cast<int>(value);
}

Json SoundEventObserver::configureShaping(const cJSON& request) {
    const Shaping next{setting(request, ambient), setting(request, mob), setting(request, interface),
        setting(request, combat), setting(request, pitch)};
    {
        std::lock_guard lock(mutex);
        shapingSettings = next;
    }
    return status(Kind::Shaping, worldRevision.load(std::memory_order_acquire));
}

Json SoundEventObserver::configureSpatial(const cJSON& request) {
    spatialAudio.configure(request);
    return spatialAudio.status(ready());
}

Json SoundEventObserver::recent(uint64_t world) const {
    Json result = history.recent(world, Clock::now());
    std::lock_guard lock(mutex);
    cJSON_AddBoolToObject(result.get(), "ready", ready());
    setString(result.get(), "reason", failure);
    return result;
}

Json SoundEventObserver::events(uint64_t world, std::string_view expectedWorld, std::string_view cursor) {
    return eventStream.read(world, expectedWorld, cursor);
}

Json SoundEventObserver::subtitles(uint64_t world, const std::optional<SoundHistory::Listener>& listener) const {
    Json result = history.subtitles(world, listener ? &*listener : nullptr, Clock::now(), 64.0f);
    std::lock_guard lock(mutex);
    cJSON_AddBoolToObject(result.get(), "ready", ready());
    return result;
}

Json SoundEventObserver::compass(uint64_t world, const SoundHistory::Listener& listener) const {
    Json result = history.compass(world, listener, Clock::now(), 64.0f);
    cJSON_AddBoolToObject(result.get(), "ready", ready());
    return result;
}

SoundEventObserver::Applied SoundEventObserver::shape(std::string_view name, bool spatial,
    const std::array<float, 3>* position, float volume, float pitchValue) const {
    Applied result{volume, pitchValue};
    std::optional<SoundHistory::Listener> current;
    {
        std::lock_guard lock(mutex);
        if (shapingEnabled) {
            const SoundHistory::Category category = SoundHistory::classify(name);
            int percent = shapingSettings.ambientPercent;
            if (category == SoundHistory::Category::Mob) percent = shapingSettings.mobPercent;
            if (category == SoundHistory::Category::Interaction) percent = shapingSettings.interfacePercent;
            if (category == SoundHistory::Category::Combat) percent = shapingSettings.combatPercent;
            result.volume *= static_cast<float>(percent) / percentScale;
            result.pitch *= static_cast<float>(shapingSettings.pitchPercent) / percentScale;
        }
        if (spatial) current = listener;
    }
    if (current && position) result.volume = spatialAudio.apply(current, *position, result.volume);
    return result;
}

void SoundEventObserver::observe(std::string_view name, bool spatial, std::array<float, 3> position,
    float volume, float pitchValue) {
    const uint64_t world = worldRevision.load(std::memory_order_acquire);
    if (history.record(world, name, spatial, position, volume, pitchValue, Clock::now())) {
        Json fields = object();
        setString(fields.get(), "name", std::string(name));
        cJSON_AddBoolToObject(fields.get(), "spatial", spatial);
        cJSON_AddNumberToObject(fields.get(), "x", position[0]);
        cJSON_AddNumberToObject(fields.get(), "y", position[1]);
        cJSON_AddNumberToObject(fields.get(), "z", position[2]);
        cJSON_AddNumberToObject(fields.get(), "volume", volume);
        cJSON_AddNumberToObject(fields.get(), "pitch", pitchValue);
        eventStream.record(world, std::move(fields));
        return;
    }
    std::lock_guard lock(mutex);
    ++rejectedNames;
}

int32_t SoundEventObserver::hook3D(void* engine, const std::string* name, const Vec3* position, float volume,
    float pitch) {
    SoundEventObserver* owner = active.load(std::memory_order_acquire);
    assert(owner != nullptr && name != nullptr && position != nullptr);
    const Play3D original = __atomic_load_n(&owner->original3D, __ATOMIC_ACQUIRE);
    const std::string_view sound(name->data(), name->size());
    const std::array<float, 3> point{position->x, position->y, position->z};
    const Applied applied = owner->shape(sound, true, &point, volume, pitch);
    const int32_t result = original(engine, name, position, applied.volume, applied.pitch);
    if (result >= 0) owner->observe(sound, true, {position->x, position->y, position->z}, applied.volume, applied.pitch);
    return result;
}

int32_t SoundEventObserver::hook2D(void* engine, const std::string* name, float volume, float pitch) {
    SoundEventObserver* owner = active.load(std::memory_order_acquire);
    assert(owner != nullptr && name != nullptr);
    const Play2D original = __atomic_load_n(&owner->original2D, __ATOMIC_ACQUIRE);
    const std::string_view sound(name->data(), name->size());
    const Applied applied = owner->shape(sound, false, nullptr, volume, pitch);
    const int32_t result = original(engine, name, applied.volume, applied.pitch);
    if (result >= 0) owner->observe(sound, false, {0, 0, 0}, applied.volume, applied.pitch);
    return result;
}

}



