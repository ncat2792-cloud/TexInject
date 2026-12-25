#include "WorldSession.h"
#include "core/Json.h"
#include "generated/Layout.h"
#include "platform/crypto/Crypto.h"
#include <algorithm>

namespace infinite::game {
namespace {
WorldSession* world = nullptr;
struct PathContext { uint64_t launch; std::string id; };
thread_local PathContext* pathContext = nullptr;

bool validId(std::string_view id) {
    return !id.empty() && id.size() <= 512 && id != "." && id != ".." &&
        std::none_of(id.begin(), id.end(), [](unsigned char c) { return c < 32 || c == 127 || c == '/' || c == '\\'; });
}

bool validPath(std::string_view path, std::string_view id) {
    if (path.empty() || path.size() > 1024 || path.front() != '/' ||
        !path.ends_with(std::string("/") + std::string(id))) return false;
    bool worlds = false;
    for (size_t start = 1; start < path.size();) {
        const auto slash = path.find('/', start);
        const auto part = path.substr(start, slash == path.npos ? path.size() - start : slash - start);
        if (part.empty() || part == "." || part == ".." ||
            std::any_of(part.begin(), part.end(), [](unsigned char c) { return c < 32 || c == 127 || c == '\\'; })) return false;
        worlds = worlds || part == "minecraftWorlds";
        if (slash == path.npos) break;
        start = slash + 1;
    }
    return worlds;
}

bool remoteKind(int kind) { return kind == 10 || kind == 11 || kind == 100; }

std::string engineText(uintptr_t address) {
    return std::string(stringView(field<EngineString>(reinterpret_cast<void*>(address), 0)));
}

uintptr_t openHook(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3, uintptr_t a4,
    uintptr_t a5, uintptr_t a6, uintptr_t a7, uintptr_t a8) {
    return world->open(a0, a1, a2, a3, a4, a5, a6, a7, a8);
}
uintptr_t identityHook(uintptr_t level, uintptr_t identity) { return world->identify(level, identity); }
int receiveHook(void* connection, EngineString& packet, void* sender, uint64_t context) {
    return world->receive(connection, packet, sender, context);
}
EngineString pathHook(uintptr_t id) { return world->path(id); }
}

void WorldSession::install(Signatures& signatures, HookManager& hooks) {
    if (ready()) return;
    const auto bootstrap = signatures.resolve("NativeWorldIdentity_openBootstrap");
    const auto setter = signatures.resolve("Level_setNativeLocalIdentity");
    const auto receive = signatures.resolve("newReceivePacket_Hook");
    stringInit = signatures.resolve("ResourceSource_StringInit");
    const auto releasePlt = signatures.image().branch(
        signatures.resolve("ResourceSource_DirectoryDestroy") + abi::ResourceSource_directoryReleaseCall);
    if (signatures.image().instruction(releasePlt + 12) != 0xd61f0220U)
        throw Error("game_signature", "游戏字符串释放导入已变化");
    stringRelease = signatures.image().pointer(signatures.image().pageAddress(releasePlt, releasePlt + 4));
    setterInstruction = signatures.image().instruction(setter);
    for (const auto& [name, id] : {
        std::pair{"Packet_sessionDisconnectIdGetter", 5U},
        {"Packet_sessionStartGameIdGetter", 11U},
        {"Packet_sessionChangeDimensionIdGetter", 61U}}) {
        const auto getter = signatures.resolve(name);
        if (signatures.image().instruction(getter) != (0x52800000U | id << 5U) ||
            signatures.image().instruction(getter + 4) != 0xd65f03c0U)
            throw Error("game_signature", "世界生命周期包类型已变化");
    }
    world = this;
    hooks.install(bootstrap, reinterpret_cast<void*>(openHook), &openOriginal);
    hooks.install(setter, reinterpret_cast<void*>(identityHook), &identityOriginal);
    hooks.install(receive, reinterpret_cast<void*>(receiveHook), &receiveOriginal);
    installed.store(true, std::memory_order_release);
}

void WorldSession::installIdentity(Signatures& signatures, HookManager& hooks, GameClient& access) {
    if (identityReady()) return;
    access.install(signatures);
    const auto resolver = signatures.resolve("NativeWorldIdentity_resolveLocalPath");
    actorLevel = signatures.resolve("Actor_getLevel");
    actorDimension = signatures.resolve("Actor_getDimension");
    dimensionId = signatures.resolve("Dimension_climateIdGetter");
    controller = signatures.resolve("WorldRemote_controller");
    controllerGuard = signatures.resolve("WorldRemote_guard");
    gameContext = signatures.resolve("WorldRemote_context");
    const auto& image = signatures.image();
    const auto bootstrap = signatures.resolve("NativeWorldIdentity_openBootstrap");
    if (image.branch(bootstrap + abi::WorldRemote_bootstrapIdCall) != signatures.resolve("WorldRemote_idSetter") ||
        image.branch(bootstrap + abi::WorldRemote_bootstrapKindCall) != signatures.resolve("WorldRemote_kindSetter"))
        throw Error("game_signature", "远端世界身份调用关系已变化");
    signatures.resolve("Level_nativeLocalIdentityWitness");
    // The matched setter/getters prove these shared object layouts once at startup.
    const uint32_t setterWord = setterInstruction
        ? setterInstruction
        : image.instruction(signatures.resolve("Level_setNativeLocalIdentity"));
    if (setterWord != 0x91142000U ||
        image.instruction(actorLevel) != 0xf9412800U || image.instruction(dimensionId) != 0xb9415800U)
        throw Error("game_signature", "世界身份字段布局已变化");
    clients = &access;
    hooks.install(resolver, reinterpret_cast<void*>(pathHook), &pathOriginal);
    identityInstalled.store(true, std::memory_order_release);
}

void WorldSession::syncPendingReady() {
    const bool ready = launching && launching->finished && launching->started;
    pendingReady.store(ready, std::memory_order_release);
}

void WorldSession::changed() {
    std::lock_guard lock(identityState);
    launching.reset();
    active.reset();
    syncPendingReady();
    ++launchNumber;
    serial.fetch_add(1, std::memory_order_acq_rel);
}

bool WorldSession::pending(Time now) {
    if (launching && now - launching->created > std::chrono::minutes(3)) {
        launching.reset();
        syncPendingReady();
    }
    return launching.has_value();
}

std::optional<WorldSession::Identity> WorldSession::controllerIdentity() const {
    if (!(field<uint8_t>(reinterpret_cast<void*>(controllerGuard), 0) & 1)) return {};
    const auto kind = field<int32_t>(reinterpret_cast<void*>(controller), abi::WorldRemote_kindOffset);
    if (!remoteKind(kind)) return {};
    auto id = engineText(controller + abi::WorldRemote_gameIdOffset);
    if (!validId(id)) return {};
    return Identity{std::move(id), {}, kind, nullptr};
}

std::optional<WorldSession::Tokens> WorldSession::beforeLaunch() const {
    if (!(field<uint8_t>(reinterpret_cast<void*>(controllerGuard), 0) & 1)) return {};
    auto* game = reinterpret_cast<void*(*)(uintptr_t)>(gameContext)(controller);
    if (!game) return Tokens{};
    auto* client = clients->primary(game);
    if (!client) return {};
    auto* player = clients->player(client);
    auto* level = player ? reinterpret_cast<void*(*)(void*)>(actorLevel)(player) : nullptr;
    if (player && !level) return {};
    return Tokens{player, level};
}

uintptr_t WorldSession::begin(uintptr_t id, uintptr_t options) {
    uint64_t launch;
    {
        std::lock_guard lock(identityState);
        launching.reset();
        active.reset();
        syncPendingReady();
        launch = ++launchNumber;
        serial.fetch_add(1, std::memory_order_acq_rel);
    }
    if (!identityReady()) return launch;
    const auto present = field<uint8_t>(reinterpret_cast<void*>(options), abi::WorldRemote_optionsPresentOffset);
    if (present > 1) return launch;
    const auto kind = present == 0 ? 0 : field<int32_t>(reinterpret_cast<void*>(options), abi::WorldRemote_optionsKindOffset);
    Identity identity;
    Tokens before;
    if (kind == 0 || kind == 1 || kind == 3) {
        if (field<uint8_t>(reinterpret_cast<void*>(id), 24) != 1) return launch;
        identity = {engineText(id), {}, kind, nullptr};
    } else if (present == 1 && remoteKind(kind)) {
        identity = {engineText(options + abi::WorldRemote_optionsIdOffset), {}, kind, nullptr};
        const auto previous = beforeLaunch();
        if (!previous) return launch;
        before = *previous;
    } else return launch;
    if (!validId(identity.id)) return launch;
    std::lock_guard lock(identityState);
    if (launch == launchNumber) {
        launching = Launch{std::move(identity), before, std::chrono::steady_clock::now()};
        syncPendingReady();
    }
    return launch;
}

void WorldSession::finish(uint64_t launch, bool success) {
    std::lock_guard lock(identityState);
    if (launch != launchNumber || !pending(std::chrono::steady_clock::now())) return;
    if (success) launching->finished = true;
    else launching.reset();
    syncPendingReady();
}

uintptr_t WorldSession::open(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3, uintptr_t a4,
    uintptr_t a5, uintptr_t a6, uintptr_t a7, uintptr_t a8) {
    const auto launch = begin(a0, a7);
    PathContext context{launch, {}};
    {
        std::lock_guard lock(identityState);
        if (launch == launchNumber && launching && !remoteKind(launching->identity.kind)) context.id = launching->identity.id;
    }
    struct Scope {
        PathContext* previous = pathContext;
        explicit Scope(PathContext* context) { pathContext = context; }
        ~Scope() { pathContext = previous; }
    } scope(context.id.empty() ? nullptr : &context);
    using Function = uintptr_t(*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t,
        uintptr_t, uintptr_t, uintptr_t, uintptr_t);
    const auto result = reinterpret_cast<Function>(__atomic_load_n(&openOriginal, __ATOMIC_ACQUIRE))(
        a0, a1, a2, a3, a4, a5, a6, a7, a8);
    finish(launch, result != 0);
    return result;
}

EngineString WorldSession::path(uintptr_t id) {
    auto result = reinterpret_cast<EngineString(*)(uintptr_t)>(
        __atomic_load_n(&pathOriginal, __ATOMIC_ACQUIRE))(id);
    if (!pathContext) return result;
    const auto input = engineText(id);
    const auto path = stringView(result);
    std::lock_guard lock(identityState);
    if (pathContext->launch != launchNumber || !pending(std::chrono::steady_clock::now())) return result;
    if (input != pathContext->id || !validPath(path, input) ||
        (!launching->identity.path.empty() && launching->identity.path != path)) {
        launching.reset();
        syncPendingReady();
    } else launching->identity.path = path;
    return result;
}

uintptr_t WorldSession::identify(uintptr_t level, uintptr_t identity) {
    const auto result = reinterpret_cast<uintptr_t(*)(uintptr_t, uintptr_t)>(
        __atomic_load_n(&identityOriginal, __ATOMIC_ACQUIRE))(level, identity);
    std::lock_guard lock(identityState);
    serial.fetch_add(1, std::memory_order_acq_rel);
    if (!identityReady()) return result;
    const auto liveId = engineText(level + abi::WorldIdentity_levelIdOffset);
    if (active && active->level == reinterpret_cast<void*>(level) && active->id != liveId) active.reset();
    if (pending(std::chrono::steady_clock::now()) && !remoteKind(launching->identity.kind) && launching->identity.id == liveId) {
        const auto candidate = reinterpret_cast<void*>(level);
        auto& levels = launching->levels;
        if (std::find(levels.begin(), levels.end(), candidate) == levels.end()) {
            const auto slot = std::find(levels.begin(), levels.end(), nullptr);
            if (slot == levels.end()) {
                launching.reset();
                syncPendingReady();
            } else *slot = candidate;
        }
    }
    return result;
}

bool WorldSession::matchesConnection(uint64_t generation, const void* connection) {
    std::lock_guard lock(identityState);
    return revision() == generation && active && active->connection == connection;
}

std::optional<uint64_t> WorldSession::connectionGeneration(uint64_t generation) {
    std::lock_guard lock(identityState);
    if (revision() != generation || !active) return std::nullopt;
    return active->connectionGeneration;
}

void WorldSession::received(std::string_view packet, void* connection) {
    uint32_t header = 0;
    for (size_t index = 0; index < packet.size() && index < 5; ++index) {
        const auto byte = static_cast<unsigned char>(packet[index]);
        if (index == 4 && byte > 15) return;
        header |= static_cast<uint32_t>(byte & 127) << (index * 7);
        if (byte & 128) continue;
        constexpr uint32_t packetIdMask = 0x3ffU;
        const uint32_t id = header & packetIdMask;
        const size_t headerSize = index + 1;
        if (header == id && receivedBody) receivedBody(revision(), id, packet.substr(headerSize), connection, headerSize);
        if (id == 5 || id == 11 || id == 61) {
            std::lock_guard lock(identityState);
            serial.fetch_add(1, std::memory_order_acq_rel);
            if (id == 11) {
                active.reset();
                if (index == 0 && connection && pending(std::chrono::steady_clock::now()) && !launching->started) {
                    launching->started = true;
                    launching->identity.connection = connection;
                    launching->identity.connectionGeneration = revision();
                } else launching.reset();
                syncPendingReady();
            } else {
                ++launchNumber;
                launching.reset();
                syncPendingReady();
                if (id == 5 || index != 0 || !active || active->connection != connection) active.reset();
            }
        }
        return;
    }
}

void WorldSession::publish(void* game) {
    if (!identityReady() || !needsPublish()) return;
    resolveSnapshot(game, false);
}

std::optional<WorldSession::Snapshot> WorldSession::snapshot(void* game) {
    if (!identityReady()) throw Error("game_world_identity", "世界身份读取尚未安装");
    return resolveSnapshot(game, true);
}

std::optional<WorldSession::Snapshot> WorldSession::resolveSnapshot(void* game, bool throwOnRevisionChange) {
    const auto generation = revision();
    auto* client = clients->primary(game);
    auto* player = clients->player(client);
    if (!player) return {};
    auto* level = reinterpret_cast<void*(*)(void*)>(actorLevel)(player);
    auto* dimension = reinterpret_cast<void*(*)(void*)>(actorDimension)(player);
    if (!level || !dimension) return {};
    const auto dimensionValue = reinterpret_cast<int(*)(void*)>(dimensionId)(dimension);
    if (dimensionValue < 0 || dimensionValue > 2) return {};
    const auto liveId = engineText(reinterpret_cast<uintptr_t>(level) + abi::WorldIdentity_levelIdOffset);
    const auto remote = controllerIdentity();
    std::lock_guard lock(identityState);
    if (throwOnRevisionChange) requireRevision(generation);
    else if (revision() != generation) return {};
    if (active) {
        const auto matches = remoteKind(active->kind) ? remote && remote->kind == active->kind && remote->id == active->id : liveId == active->id;
        if (active->level != level || !matches) { active.reset(); return {}; }
    } else {
        if (!pending(std::chrono::steady_clock::now()) || !launching->finished || !launching->started) return {};
        auto& next = launching->identity;
        if (remoteKind(next.kind)) {
            if (!remote || remote->kind != next.kind || remote->id != next.id ||
                (launching->before.actor && (launching->before.actor == player || launching->before.level == level))) return {};
        } else if (next.id != liveId || next.path.empty() ||
            std::find(launching->levels.begin(), launching->levels.end(), level) == launching->levels.end()) return {};
        next.level = level;
        active = std::move(next);
        launching.reset();
        syncPendingReady();
    }
    const auto preimage = remoteKind(active->kind) ?
        "infinitecz-native-platform-world-v1|" + std::to_string(active->kind) + "|" + std::to_string(active->id.size()) + ":" + active->id :
        "infinitecz-native-single-path-v1|" + std::to_string(active->id.size()) + ":" + active->id + "|" +
            std::to_string(active->path.size()) + ":" + active->path;
    return Snapshot{"stable:v1:" + crypto::hex(crypto::sha256(preimage)) + "|" + std::to_string(dimensionValue),
        dimensionValue, generation, player};
}

void WorldSession::requireRevision(uint64_t expected) const {
    if (revision() != expected) throw Error("game_world_changed", "查询所属世界已变化");
}

int WorldSession::receive(void* connection, EngineString& packet, void* sender, uint64_t context) {
    if (takeSyntheticPacket && stringInit && stringRelease) {
        std::string synthetic;
        if (takeSyntheticPacket(revision(), connection, synthetic)) {
            EngineString replacement{};
            reinterpret_cast<void(*)(void*, const char*, size_t)>(stringInit)(
                &replacement, synthetic.data(), synthetic.size());
            EngineString previous = packet;
            packet = replacement;
            if (previous.bytes[0] & 1U)
                reinterpret_cast<void(*)(void*)>(stringRelease)(field<void*>(&previous, 16));
            return 0;
        }
    }
    const auto result = reinterpret_cast<int(*)(void*, EngineString&, void*, uint64_t)>(
        __atomic_load_n(&receiveOriginal, __ATOMIC_ACQUIRE))(connection, packet, sender, context);
    // Zero is the native receive-success result. Other results leave output unspecified.
    if (result == 0) received(stringView(packet), connection);
    return result;
}

}
