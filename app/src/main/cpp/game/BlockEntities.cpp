#include "BlockEntities.h"
#include "NativeTag.h"
#include "generated/Layout.h"
#include "platform/crypto/Crypto.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <climits>
#include <cstdlib>
#include <optional>
#include <string_view>

namespace infinite::game {
namespace {

enum Type { Sign, HangingSign, MobSpawner, Furnace, BlastFurnace, Smoker, Banner, Campfire,
    Lectern, Jukebox, Note, Comparator, Skull, FlowerPot, ItemFrame, GlowItemFrame, DecoratedPot,
    Bed, Bell, Beehive, Conduit, Cauldron, Lodestone, ChiseledBookshelf, Piston, MovingBlock,
    CreakingHeart, EndGateway, Brushable, EnchantingTable, CommandBlock, BrewingStand, Beacon };
constexpr std::array<const char*, 33> typeNames{
    "Sign", "HangingSign", "MobSpawner", "Furnace", "BlastFurnace", "Smoker", "Banner", "Campfire",
    "Lectern", "Jukebox", "Note", "Comparator", "Skull", "FlowerPot", "ItemFrame", "GlowItemFrame",
    "DecoratedPot", "Bed", "Bell", "Beehive", "Conduit", "Cauldron", "Lodestone", "ChiseledBookshelf",
    "Piston", "MovingBlock", "CreakingHeart", "EndGateway", "Brushable", "EnchantingTable", "CommandBlock",
    "BrewingStand", "Beacon"};
constexpr std::array<const char*, 33> kinds{
    "sign", "hangingSign", "mobSpawner", "furnace", "blastFurnace", "smoker", "banner", "campfire",
    "lectern", "jukebox", "noteBlock", "comparator", "skull", "flowerPot", "itemFrame", "glowItemFrame",
    "decoratedPot", "bed", "bell", "beehive", "conduit", "cauldron", "lodestone", "chiseledBookshelf",
    "piston", "movingBlock", "creakingHeart", "endGateway", "brushable", "enchantingTable", "commandBlock",
    "brewingStand", "beacon"};
constexpr std::array<const char*, 12> tagNames{"End", "Byte", "Short", "Int", "Int64", "Float",
    "Double", "ByteArray", "String", "List", "Compound", "IntArray"};
struct Alias { std::string_view id; Type type; };
constexpr Alias aliases[]{
    {"mob_spawner", MobSpawner}, {"furnace", Furnace}, {"lit_furnace", Furnace},
    {"blast_furnace", BlastFurnace}, {"lit_blast_furnace", BlastFurnace}, {"smoker", Smoker}, {"lit_smoker", Smoker},
    {"standing_banner", Banner}, {"wall_banner", Banner}, {"campfire", Campfire}, {"soul_campfire", Campfire},
    {"lectern", Lectern}, {"jukebox", Jukebox}, {"noteblock", Note}, {"powered_comparator", Comparator},
    {"unpowered_comparator", Comparator}, {"skull", Skull}, {"flower_pot", FlowerPot}, {"frame", ItemFrame},
    {"glow_frame", GlowItemFrame}, {"decorated_pot", DecoratedPot}, {"bed", Bed}, {"bell", Bell},
    {"beehive", Beehive}, {"bee_nest", Beehive}, {"conduit", Conduit}, {"cauldron", Cauldron},
    {"lava_cauldron", Cauldron}, {"lodestone", Lodestone}, {"chiseled_bookshelf", ChiseledBookshelf},
    {"piston", Piston}, {"sticky_piston", Piston}, {"moving_block", MovingBlock}, {"movingBlock", MovingBlock},
    {"creaking_heart", CreakingHeart}, {"end_gateway", EndGateway}, {"suspicious_sand", Brushable},
    {"suspicious_gravel", Brushable}, {"enchanting_table", EnchantingTable}, {"command_block", CommandBlock},
    {"repeating_command_block", CommandBlock}, {"chain_command_block", CommandBlock},
    {"brewing_stand", BrewingStand}, {"beacon", Beacon}};

std::optional<Type> typeFor(std::string_view id) {
    if (!id.starts_with("minecraft:")) return {};
    id.remove_prefix(10);
    for (const auto& alias : aliases) if (alias.id == id) return alias.type;
    if (id == "hanging_sign" || id.ends_with("_hanging_sign")) return HangingSign;
    if (id == "sign" || id.ends_with("_sign")) return Sign;
    return {};
}

using Tag = NativeTag;
constexpr size_t maximumNativeTagDepth = 64;

size_t typeOf(const Tag& tag) {
    for (size_t type = 0; type < tag.tables.size(); ++type) {
        if (tag.is(type)) return type;
    }
    std::abort();
}

Json encodeNativeTag(const Tag& tag, size_t depth) {
    if (depth >= maximumNativeTagDepth) throw Error("block_entity_depth", "方块实体标签嵌套超过 64 层");
    const size_t type = typeOf(tag);
    Json result = object();
    cJSON_AddNumberToObject(result.get(), "type", static_cast<double>(type));
    switch (type) {
    case 0: break;
    case 1:
    case 2:
    case 3: {
        const std::optional<int64_t> value = tag.integer();
        assert(value);
        cJSON_AddNumberToObject(result.get(), "value", static_cast<double>(*value));
        break;
    }
    case 4: {
        const std::optional<int64_t> value = tag.integer();
        assert(value);
        setString(result.get(), "value", std::to_string(*value));
        break;
    }
    case 5: {
        const uint32_t bits = std::bit_cast<uint32_t>(field<float>(tag.value, abi::NativeTag_payload));
        setString(result.get(), "value", std::to_string(bits));
        break;
    }
    case 6: {
        const uint64_t bits = std::bit_cast<uint64_t>(field<double>(tag.value, abi::NativeTag_payload));
        setString(result.get(), "value", std::to_string(bits));
        break;
    }
    case 7:
        setString(result.get(), "value", crypto::base64(tag.byteArray()));
        break;
    case 8: {
        const std::optional<std::string_view> value = tag.text();
        assert(value);
        setString(result.get(), "value", crypto::base64(*value));
        break;
    }
    case 9: {
        const size_t count = tag.size();
        if (count) cJSON_AddNumberToObject(result.get(), "elementType", static_cast<double>(typeOf(tag.element(0))));
        else cJSON_AddNullToObject(result.get(), "elementType");
        cJSON* values = cJSON_AddArrayToObject(result.get(), "value");
        for (size_t index = 0; index < count; ++index) {
            Json element = encodeNativeTag(tag.element(index), depth + 1);
            cJSON_AddItemToArray(values, element.release());
        }
        break;
    }
    case 10: {
        cJSON* entries = cJSON_AddArrayToObject(result.get(), "value");
        for (const auto& [name, value] : tag.members()) {
            cJSON* entry = cJSON_CreateObject();
            setString(entry, "name", crypto::base64(name));
            Json child = encodeNativeTag(Tag{value, tag.tables}, depth + 1);
            cJSON_AddItemToObject(entry, "tag", child.release());
            cJSON_AddItemToArray(entries, entry);
        }
        break;
    }
    case 11: {
        cJSON* values = cJSON_AddArrayToObject(result.get(), "value");
        const size_t count = tag.size();
        for (size_t index = 0; index < count; ++index)
            cJSON_AddItemToArray(values, cJSON_CreateNumber(tag.intArrayElement(index)));
        break;
    }
    }
    return result;
}

void numeric(cJSON* out, const char* name, const Tag& tag, double low = INT32_MIN,
    double high = INT32_MAX, bool integral = true) {
    const auto number = tag.number();
    if (number && std::isfinite(*number) && *number >= low && *number <= high &&
        (!integral || std::trunc(*number) == *number)) cJSON_AddNumberToObject(out, name, *number);
    else cJSON_AddNullToObject(out, name);
}

void boolean(cJSON* out, const char* name, const Tag& tag) {
    const auto number = tag.number();
    if (number && (*number == 0 || *number == 1)) cJSON_AddBoolToObject(out, name, *number == 1);
    else cJSON_AddNullToObject(out, name);
}

void presence(cJSON* out, const char* name, const Tag& tag) {
    if (!tag.value || tag.is(10)) cJSON_AddBoolToObject(out, name, tag.value != nullptr);
    else cJSON_AddNullToObject(out, name);
}

bool identifier(std::string_view text) {
    const auto separator = text.find(':');
    return text.size() <= 96 && separator != text.npos && separator > 0 && separator + 1 < text.size() &&
        text.find(':', separator + 1) == text.npos &&
        std::all_of(text.begin(), text.end(), [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == ':' ||
                c == '_' || c == '-' || c == '.' || c == '/';
        });
}

void text(cJSON* out, const char* name, const Tag& tag, bool id = true) {
    const auto value = tag.text();
    if (value && (id ? identifier(*value) : !value->empty() && value->size() <= 96))
        setString(out, name, std::string(*value));
    else cJSON_AddNullToObject(out, name);
}

void target(cJSON* out, const char* name, const Tag& tag, bool absentIsFalse = false) {
    const auto number = tag.number();
    if (absentIsFalse && !tag.value) cJSON_AddBoolToObject(out, name, false);
    else if (number && std::isfinite(*number) && std::trunc(*number) == *number &&
        *number >= -std::ldexp(1.0, 63) && *number <= std::ldexp(1.0, 63))
        cJSON_AddBoolToObject(out, name, *number != -1);
    else cJSON_AddNullToObject(out, name);
}

void position(cJSON* out, const char* name, const std::array<std::optional<double>, 3>& coordinates) {
    if (!std::all_of(coordinates.begin(), coordinates.end(), [](auto value) {
        return value && *value >= INT32_MIN && *value <= INT32_MAX && std::trunc(*value) == *value;
    })) { cJSON_AddNullToObject(out, name); return; }
    auto* result = cJSON_AddObjectToObject(out, name);
    cJSON_AddNumberToObject(result, "x", *coordinates[0]);
    cJSON_AddNumberToObject(result, "y", *coordinates[1]);
    cJSON_AddNumberToObject(result, "z", *coordinates[2]);
}

void face(cJSON* out, const char* name, Tag tag) {
    if (!tag.is(10)) { cJSON_AddNullToObject(out, name); return; }
    auto* result = cJSON_AddObjectToObject(out, name);
    auto color = tag.member("SignTextColor");
    if (!color.value) color.value = tag.member("TextColor").value;
    numeric(result, "textColor", color);
    boolean(result, "ignoreLighting", tag.member("IgnoreLighting"));
    boolean(result, "hideGlowOutline", tag.member("HideGlowOutline"));
}

struct Property { Type type; const char* source; const char* output; double low, high; bool integral; };
constexpr Property properties[]{
    {MobSpawner,"RequiredPlayerRange","requiredPlayerRange",0,32767,true},
    {Banner,"Base","baseColor",0,255,true}, {Lectern,"page","page",0,INT32_MAX,true},
    {Lectern,"totalPages","totalPages",0,INT32_MAX,true}, {Note,"note","note",0,24,true},
    {Comparator,"OutputSignal","outputSignal",0,15,true}, {Skull,"SkullType","skullType",0,127,true},
    {Skull,"Rotation","rotation",-INFINITY,INFINITY,false}, {Skull,"MouthTickCount","mouthTicks",0,INT32_MAX,true},
    {Bed,"color","color",0,15,true}, {Bell,"Ticks","ticks",0,INT32_MAX,true}, {Bell,"Direction","direction",0,255,true},
    {Cauldron,"PotionId","potionId",INT16_MIN,INT16_MAX,true}, {Cauldron,"PotionType","potionType",INT16_MIN,INT16_MAX,true},
    {Cauldron,"CustomColor","customColor",INT32_MIN,INT32_MAX,true},
    {Piston,"Progress","progress",-INFINITY,INFINITY,false}, {Piston,"LastProgress","lastProgress",-INFINITY,INFINITY,false},
    {Piston,"State","state",0,3,true}, {Piston,"NewState","newState",0,3,true},
    {CreakingHeart,"Cooldown","cooldownTicks",0,INT32_MAX,true}, {EndGateway,"Age","ageTicks",0,INT32_MAX,true},
    {Brushable,"brush_direction","brushDirection",0,6,true}, {Brushable,"brush_count","brushCount",0,INT32_MAX,true},
    {EnchantingTable,"rott","rotation",-INFINITY,INFINITY,false},
    {CommandBlock,"LPCommandMode","lastPoweredCommandMode",0,65535,true},
    {CommandBlock,"SuccessCount","successCount",INT32_MIN,INT32_MAX,true},
    {CommandBlock,"TickDelay","tickDelay",0,INT32_MAX,true}};
struct Flag { Type type; const char* source; const char* output; };
constexpr Flag flags[]{
    {Skull,"DoingAnimation","animating"}, {Bell,"Ringing","ringing"}, {Beehive,"ShouldSpawnBees","shouldSpawnBees"},
    {Conduit,"Active","active"}, {Piston,"Sticky","sticky"}, {MovingBlock,"expanding","expanding"},
    {CommandBlock,"powered","powered"}, {CommandBlock,"auto","autoMode"}, {CommandBlock,"conditionMet","conditionMet"},
    {CommandBlock,"LPCondionalMode","lastPoweredConditional"}, {CommandBlock,"LPRedstoneMode","lastPoweredRedstone"},
    {CommandBlock,"TrackOutput","trackOutput"}, {CommandBlock,"ExecuteOnFirstTick","executeOnFirstTick"}};

void describe(cJSON* out, Type type, const Tag& root) {
    setString(out, "kind", kinds[type]);
    for (const auto& property : properties) if (property.type == type)
        numeric(out, property.output, root.member(property.source), property.low, property.high, property.integral);
    for (const auto& flag : flags) if (flag.type == type) boolean(out, flag.output, root.member(flag.source));
    switch (type) {
    case Sign: case HangingSign: {
        boolean(out, "waxed", root.member("IsWaxed"));
        auto front = root.member("FrontText");
        auto back = root.member("BackText");
        if (!front.value && !back.value && (root.member("SignTextColor").value || root.member("TextColor").value ||
            root.member("IgnoreLighting").value || root.member("HideGlowOutline").value)) front.value = root.value;
        face(out, "front", front);
        face(out, "back", back);
        break;
    }
    case MobSpawner: text(out, "entityId", root.member("EntityIdentifier")); break;
    case Furnace: case BlastFurnace: case Smoker:
        numeric(out, "burnTicks", root.member("BurnTime"), 0, INT16_MAX);
        numeric(out, "burnDurationTicks", root.member("BurnDuration"), 0, INT16_MAX);
        numeric(out, "cookTicks", root.member("CookTime"), 0, INT16_MAX);
        break;
    case Banner: {
        const auto list = root.member("Patterns");
        if (list.value && (!list.is(9) || list.size() > 64)) { cJSON_AddNullToObject(out, "patterns"); break; }
        auto* patterns = cJSON_AddArrayToObject(out, "patterns");
        const auto count = list.value ? list.size() : 0;
        for (size_t index = 0; index < count; ++index) {
            auto* row = cJSON_CreateObject();
            const auto layer = list.element(index);
            text(row, "pattern", layer.member("Pattern"), false);
            numeric(row, "color", layer.member("Color"), 0, 255);
            cJSON_AddItemToArray(patterns, row);
        }
        break;
    }
    case Campfire: {
        auto* timers = cJSON_AddArrayToObject(out, "cookTicks");
        for (const char* name : {"ItemTime1", "ItemTime2", "ItemTime3", "ItemTime4"}) {
            auto row = object();
            numeric(row.get(), "tick", root.member(name), 0, INT32_MAX);
            cJSON_AddItemToArray(timers, cJSON_DetachItemFromObjectCaseSensitive(row.get(), "tick"));
        }
        break;
    }
    case Lectern: {
        const auto book = root.member("book");
        if (!book.value && !root.member("page").value && !root.member("totalPages").value && !root.member("hasBook").value)
            cJSON_AddBoolToObject(out, "hasBook", false);
        else if (book.is(10)) boolean(out, "hasBook", root.member("hasBook"));
        else cJSON_AddNullToObject(out, "hasBook");
        break;
    }
    case Jukebox: presence(out, "hasRecord", root.member("RecordItem")); break;
    case FlowerPot:
        presence(out, "hasPlant", root.member("PlantBlock"));
        text(out, "plantId", root.member("PlantBlock").member("name"));
        break;
    case ItemFrame: case GlowItemFrame:
        presence(out, "hasItem", root.member("Item"));
        numeric(out, "rotation", root.member("Item").is(10) ? root.member("ItemRotation") : Tag{nullptr, root.tables},
            -INFINITY, INFINITY, false);
        break;
    case DecoratedPot: {
        const auto list = root.member("sherds");
        if (!list.is(9) || list.size() != 4) { cJSON_AddNullToObject(out, "sherds"); break; }
        auto* sherds = cJSON_AddArrayToObject(out, "sherds");
        for (size_t index = 0; index < 4; ++index) {
            auto row = object();
            text(row.get(), "id", list.element(index));
            cJSON_AddItemToArray(sherds, cJSON_DetachItemFromObjectCaseSensitive(row.get(), "id"));
        }
        break;
    }
    case Beehive: {
        const auto occupants = root.member("Occupants");
        if (!occupants.value) cJSON_AddNumberToObject(out, "occupantCount", 0);
        else if (occupants.is(9) && occupants.size() <= 4096) cJSON_AddNumberToObject(out, "occupantCount", occupants.size());
        else cJSON_AddNullToObject(out, "occupantCount");
        break;
    }
    case Conduit: target(out, "hasTarget", root.member("Target")); break;
    case Lodestone: {
        const auto handle = root.member("trackingHandle");
        numeric(out, "trackingHandle", handle);
        const auto* value = cJSON_GetObjectItemCaseSensitive(out, "trackingHandle");
        if (!handle.value || cJSON_IsNumber(value)) cJSON_AddBoolToObject(out, "hasTrackingHandle", handle.value != nullptr);
        else cJSON_AddNullToObject(out, "hasTrackingHandle");
        break;
    }
    case ChiseledBookshelf: {
        const auto items = root.member("Items");
        const auto slot = root.member("LastInteractedSlot");
        if (!items.value && !slot.value) cJSON_AddBoolToObject(out, "hasBooks", false);
        else if (items.is(9) && items.size() > 0 && items.size() <= 4096) cJSON_AddBoolToObject(out, "hasBooks", true);
        else cJSON_AddNullToObject(out, "hasBooks");
        numeric(out, "lastInteractedSlot", slot, 0, 6);
        break;
    }
    case MovingBlock:
        text(out, "blockId", root.member("movingBlock").member("name"));
        text(out, "extraBlockId", root.member("movingBlockExtra").member("name"));
        position(out, "pistonPos", {root.member("pistonPosX").number(), root.member("pistonPosY").number(),
            root.member("pistonPosZ").number()});
        presence(out, "hasMovingEntity", root.member("movingEntity"));
        break;
    case CreakingHeart: target(out, "hasSpawnedCreaking", root.member("SpawnedCreakingID"), true); break;
    case EndGateway: {
        const auto portal = root.member("ExitPortal");
        if (portal.is(9) && portal.size() == 3)
            position(out, "exitPortal", {portal.element(0).number(), portal.element(1).number(), portal.element(2).number()});
        else if (portal.is(11) && portal.size() == 3) {
            const auto* data = field<const void*>(portal.value, abi::NativeTag_vectorBegin);
            position(out, "exitPortal", {double(field<int32_t>(data, 0)), double(field<int32_t>(data, 4)),
                double(field<int32_t>(data, 8))});
        } else cJSON_AddNullToObject(out, "exitPortal");
        break;
    }
    case Brushable:
        text(out, "blockId", root.member("type"));
        presence(out, "hasItem", root.member("item"));
        break;
    default: break;
    }
}

}

void BlockEntities::install(Signatures& signatures) {
    if (installed) return;
    const auto& image = signatures.image();
    lookup = signatures.resolve("BlockSource_getBlockActor");
    construct = signatures.resolve("BlockEntity_tagCtor");
    destroy = signatures.resolve("BlockEntity_tagDestructor");
    const auto owner = signatures.resolve("BlockEntity_packetOwner");
    const auto context = signatures.resolve("BlockEntity_saveContext");
    if (image.branch(owner + 0x2c) != construct || image.branch(owner + 0xbc) != destroy ||
        image.branch(owner + 0x34) != context || image.pageAddress(construct, construct + 4) !=
            signatures.resolve("NativeTag_CompoundTagTable"))
        throw Error("game_signature", "方块实体标签的构造、保存上下文或析构关系已变化");
    for (size_t index = 0; index < tagNames.size(); ++index) {
        const auto name = "NativeTag_" + std::string(tagNames[index]) + "TagTable";
        tags[index] = signatures.resolve(name);
        signatures.resolve(name + "Writer");
        signatures.resolve(name + "Type");
    }
    signatures.resolve("NativeTag_CompoundLayout");
    signatures.resolve("NativeTag_ListLayout");
    for (size_t index = 0; index < typeNames.size(); ++index) {
        const auto name = std::string(typeNames[index]);
        if (index >= BrewingStand) tables[index] = signatures.resolve(name + "BlockActor_vtable");
        else {
            tables[index] = signatures.resolve("BlockEntity_" + name + (name.ends_with("Block") ? "ActorTable" : "BlockActorTable"));
            saves[index] = signatures.resolve("BlockEntity_" + name + "Save");
            if (image.pointer(tables[index] + abi::BlockEntity_saveSlot * 8) != saves[index])
                throw Error("game_signature", "方块实体保存槽与类型入口不一致");
        }
    }
    signatures.resolve("BlockActor_positionLayoutWitness");
    signatures.resolve("BrewingStandBlockActor_cookTimeWitness");
    signatures.resolve("BeaconBlockActor_activityWitness");
    chestTable = signatures.resolve("BlockEntity_ChestBlockActorTable");
    chestSave = image.pointer(chestTable + abi::BlockEntity_saveSlot * sizeof(uintptr_t));
    installed = true;
}

void BlockEntities::append(cJSON* cell, void* source, int32_t x, int32_t y, int32_t z, bool preserveNbt) const {
    const std::string identifier = stringField(cell, "id");
    std::optional<Type> type = typeFor(identifier);
    bool chest = preserveNbt && (identifier == "minecraft:chest" || identifier == "minecraft:trapped_chest");
    const auto unavailable = [&](const char* error) {
        cJSON_AddNullToObject(cell, "blockEntity");
        setString(cell, "blockEntityError", error);
    };
    if (!type && !chest) {
        if (preserveNbt) cJSON_AddNullToObject(cell, "blockEntity");
        else unavailable("block_entity_unsupported");
        return;
    }
    const std::array<int32_t, 3> coordinates{x, y, z};
    const auto* actor = reinterpret_cast<const void*(*)(void*, const void*)>(lookup)(source, coordinates.data());
    uintptr_t expectedTable = chestTable;
    if (type) expectedTable = tables[*type];
    if (!actor || field<uintptr_t>(actor, 0) != expectedTable ||
        field<std::array<int32_t, 3>>(actor, abi::BlockEntity_position) != coordinates) {
        unavailable("block_entity_unavailable");
        return;
    }
    auto result = object();
    bool nativeTag = chest;
    if (type && *type < BrewingStand) nativeTag = true;
    if (nativeTag) {
        alignas(8) std::array<unsigned char, abi::BlockEntity_tagBytes> bytes{};
        reinterpret_cast<void(*)(void*)>(construct)(bytes.data());
        const std::unique_ptr<void, void(*)(void*)> retire(bytes.data(), reinterpret_cast<void(*)(void*)>(destroy));
        const uint8_t context = 1;
        uintptr_t saveAddress = chestSave;
        if (type) saveAddress = saves[*type];
        const bool saved = reinterpret_cast<bool(*)(const void*, void*, const uint8_t*)>(saveAddress)(actor, bytes.data(), &context);
        const Tag root{bytes.data(), tags};
        if ((!saved && (!type || *type > MobSpawner)) || !root.is(10) ||
            !field<size_t>(bytes.data(), abi::NativeTag_compoundSize)) {
            unavailable("block_entity_unavailable");
            return;
        }
        if (type) describe(result.get(), *type, root);
        else setString(result.get(), "kind", "chest");
        if (preserveNbt) {
            Json raw = encodeNativeTag(root, 0);
            cJSON_AddItemToObject(result.get(), "rawNbt", raw.release());
        }
    } else {
        assert(type);
        const bool brewing = *type == BrewingStand;
        const auto value = field<int32_t>(actor, brewing ? abi::BlockEntity_brewTicks : abi::BlockEntity_beaconLevels);
        const auto sky = brewing ? uint8_t{0} : field<uint8_t>(actor, abi::BlockEntity_beaconSkyClear);
        if (value < 0 || value > (brewing ? 400 : 4) || sky > 1) { unavailable("block_entity_unavailable"); return; }
        setString(result.get(), "kind", kinds[*type]);
        cJSON_AddNumberToObject(result.get(), brewing ? "brewTicks" : "levels", value);
        if (!brewing) cJSON_AddBoolToObject(result.get(), "skyClear", sky == 1);
        cJSON_AddBoolToObject(result.get(), "active", value > 0 && (brewing || sky == 1));
    }
    cJSON_AddItemToObject(cell, "blockEntity", result.release());
}

}
