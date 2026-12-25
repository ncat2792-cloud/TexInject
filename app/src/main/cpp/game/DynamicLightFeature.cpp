#include "DynamicLightFeature.h"
#include "BlockData.h"
#include "EngineTypes.h"
#include "Signatures.h"
#include "Startup.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace infinite::game {
namespace {

constexpr size_t paletteStatesOffset = 0x48;
constexpr size_t maxPaletteStates = 1U << 20U;
constexpr size_t statesPerTickBudget = 1024;
constexpr std::chrono::microseconds scanTimeBudget{500};
constexpr std::chrono::milliseconds prewarmInterval{100};
constexpr std::chrono::milliseconds reapplyInterval{500};

using UnaryPtr = void*(*)(void*);
using GetBlockFn = void*(*)(void*, const void*);
using ApplyBlockFn = void(*)(void*, const void*, void*, uint32_t, uint32_t, const void*);

std::string_view stripNamespace(std::string_view name) {
    constexpr std::string_view prefix = "minecraft:";
    if (name.starts_with(prefix)) name.remove_prefix(prefix.size());
    return name;
}

int lightLevelFromBlockName(std::string_view raw, uint16_t aux) {
    const std::string_view name = stripNamespace(raw);
    if (name == "light_block") return aux <= 15U ? static_cast<int>(aux) : -1;
    constexpr std::string_view prefix = "light_block_";
    if (!name.starts_with(prefix) || name.size() <= prefix.size()) return -1;
    int level = 0;
    for (size_t i = prefix.size(); i < name.size(); ++i) {
        const char ch = name[i];
        if (ch < '0' || ch > '9') return -1;
        level = level * 10 + (ch - '0');
        if (level > 15) return -1;
    }
    return level;
}

bool isAirName(std::string_view raw) {
    const std::string_view name = stripNamespace(raw);
    return name == "air" || name == "cave_air" || name == "void_air";
}

int heldItemLight(std::string_view raw) {
    const std::string_view name = stripNamespace(raw);
    if (name == "torch" || name == "soul_torch" || name == "redstone_torch") return 14;
    constexpr std::array<std::string_view, 18> bright{
        "lantern", "soul_lantern", "glowstone", "sea_lantern", "shroomlight",
        "ochre_froglight", "pearlescent_froglight", "verdant_froglight", "end_rod",
        "magma_block", "jack_o_lantern", "campfire", "soul_campfire", "glow_lichen",
        "glow_berries", "lava_bucket", "blaze_rod", "light_block"};
    for (const std::string_view id : bright) {
        if (name == id) return 15;
    }
    if (lightLevelFromBlockName(name, 0) > 0) return 15;
    constexpr std::array<std::string_view, 5> gold{
        "golden_sword", "golden_pickaxe", "golden_axe", "golden_shovel", "golden_hoe"};
    for (const std::string_view id : gold) {
        if (name == id) return 9;
    }
    return 0;
}

int armorItemLight(std::string_view raw) {
    const std::string_view name = stripNamespace(raw);
    if (name == "turtle_helmet" || name == "turtle_shell") return 15;
    if (name == "golden_helmet" || name == "golden_chestplate" ||
        name == "golden_leggings" || name == "golden_boots") return 9;
    return 0;
}

} // namespace

void DynamicLightFeature::install(Signatures& signatures) {
    if (nativeReady()) return;
    Targets resolved{};
    resolved.getLevel = signatures.resolve("Actor_getLevel");
    resolved.getBlockPalette = signatures.resolve("DynamicLight_levelBlockPalette");
    resolved.applyClientBlock = signatures.resolve("DynamicLight_applyClientBlock");
    signatures.resolve("BlockPalette_registerRuntimeStateWitness");
    targets = resolved;
    installed.store(true, std::memory_order_release);
}

bool DynamicLightFeature::ready(const Startup& game) {
    using Kind = PlayerEnvironment::Kind;
    return game.dynamicLightNative.nativeReady() && game.inventoryReader.ready() &&
        game.clients.ready() && game.worlds.ready() && game.updateError.empty() &&
        game.playerEnvironment.ready(Kind::Spatial) && game.playerEnvironment.ready(Kind::Blocks);
}

int DynamicLightFeature::lightSourceLevel(const Startup& game, void* player) {
    int best = 0;
    game.inventoryReader.forEachLightSlot(player, [&](std::string_view id, bool armor) {
        const int level = armor ? armorItemLight(id) : heldItemLight(id);
        if (level > best) best = level;
    });
    return best;
}

