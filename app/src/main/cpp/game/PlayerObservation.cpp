#include "PlayerObservation.h"
#include "ActorComponents.h"
#include <algorithm>
#include <cmath>

namespace infinite::game {
namespace {
void optionalNumber(cJSON* object, const char* name, int32_t value) {
    if (value < 0) cJSON_AddNullToObject(object, name);
    else cJSON_AddNumberToObject(object, name, value);
}

void optionalBool(cJSON* object, const char* name, uint8_t value) {
    if (value > 1) cJSON_AddNullToObject(object, name);
    else cJSON_AddBoolToObject(object, name, value);
}

// Stock shared_ptr return values use X8 even when the payload occupies only two registers.
struct SceneOwner {
    void* object = nullptr;
    void* control = nullptr;
    ~SceneOwner() {}
};
struct StackBorrow { void* alive; void* control; void* stack; };
struct ReleaseScene {
    void* reference;
    uintptr_t release;
    ~ReleaseScene() {
        if (field<void*>(reference, 8)) reinterpret_cast<void(*)(void*)>(release)(reference);
    }
};
}

void PlayerObservation::installTargets(Signatures& signatures) {
    if (targetsReady()) return;
    const uintptr_t lookup = signatures.resolve("Dimension_motionFetchActorWitness");
    const uintptr_t weakLock = signatures.resolve("EntityContext_motionWeakLockWitness");
    const uintptr_t owner = signatures.resolve("Actor_motionFromContextWitness");
    const uintptr_t ownerLeaf = signatures.resolve("ActorOwner_motionGetWitness");
    const Image& image = signatures.image();
    if (image.branch(lookup + 83 * 4) != weakLock || image.branch(lookup + 105 * 4) != weakLock ||
        image.branch(lookup + 90 * 4) != owner || image.branch(lookup + 112 * 4) != owner ||
        image.branch(owner + 53 * 4) != ownerLeaf)
        throw Error("game_signature", "实体 UID 与组件所有者的调用关系已变化");
    dimension = signatures.resolve("Actor_getDimension");
    position = signatures.resolve("Actor_getPositionRef");
    targetsInstalled.store(true, std::memory_order_release);
}

Json PlayerObservation::targetPosition(void* actor, void* expectedDimension) const {
    if (reinterpret_cast<void*(*)(void*)>(dimension)(actor) != expectedDimension) return Json(cJSON_CreateNull(), cJSON_Delete);
    const float* values = reinterpret_cast<const float*(*)(void*)>(position)(actor);
    if (!values) return Json(cJSON_CreateNull(), cJSON_Delete);
    Json result = object();
    constexpr const char* axes[] = {"x", "y", "z"};
    for (size_t index = 0; index < 3; ++index) cJSON_AddNumberToObject(result.get(), axes[index], values[index]);
    return result;
}

void PlayerObservation::install(Signatures& signatures) {
    for (size_t index = 0; index < installed.size(); ++index) install(static_cast<Kind>(index), signatures);
}

bool PlayerObservation::ready() const {
    return std::all_of(installed.begin(), installed.end(), [](bool value) { return value; });
}

void PlayerObservation::install(Kind kind, Signatures& signatures) {
    if (ready(kind)) return;
    const Image& image = signatures.image();
    switch (kind) {
    case Kind::View:
        rotation = signatures.resolve("Actor_getCurrentRotation");
        break;
    case Kind::Effects: {
        effects = signatures.resolve("Actor_getAllEffects");
        const uintptr_t actorSave = signatures.resolve("Actor_activeEffectsSaveWitness");
        const uintptr_t instanceSave = signatures.resolve("MobEffectInstance_saveWitness");
        if (image.branch(effects, false) != signatures.resolve("Actor_effectsComponentLookup") ||
            image.branch(actorSave + 1260) != effects || image.branch(actorSave + 1324) != instanceSave ||
            signatures.resolve("MobEffectInstance_showParticlesSaveWitness") != instanceSave + 600)
            throw Error("game_signature", "玩家效果列表与序列化布局的调用关系已变化");
        break;
    }
    case Kind::Perspective:
        options = signatures.resolve("ClientInstance_getFreeCameraOptions");
        signatures.resolve("Options_getFreeCameraPerspective");
        break;
    case Kind::Movement: {
        signatures.resolve("NavigationMoveInput_componentWitness");
        signatures.resolve("NavigationMoveInput_setAxes");
        sneaking = signatures.resolve("NavigationMoveInput_isSneaking");
        const uintptr_t setLock = signatures.resolve("NavigationMoveInput_setLock");
        const uintptr_t setMode = signatures.resolve("NavigationMoveInput_setMode");
        const uintptr_t setSneak = signatures.resolve("NavigationMoveInput_setSneaking");
        const uintptr_t setBits = signatures.resolve("NavigationMoveInput_bitset32SetterWitness");
        if (image.branch(setLock + 8, false) != signatures.resolve("NavigationMoveInput_bitset16SetterWitness") ||
            image.branch(setMode + 28, false) != setBits || image.branch(setSneak + 12, false) != setBits ||
            image.branch(sneaking + 4, false) != signatures.resolve("NavigationMoveInput_bitset32GetterWitness"))
            throw Error("game_signature", "移动输入组件的调用关系已变化");
        break;
    }
    case Kind::Mount: {
        installTargets(signatures);
        const uintptr_t riding = signatures.resolve("Actor_motionIsRidingWitness");
        const uintptr_t passenger = signatures.resolve("Actor_motionPassengerWitness");
        const uintptr_t empty = signatures.resolve("Passenger_motionEmptyReferenceWitness");
        signatures.resolve("Actor_getDefinitionIdentifierComponent");
        const uintptr_t canonical = signatures.resolve("ActorDefinitionIdentifierComponent_getCanonicalName");
        const uintptr_t tail = image.branch(canonical + 4, false);
        if (image.branch(riding + 4 * 4) != passenger || image.branch(passenger + 53 * 4) != empty ||
            image.instruction(tail) != 0x91002000U || image.instruction(tail + 4) != 0xd65f03c0U)
            throw Error("game_signature", "坐骑组件与实体名称的调用关系已变化");
        break;
    }
    case Kind::FishingFloat: {
        installTargets(signatures);
        fishingTable = signatures.resolve("FishingHook_fishingAddressPoint");
        const auto event = signatures.resolve("FishingHook_handleEntityEventWitness");
        signatures.resolve("Player_fishingUidWitness");
        if (image.pointer(fishingTable + abi::FishingHook_fishingEventVirtualSlot * sizeof(uintptr_t)) != event)
            throw Error("game_signature", "浮漂事件虚表与实体身份已变化");
        break;
    }
    case Kind::Hud: {
        hud.stack = signatures.resolve("ChestPager_visibleStackGet");
        hud.top = signatures.resolve("ChestPager_visibleStackTop");
        hud.release = signatures.resolve("ChestPager_releaseScene");
        hud.sceneTable = signatures.resolve("ChestPager_sceneTable");
        hud.controllerTable = signatures.resolve("HudScreenController_vtableAddressPoint");
        hud.modelTable = signatures.resolve("ClientInstanceScreenModel_vtableAddressPoint");
        hud.boolTable = signatures.resolve("AtlasHud_boolOptionAddressPoint");
        hud.netease = signatures.resolve("AtlasHud_neteaseState");
        options = signatures.resolve("ClientInstance_getFreeCameraOptions");
        const auto clientTable = signatures.resolve("ChestPager_visibleClientTable");
        const auto stackTable = signatures.resolve("ChestPager_visibleStackTable");
        const auto optionTable = signatures.resolve("Options_freeCameraAddressPoint");
        const auto hidden = signatures.resolve("AtlasHud_hideOption");
        const auto boolean = signatures.resolve("AtlasHud_boolOptionRead");
        if (image.pointer(clientTable + abi::Hud_clientStackSlot * 8) != hud.stack ||
            image.pointer(stackTable + abi::Hud_stackTopSlot * 8) != hud.top ||
            image.pointer(clientTable + abi::ClientInstance_freeCameraOptionsVirtualSlot * 8) != options ||
            image.pointer(optionTable + abi::Hud_hideOptionSlot * 8) != hidden ||
            image.pointer(hud.controllerTable + abi::Hud_bindingSlot * 8) + abi::Hud_bindingDelta != signatures.resolve("AtlasHud_visibilityBinding") ||
            image.branch(image.pointer(optionTable + 2 * 8), false) != signatures.resolve("AtlasHud_optionLookupBody") ||
            image.branch(hidden + 0xa8) != boolean || image.branch(hidden + 0xd0, false) != boolean)
            throw Error("game_signature", "HUD 场景与选项的调用关系已变化");
        break;
    }
    case Kind::Mining:
        gameMode = signatures.resolve("Player_getGameMode");
        destroyProgress = signatures.resolve("GameMode_getDestroyProgress");
        break;
    case Kind::ItemUse: {
        usingItem = signatures.resolve("NavigationFood_isUsing");
        remainingUse = signatures.resolve("LocalPlayer_getRemainingUseTicks");
        itemIdentifier = signatures.resolve("ItemStack_getIdentifierRef");
        maximumUse = signatures.resolve("Trajectory_maximumUse");
        const auto release = signatures.resolve("NavigationFood_releaseSdkWitness");
        if (image.branch(release + 0x24) != usingItem ||
            image.branch(usingItem + 0xc) != signatures.resolve("NavigationFood_useStackEmpty"))
            throw Error("game_signature", "玩家物品使用状态的调用关系已变化");
        break;
    }
    case Kind::InteractionRange: {
        pickRange = signatures.resolve("ChestPager_pickRange");
        gameMode = signatures.resolve("Player_getGameMode");
        const auto adapter = signatures.resolve("ChestPager_pickModeAdapter");
        const auto range = signatures.resolve("ChestPager_gameModeRange");
        const auto modeTable = signatures.resolve("NavigationFood_gameModeTable");
        const auto survivalTable = signatures.resolve("AutoBreed_survivalTable");
        if (image.branch(pickRange + 0x30) != adapter || image.branch(pickRange + 0xa0) != adapter ||
            image.branch(pickRange + 0x60) != gameMode || image.branch(pickRange + 0x84) != gameMode ||
            image.pointer(modeTable + abi::InteractionRange_gameModeSlot * 8) != range ||
            image.pointer(survivalTable + abi::InteractionRange_gameModeSlot * 8) != range)
            throw Error("game_signature", "交互距离与游戏模式的调用关系已变化");
        break;
    }
    case Kind::Count: throw Error("game_argument", "无效的玩家查询类型");
    }
    installed[static_cast<size_t>(kind)] = true;
}

std::optional<PlayerObservation::FishingFloat> PlayerObservation::fishingFloat(void* player) const {
    constexpr int64_t noHook = -1;
    const int64_t uid = field<int64_t>(player, abi::Player_fishingHookUidOffset);
    if (uid == noHook) return FishingFloat{uid, nullptr, nullptr};
    void* currentDimension = reinterpret_cast<void*(*)(void*)>(dimension)(player);
    if (!currentDimension) return std::nullopt;
    void* target = actorByUid(player, currentDimension, uid);
    if (!target || field<uintptr_t>(target, 0) != fishingTable) return std::nullopt;
    return FishingFloat{uid, target, currentDimension};
}

Json PlayerObservation::sample(Kind kind, void* player, void* client) const {
    if (!ready(kind)) return Json(nullptr, cJSON_Delete);
    if (kind == Kind::Mining) return miningState(player);
    if (kind == Kind::ItemUse) return itemUseState(player);
    auto result = object();
    if (kind == Kind::Hud) {
        setString(result.get(), "state", hudState(client));
        return result;
    }
    if (kind == Kind::InteractionRange) {
        if (!reinterpret_cast<void*(*)(void*)>(gameMode)(player)) return Json(nullptr, cJSON_Delete);
        cJSON_AddNumberToObject(result.get(), "range", reinterpret_cast<float(*)(void*)>(pickRange)(player));
        return result;
    }
    if (kind == Kind::FishingFloat) {
        const std::optional<FishingFloat> current = fishingFloat(player);
        if (!current) setString(result.get(), "state", "unknown");
        else setString(result.get(), "state", current->actor ? "present" : "none");
        if (current && current->actor)
            cJSON_AddItemToObject(result.get(), "position", targetPosition(current->actor, current->dimension).release());
        else cJSON_AddNullToObject(result.get(), "position");
        return result;
    }
    if (kind == Kind::Mount) {
        auto* state = cJSON_AddStringToObject(result.get(), "state", "unknown");
        cJSON_AddNullToObject(result.get(), "mount");
        const auto member = actorComponent(player, abi::ActorComponent_passengerHash);
        if (!member) { cJSON_SetValuestring(state, "notRiding"); return result; }
        const auto* passenger = actorComponentData(*member, abi::Passenger_recordBytes);
        if ((field<uint32_t>(passenger, 0) & abi::ActorStorage_entityMask) == abi::ActorStorage_entityMask) {
            cJSON_SetValuestring(state, "notRiding");
            return result;
        }
        const int64_t uid = field<int64_t>(passenger, 8);
        auto* currentDimension = reinterpret_cast<void*(*)(void*)>(dimension)(player);
        if (!currentDimension) return result;
        auto* target = actorByUid(player, currentDimension, uid);
        if (!target) return result;
        cJSON_SetValuestring(state, "mounted");
        cJSON* output = cJSON_CreateObject();
        cJSON_ReplaceItemInObjectCaseSensitive(result.get(), "mount", output);
        const std::string identifier = actorIdentifier(target);
        if (identifier.empty()) cJSON_AddNullToObject(output, "identifier");
        else setString(output, "identifier", identifier);
        cJSON_AddItemToObject(output, "position", targetPosition(target, currentDimension).release());
        return result;
    }
    if (kind == Kind::Movement) {
        const auto member = actorComponent(player, abi::ActorComponent_movementInputHash);
        if (!member) return Json(nullptr, cJSON_Delete);
        const auto* input = actorComponentData(*member, abi::MovementInput_recordBytes);
        const auto x = field<float>(input, abi::MovementInput_axesOffset);
        const auto z = field<float>(input, abi::MovementInput_axesOffset + 4);
        const auto requests = field<uint32_t>(input, abi::MovementInput_requestsOffset);
        const auto locked = field<uint16_t>(input, abi::MovementInput_lockOffset);
        cJSON_AddNumberToObject(result.get(), "x", x);
        cJSON_AddNumberToObject(result.get(), "z", z);
        cJSON_AddBoolToObject(result.get(), "sneaking", reinterpret_cast<bool(*)(const void*)>(sneaking)(input));
        cJSON_AddBoolToObject(result.get(), "sneakRequested", requests & 1U);
        cJSON_AddBoolToObject(result.get(), "sprintRequested", requests & (1U << 8));
        cJSON_AddBoolToObject(result.get(), "movementLocked", locked & (1U << 6));
        cJSON_AddBoolToObject(result.get(), "navigationOwnsMovement", false);
        cJSON_AddBoolToObject(result.get(), "manualMovement", (requests & 1U) || std::fabs(x) > 0.025f || std::fabs(z) > 0.025f);
        return result;
    }
    if (kind == Kind::View) {
        const auto angles = reinterpret_cast<const float*(*)(void*)>(rotation)(player);
        cJSON_AddNumberToObject(result.get(), "pitch", angles[0]);
        cJSON_AddNumberToObject(result.get(), "yaw", angles[1]);
        return result;
    }
    if (kind == Kind::Perspective) {
        const auto settings = reinterpret_cast<const void*(*)(void*)>(options)(client);
        const auto mode = settings ? field<int32_t>(settings, abi::CameraPerspective_valueOffset) : -1;
        constexpr const char* names[] = {"firstPerson", "thirdPersonBack", "thirdPersonFront"};
        if (mode >= 0 && mode <= 2) {
            setString(result.get(), "perspective", names[mode]);
            cJSON_AddNumberToObject(result.get(), "code", mode);
        } else {
            cJSON_AddNullToObject(result.get(), "perspective");
            cJSON_AddNullToObject(result.get(), "code");
        }
        return result;
    }
    setString(result.get(), "state", "known");
    auto* rows = cJSON_AddArrayToObject(result.get(), "effects");
    if (!hasActorComponent(player, abi::ActorComponent_mobEffectsHash)) return result;
    const auto vector = reinterpret_cast<const void*(*)(void*)>(effects)(player);
    const auto begin = field<const unsigned char*>(vector, 0);
    const auto end = field<const unsigned char*>(vector, 8);
    for (auto row = begin; row != end; row += abi::PlayerEffects_recordBytes) {
        const auto id = field<int32_t>(row, abi::PlayerEffects_idOffset);
        const auto duration = field<int32_t>(row, abi::PlayerEffects_durationOffset);
        if (!id || !duration) continue;
        auto* item = cJSON_CreateObject();
        cJSON_AddItemToArray(rows, item);
        cJSON_AddNumberToObject(item, "id", id);
        optionalNumber(item, "durationTicks", duration);
        optionalNumber(item, "amplifier", field<int32_t>(row, abi::PlayerEffects_amplifierOffset));
        optionalBool(item, "showParticles", field<uint8_t>(row, abi::PlayerEffects_particlesOffset));
        optionalBool(item, "ambient", field<uint8_t>(row, abi::PlayerEffects_ambientOffset));
        optionalBool(item, "screenTextureAnimation", field<uint8_t>(row, abi::PlayerEffects_screenOffset));
        auto* difficulties = cJSON_AddObjectToObject(item, "durationByDifficultyTicks");
        constexpr const char* names[] = {"easy", "normal", "hard"};
        for (size_t index = 0; index < 3; ++index) {
            const auto offset = 16 + index * 8;
            optionalNumber(difficulties, names[index], field<uint8_t>(row, offset + 4) ?
                field<int32_t>(row, offset) : duration);
        }
    }
    return result;
}

bool PlayerObservation::controlAllowed(void* client) const {
    if (!ready(Kind::Hud)) return false;
    const std::string_view state = hudState(client);
    return state == "visible" || state == "hiddenByOption";
}

std::optional<int32_t> PlayerObservation::setPerspectiveOverride(void* client, int32_t value) const {
    if (!ready(Kind::Perspective) || !client) return std::nullopt;
    void* settings = reinterpret_cast<void*(*)(void*)>(options)(client);
    if (!settings) return std::nullopt;
    const int32_t previous = field<int32_t>(settings, abi::CameraPerspective_valueOffset);
    std::memcpy(static_cast<unsigned char*>(settings) + abi::CameraPerspective_valueOffset, &value, sizeof(value));
    return previous;
}

const char* PlayerObservation::hudState(void* client) const {
    auto stack = reinterpret_cast<StackBorrow(*)(void*, uint32_t)>(hud.stack)(client, 0);
    ReleaseScene releaseStack{&stack, hud.release};
    if (!stack.control || !stack.alive || !field<uint8_t>(stack.alive, 0) || !stack.stack) return "unknown";
    const auto active = field<uint32_t>(stack.stack, abi::Hud_stackCountsOffset);
    const auto pushes = field<uint32_t>(stack.stack, abi::Hud_stackCountsOffset + 4);
    const auto pops = field<uint32_t>(stack.stack, abi::Hud_stackCountsOffset + 8);
    if (!active || pushes || pops) return "unknown";
    auto scene = reinterpret_cast<SceneOwner(*)(void*, uint32_t)>(hud.top)(stack.stack, 0);
    ReleaseScene releaseTop{&scene, hud.release};
    if (!scene.object || !scene.control) return "unknown";
    if (field<uintptr_t>(scene.object, 0) != hud.sceneTable) return "covered";
    const auto view = field<void*>(scene.object, abi::Hud_sceneViewOffset);
    if (!view) return "unknown";
    const auto controller = field<void*>(view, abi::Hud_viewControllerOffset);
    if (!controller) return "unknown";
    if (field<uintptr_t>(controller, 0) != hud.controllerTable) return "covered";
    const auto model = field<void*>(controller, abi::Hud_controllerModelOffset);
    if (!model || field<uintptr_t>(model, 0) != hud.modelTable ||
        field<void*>(model, abi::Hud_modelClientOffset) != client) return "unknown";
    const auto settings = reinterpret_cast<const void*(*)(void*)>(options)(client);
    if (!settings) return "unknown";
    const auto alive = field<const uint8_t*>(reinterpret_cast<void*>(hud.netease), 0);
    const auto context = field<void*>(reinterpret_cast<void*>(hud.netease), 16);
    if (!alive || !*alive || !context) return "unknown";
    if (field<uint8_t>(context, abi::Hud_neteaseHiddenOffset)) return "hiddenByOption";
    for (const auto id : {abi::Hud_hideOptionId, abi::Hud_disableRenderOptionId}) {
        auto option = field<void*>(settings, abi::Hud_optionArrayOffset + id * 8);
        for (;;) {
            if (!option || field<uintptr_t>(option, 0) != hud.boolTable) return "unknown";
            const auto parent = field<void*>(option, abi::Hud_optionParentOffset);
            const auto override = parent ? field<void*>(parent, abi::Hud_optionOverrideOffset) : nullptr;
            if (override) { option = override; continue; }
            if (field<uint8_t>(option, abi::Hud_optionValueOffset)) return "hiddenByOption";
            break;
        }
    }
    return "visible";
}

Json PlayerObservation::miningState(void* player) const {
    auto result = object();
    const auto mode = reinterpret_cast<void*(*)(void*)>(gameMode)(player);
    if (!mode) {
        setString(result.get(), "state", "unknown");
        cJSON_AddNullToObject(result.get(), "progress");
        cJSON_AddNullToObject(result.get(), "target");
        return result;
    }
    const auto mining = field<uint8_t>(player, abi::NavigationMining_playerFlagOffset) != 0;
    const auto progress = reinterpret_cast<float(*)(void*)>(destroyProgress)(mode);
    setString(result.get(), "state", mining ? "mining" : progress > 0 ? "settling" : "idle");
    cJSON_AddNumberToObject(result.get(), "progress", progress);
    if (mining) {
        auto* target = cJSON_AddObjectToObject(result.get(), "target");
        constexpr const char* axes[] = {"x", "y", "z"};
        for (size_t index = 0; index < 3; ++index)
            cJSON_AddNumberToObject(target, axes[index], field<int32_t>(mode, abi::NavigationMining_modeTargetOffset + index * 4));
    } else cJSON_AddNullToObject(result.get(), "target");
    return result;
}

Json PlayerObservation::itemUseState(void* player) const {
    auto result = object();
    const bool active = reinterpret_cast<bool(*)(void*)>(usingItem)(player);
    setString(result.get(), "state", active ? "using" : "idle");
    cJSON_AddNullToObject(result.get(), "itemId");
    cJSON_AddNullToObject(result.get(), "remainingTicks");
    cJSON_AddNullToObject(result.get(), "maximumTicks");
    cJSON_AddNullToObject(result.get(), "elapsedTicks");
    if (!active) return result;
    const auto remaining = reinterpret_cast<int32_t(*)(void*)>(remainingUse)(player);
    const bool hasRemaining = remaining >= 0 && remaining <= 72000;
    if (hasRemaining) cJSON_ReplaceItemInObjectCaseSensitive(result.get(), "remainingTicks", cJSON_CreateNumber(remaining));
    const auto stack = static_cast<unsigned char*>(player) + abi::NavigationFood_useStackOffset;
    const auto holder = field<void*>(stack, 8);
    const auto item = holder ? field<void*>(holder, 0) : nullptr;
    if (!item) return result;
    const auto name = reinterpret_cast<const void*(*)(void*)>(itemIdentifier)(stack);
    const auto storedName = field<EngineString>(name, 8);
    const auto text = stringView(storedName);
    if (!text.empty()) {
        auto* value = cJSON_CreateString(std::string(text).c_str());
        cJSON_ReplaceItemInObjectCaseSensitive(result.get(), "itemId", value);
    }
    const auto table = field<const uintptr_t*>(item, 0);
    if (table[abi::Trajectory_maximumUseSlot] == maximumUse) {
        const auto maximum = reinterpret_cast<int32_t(*)(void*, void*)>(maximumUse)(item, stack);
        if (maximum >= 0 && maximum <= 72000) {
            cJSON_ReplaceItemInObjectCaseSensitive(result.get(), "maximumTicks", cJSON_CreateNumber(maximum));
            if (hasRemaining && remaining <= maximum)
                cJSON_ReplaceItemInObjectCaseSensitive(result.get(), "elapsedTicks", cJSON_CreateNumber(maximum - remaining));
        }
    }
    return result;
}

}
