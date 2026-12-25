#pragma once

#include "GameClient.h"
#include "PlayerObservation.h"
#include "WorldSession.h"
#include "NativeBlockUse.h"
#include "services/PlayerActions.h"
#include <array>
#include <atomic>
#include <functional>

namespace infinite::game {

class HookManager;

class PlayerActionPort {
public:
    PlayerActionPort(GameClient& clients, WorldSession& worlds, PlayerObservation& observation,
        NativeBlockUse& blockUse, PlayerEnvironment& environment)
        : clients(clients), worlds(worlds), observation(observation), blockUse(blockUse), environment(environment) {}
    void install(Signatures& signatures);
    void installAttackObservation(Signatures& signatures, HookManager& hooks);
    bool ready(PlayerActions::Kind kind) const;
    bool observationReady() const;
    std::string error(PlayerActions::Kind kind) const;
    struct RawInput {
        float strafe = 0.0f;
        float advance = 0.0f;
        bool jump = false;
        bool sneak = false;
    };
    void before(void* game, PlayerActions& actions, bool admitted);
    void after(void* game, PlayerActions& actions, bool admitted);
    bool jumpPressed(void* player) const;
    RawInput capturedInput() const { return rawInput; }
    std::function<void(std::array<double, 3>)> attackSubmitted;
    std::function<bool()> freezeInput;

private:
    friend class AutoBreedFeature;
    using Kind = PlayerActions::Kind;
    using Phase = PlayerActions::Phase;
    using Result = PlayerActions::Result;
    using Request = PlayerActions::Request;
    using Angles = PlayerActions::Angles;
    using Block = PlayerActions::Block;

    struct Vec3 { float x, y, z; };
    struct BlockPosition { int32_t x, y, z; };
    struct Context { void* client; void* player; uint64_t world; uint32_t actor; };
    struct Mode { void* value; bool survival; };
    struct Aim {
        std::optional<Block> block;
        void* entity;
        Vec3 point;
    };
    struct DirectAttackScope {
        DirectAttackScope();
        ~DirectAttackScope();
        DirectAttackScope(const DirectAttackScope&) = delete;
        DirectAttackScope& operator=(const DirectAttackScope&) = delete;
    };
    static thread_local unsigned directAttackDepth;

    struct Frame {
        uint64_t world = 0;
        uint32_t actor = 0;
        std::optional<Angles> previousView{};
        std::optional<Block> mine{};
        std::optional<std::array<float, 2>> previousAxes{};
        float mineProgress = 0;
        bool jump = false;
        bool use = false;
    } frame;

    void installKind(Kind kind, Signatures& signatures);
    void installWorld(Signatures& signatures);
    void installLook(Signatures& signatures);
    bool look(const Context& context, Angles requested) const;
    Angles view(void* player) const;
    void update(void* game, PlayerActions& actions, bool admitted, Phase phase);
    void suppressInput();
    void restoreInput();
    Result run(const Context& context, const Request& request, Phase phase, unsigned elapsed);
    Result rotate(const Context& context, const Request& request, Phase phase, unsigned elapsed);
    Result move(const Context& context, const Request& request, Phase phase, unsigned elapsed);
    Result jump(const Context& context, Phase phase, unsigned elapsed);
    Result mine(const Context& context, const Request& request, Phase phase, unsigned elapsed);
    Result harvest(const Context& context, const Request& request);
    bool inReach(const Context& context, const Request& request) const;
    Result interact(const Context& context, const Request& request);
    Result interactEntity(const Context& context, const Request& request);
    Result entityAction(const Context& context, const Mode& mode, Kind kind, void* target, const Vec3& point);
    Result use(const Context& context, const Request& request, Phase phase, unsigned elapsed);
    static bool attackImplHook(void* mode, const void* target, bool checkCooldown);
    void observeAttack(void* mode, const void* target);
    std::optional<Mode> mode(void* player) const;
    std::optional<Aim> aim(const Context& context) const;
    void* movementInput(void* player) const;
    bool gameplay(const Context& context) const;

    GameClient& clients;
    WorldSession& worlds;
    PlayerObservation& observation;
    NativeBlockUse& blockUse;
    PlayerEnvironment& environment;
    mutable std::mutex installation;
    std::array<std::string, static_cast<size_t>(Kind::Count)> errors;
    std::array<std::atomic<bool>, static_cast<size_t>(Kind::Count)> installed{};
    std::atomic<bool> attackObserved{false};
    void* inputPlayer = nullptr;
    uint64_t inputWorld = 0;
    void* lastLocalPlayer = nullptr;
    uint64_t lastLocalWorld = 0;
    std::optional<std::array<float, 2>> suppressedAxes;
    bool suppressedJump = false;
    bool suppressedSneak = false;
    RawInput rawInput{};
    uintptr_t freeCamera = 0;
    uintptr_t getMode = 0, baseTable = 0, survivalTable = 0;
    uintptr_t level = 0, hit = 0, hitEntity = 0, reach = 0, dimension = 0, health = 0;
    uintptr_t setAxes = 0, setSneaking = 0, hasAction = 0, setAction = 0;
    uintptr_t mineStart = 0, survivalMineStart = 0, mineContinue = 0, mineStop = 0;
    uintptr_t mineMark = 0, mineClear = 0, destroyProgress = 0, position = 0;
    uintptr_t placeStart = 0, attack = 0, survivalAttack = 0, entityInteract = 0, survivalInteract = 0;
    uintptr_t canUse = 0, simulatedInput = 0, setSimulatedInput = 0, clearSimulatedInput = 0;
    uintptr_t liquidHit = 0, useItem = 0, usingItem = 0, releaseUse = 0;
    struct {
        uintptr_t actorLevel = 0, rotation = 0, setRotation = 0, head = 0, body = 0;
        uintptr_t levelTable = 0, minecraftTable = 0, levelHandle = 0, registryCopy = 0;
        uintptr_t registryGetter = 0, dispatcherCopy = 0, sharedDestroy = 0, applyDelta = 0;
    } turn;
};

}