bool DynamicLightFeature::scanPalette(void* palette, uint64_t world, int neededLevel) {
    if (!palette) return false;
    const auto states = field<PointerVector>(palette, paletteStatesOffset);
    const uintptr_t begin = reinterpret_cast<uintptr_t>(states.begin);
    const uintptr_t end = reinterpret_cast<uintptr_t>(states.end);
    const uintptr_t cap = reinterpret_cast<uintptr_t>(states.capacity);
    if (!begin || end < begin || cap < end || ((end - begin) % sizeof(void*)) != 0U) return false;
    const size_t count = static_cast<size_t>((end - begin) / sizeof(void*));
    if (count == 0U || count > maxPaletteStates) return false;

    if (cache.palette != palette || cache.begin != states.begin ||
        cache.end != states.end || cache.world != world) {
        cache.reset();
        cache.palette = palette;
        cache.begin = states.begin;
        cache.end = states.end;
        cache.world = world;
    }
    if (cache.complete) return true;
    if (neededLevel > 0 && neededLevel < 16 && cache.lightStates[static_cast<size_t>(neededLevel)]) return true;

    const auto started = std::chrono::steady_clock::now();
    size_t budget = 0;
    while (cache.cursor < count && budget < statesPerTickBudget) {
        if (budget > 0 && (budget & 63U) == 0 &&
            std::chrono::steady_clock::now() - started >= scanTimeBudget) break;
        void* block = states.begin[cache.cursor++];
        ++budget;
        if (!block) continue;
        const void* legacy = field<const void*>(block, abi::PlayerEnvironment_blockLegacy);
        if (!legacy) continue;
        const uint16_t aux = field<uint16_t>(block, abi::PlayerEnvironment_blockData);
        const int level = lightLevelFromBlockName(blockName(legacy), aux);
        if (level < 0 || level >= 16) continue;
        if (!cache.lightStates[static_cast<size_t>(level)]) ++cache.mapped;
        cache.lightStates[static_cast<size_t>(level)] = block;
        if (cache.mapped == cache.lightStates.size()) {
            cache.complete = true;
            return true;
        }
        if (neededLevel == level) return true;
    }
    if (cache.cursor >= count) cache.complete = true;
    return cache.complete || (neededLevel > 0 && neededLevel < 16 &&
        cache.lightStates[static_cast<size_t>(neededLevel)] != nullptr);
}

bool DynamicLightFeature::isAir(const void* block) {
    if (!block) return false;
    const auto found = cache.airCache.find(block);
    if (found != cache.airCache.end()) return found->second;
    const void* legacy = field<const void*>(block, abi::PlayerEnvironment_blockLegacy);
    const bool air = legacy && isAirName(blockName(legacy));
    cache.airCache.emplace(block, air);
    return air;
}

bool DynamicLightFeature::applyBlock(void* region, uintptr_t getBlock, const BlockPos& pos, void* block) const {
    if (!region || !getBlock || !block) return false;
    reinterpret_cast<ApplyBlockFn>(targets.applyClientBlock)(region, &pos, block, 0U, 0U, nullptr);
    void* observed = reinterpret_cast<GetBlockFn>(getBlock)(region, &pos);
    return observed == block;
}

void DynamicLightFeature::restore(void* region, uintptr_t getBlock, void* palette, uint64_t world) {
    if (!placed.active) return;
    if (placed.world != world || placed.region != region || placed.palette != palette) {
        placed.reset();
        return;
    }
    void* current = reinterpret_cast<GetBlockFn>(getBlock)(region, &placed.position);
    if (current == placed.lightBlock && placed.originalBlock)
        applyBlock(region, getBlock, placed.position, placed.originalBlock);
    placed.reset();
}

bool DynamicLightFeature::chooseAirPosition(void* region, uintptr_t getBlock, void* palette,
    const std::array<float, 3>& feet, BlockPos& outPos, void*& outOriginal) {
    const int32_t bx = static_cast<int32_t>(std::floor(feet[0]));
    const int32_t by = static_cast<int32_t>(std::floor(feet[1]));
    const int32_t bz = static_cast<int32_t>(std::floor(feet[2]));
    const std::array<BlockPos, 5> candidates{{
        {bx, by + 1, bz}, {bx, by + 2, bz}, {bx, by, bz}, {bx + 1, by + 1, bz}, {bx - 1, by + 1, bz}
    }};
    for (const BlockPos& candidate : candidates) {
        void* block = reinterpret_cast<GetBlockFn>(getBlock)(region, &candidate);
        if (!block) continue;
        const bool ownLight = placed.active && placed.region == region && placed.palette == palette &&
            placed.position == candidate && block == placed.lightBlock;
        if (isAir(block) || ownLight) {
            outPos = candidate;
            outOriginal = ownLight ? placed.originalBlock : block;
            return true;
        }
    }
    return false;
}

void DynamicLightFeature::tick(Startup& game, void* gameObject) {
    const uint64_t world = game.worlds.revision();
    void* client = game.clients.ready() ? game.clients.primary(gameObject) : nullptr;
    void* player = client ? game.clients.player(client) : nullptr;
    void* dim = player && game.playerEnvironment.dimension ?
        reinterpret_cast<UnaryPtr>(game.playerEnvironment.dimension)(player) : nullptr;
    const auto blocks = (client && dim && game.playerEnvironment.ready(PlayerEnvironment::Kind::Blocks)) ?
        game.playerEnvironment.openBlocks(client, dim) : PlayerEnvironment::BlockSource{};
    void* level = player && targets.getLevel ? reinterpret_cast<UnaryPtr>(targets.getLevel)(player) : nullptr;
    void* palette = level && targets.getBlockPalette ? reinterpret_cast<UnaryPtr>(targets.getBlockPalette)(level) : nullptr;
    const uintptr_t getBlock = game.playerEnvironment.getBlock;

    if (!game.dynamicLight.enabled() || !game.visibleWorld || !game.authentication.authorized() || !ready(game) ||
        !player || !blocks.source || !palette) {
        if (blocks.source && palette) restore(blocks.source, getBlock, palette, world);
        else if (placed.world != world) placed.reset();
        if (game.dynamicLight.enabled() && (!game.visibleWorld || !game.authentication.authorized()))
            game.dynamicLight.reset(false);
        return;
    }

    const auto now = DynamicLight::Clock::now();
    const int baseLevel = lightSourceLevel(game, player);
    const int desiredLevel = game.dynamicLight.scaledLevel(baseLevel);
    game.dynamicLight.observeLevel(desiredLevel, now);

    if (desiredLevel <= 0) {
        restore(blocks.source, getBlock, palette, world);
        if (!cache.complete && now - lastPrewarm >= prewarmInterval) {
            lastPrewarm = now;
            scanPalette(palette, world, 14);
        }
        return;
    }
    if (!scanPalette(palette, world, desiredLevel)) {
        restore(blocks.source, getBlock, palette, world);
        return;
    }
    void* desiredLight = cache.lightStates[static_cast<size_t>(desiredLevel)];
    if (!desiredLight) {
        restore(blocks.source, getBlock, palette, world);
        return;
    }

    const PlayerEnvironment::Position pos = game.playerEnvironment.playerPosition(player);
    BlockPos targetPos{};
    void* original = nullptr;
    if (!chooseAirPosition(blocks.source, getBlock, palette, {pos.point[0], pos.feetY, pos.point[2]}, targetPos, original)) {
        restore(blocks.source, getBlock, palette, world);
        return;
    }
    if (placed.active && placed.world == world && placed.region == blocks.source &&
        placed.palette == palette && placed.position == targetPos) {
        void* current = reinterpret_cast<GetBlockFn>(getBlock)(blocks.source, &targetPos);
        if (current == placed.lightBlock) {
            if (current != desiredLight && applyBlock(blocks.source, getBlock, targetPos, desiredLight)) {
                placed.lightBlock = desiredLight;
                placed.lastApply = now;
            }
            return;
        }
        if (isAir(current)) {
            if (now - placed.lastApply >= reapplyInterval &&
                applyBlock(blocks.source, getBlock, targetPos, desiredLight)) {
                placed.lightBlock = desiredLight;
                placed.lastApply = now;
            }
            return;
        }
        placed.reset();
    }

    restore(blocks.source, getBlock, palette, world);
    void* current = reinterpret_cast<GetBlockFn>(getBlock)(blocks.source, &targetPos);
    if (!isAir(current) || !applyBlock(blocks.source, getBlock, targetPos, desiredLight)) return;
    placed = {true, targetPos, current, desiredLight, blocks.source, palette, world, now};
}

void DynamicLightFeature::reset(Startup& game, FeatureReset reason) {
    if (reason == FeatureReset::World) {
        placed.reset();
        cache.reset();
    }
    game.dynamicLight.reset(reason == FeatureReset::Session);
}

Feature DynamicLightFeature::descriptor() {
    Feature feature{"dynamicLight", "移动光源", "视觉",
        {{"status", ControlAccess::Authorized, [](const FeatureCall& call) {
            return call.game.dynamicLight.status(DynamicLightFeature::ready(call.game));
        }}},
        {{"toggle", ControlAccess::Authorized, [](const FeatureCall& call) {
            return call.game.dynamicLight.toggle(DynamicLightFeature::ready(call.game));
        }}, {"setEnabled", ControlAccess::Authorized, [](const FeatureCall& call) {
            const cJSON* value = cJSON_GetObjectItemCaseSensitive(call.args, "enabled");
            if (!cJSON_IsBool(value)) throw Error("invalid_argument", "enabled 必须为布尔值");
            return call.game.dynamicLight.setEnabled(DynamicLightFeature::ready(call.game), cJSON_IsTrue(value));
        }}, {"configure", ControlAccess::Authorized, [](const FeatureCall& call) {
            call.game.dynamicLight.configure(*call.args);
            return call.game.dynamicLight.status(DynamicLightFeature::ready(call.game));
        }}}};
    feature.settings = DynamicLight::schema;
    feature.scriptToggle = "toggleDynamicLight";
    feature.tick = [](Startup& game, void* gameObject) { game.dynamicLightNative.tick(game, gameObject); };
    feature.reset = [](Startup& game, FeatureReset reason) { game.dynamicLightNative.reset(game, reason); };
    return feature;
}

}
