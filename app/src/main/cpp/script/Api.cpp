#include "Api.h"
#include "platform/crypto/Crypto.h"
#include <zlib.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <tuple>
#include <sys/syscall.h>
#include <unistd.h>

namespace infinite::script {
namespace {
constexpr size_t codecLimit = 48 * 1024;
const std::pair<const char*, const char*> serviceMethods[] = {
    {"scriptStoreGet", "s"}, {"scriptStorePut", "sss"}, {"scriptStoreRemove", "s"},
    {"scriptStoreClear", ""}, {"scriptThreadInfo", ""}, {"scriptThreadName", "s"},
    {"scriptCodec", "ssssi"}, {"activateScriptLabels", ""},
    {"scriptMediaCreate", "sii"}, {"scriptMediaPlay", "ii"}, {"scriptMediaRelease", "i"},
    {"scriptMediaStop", "i"}, {"scriptMediaIsPlaying", "i"},
    {"scriptMediaGetPaused", "i"}, {"scriptMediaSetPaused", "ii"},
    {"scriptMediaGetVolume", "i"}, {"scriptMediaSetVolume", "in"},
    {"scriptMediaGetMute", "i"}, {"scriptMediaSetMute", "ii"},
    {"scriptMediaGetPosition", "i"}, {"scriptMediaSetPosition", "ii"},
    {nullptr, nullptr}
};
void validate(const Value& input, const char* signature) {
    if (input.size() != std::strlen(signature) + 1)
        throw Error("script_argument", "脚本参数数量不符");
    for (int index = 0; signature[index]; ++index) {
        const auto& item = input[index + 1];
        const auto valid = signature[index] == 's' ? item.is_string() :
            item.is_number() && std::isfinite(item.number()) &&
            (signature[index] != 'i' || (item.number() >= INT32_MIN && item.number() <= INT32_MAX &&
                std::floor(item.number()) == item.number()));
        if (!valid) throw Error("script_argument", "脚本参数类型不符 " + std::to_string(index + 1));
    }
}
}

const std::pair<const char*, const char*> Api::sharedMethods[] = {
    {"requestPackLibrary", ""}, {"requestResourceState", "i"}, {"takeGameQueryResult", "s"},
    {"getGameCompatibilityStatus", ""}, {"getRuntimeVersion", ""}, {"showScriptToast", "si"},
    {"getInventorySlot", "si"}, {"getHeldItem", "s"}, {"findInventoryItems", "ssi"},
    {"summarizeInventory", "s"}, {"diffInventory", "ss"},
    {"requestWorldIdentity", ""}, {"requestPlayerView", ""},
    {"requestPlayerInventory", ""}, {"readScriptInventory", ""},
    {"requestEquipment", "i"},
    {"requestEquipmentInspection", "ii"},
    {"requestInventoryEnchantments", "i"}, {"requestInventoryRarity", "i"},
    {"requestInventoryCustomName", "i"}, {"requestInventoryUseProperties", "i"},
    {"requestInventoryStackInfo", "ii"}, {"requestInventoryBlockMapping", "i"},
    {"requestInventoryBlockRestrictions", "i"}, {"requestInventoryShulkerContents", "i"},
    {"requestInventoryCrossbowCharge", "i"},
    {"requestPlayerEnvironment", ""}, {"readScriptEnvironment", "iii"},
    {"requestBlockAtOffset", "iii"}, {"requestBlockState", "iiis"},
    {"requestBlockBatch", "s"}, {"requestBlockDetails", "si"}, {"requestWorldBlockBatch", "sis"},
    {"requestBlockRay", "nnnnnn"},
    {"requestRegionBlocks", "iiiiiiiis"}, {"requestColumnBatch", "s"}, {"requestSurfaceBatch", "ss"},
    {"requestStandingColumns", "ss"},
    {"requestStructureCandidate", "siii"},
    {"getItemDisplayName", "si"}, {"scriptBlockName", "si"}, {"scriptEntityName", "s"},
    {"requestRecipeCatalog", ""}, {"requestRecipeById", "s"}, {"requestStationRecipes", "sii"},
    {"requestItemRecipes", "si"}, {"requestCraftingPlan", "siis"},
    {"requestRecipeUses", "siii"}, {"requestCatalogSearch", "sii"},
    {"requestPlayerEffects", ""}, {"requestCameraPerspective", ""},
    {"requestMovementInput", ""},
    {"requestMountState", ""}, {"requestFishingFloat", ""},
    {"requestHudState", ""}, {"requestMiningState", ""},
    {"requestItemUseState", ""}, {"requestInteractionRange", ""},
    {"requestAim", ""}, {"requestAimDetails", ""},
    {"requestAtlasTravelState", ""}, {"requestChestMemoryPage", "sii"}, {"toggleChestMemory", ""},
    {"getCrosshairTarget", ""}, {"toggleCrosshairBlockInfo", ""},
    {"getRecentSounds", ""}, {"toggleSoundSubtitles", ""}, {"toggleSoundCompass", ""}, {"toggleSoundShaping", ""}, {"toggleSpatialAudio", ""},
    {"getPreviewedShulker", ""}, {"toggleShulkerPreview", ""}, {"getFishingStatistics", ""},
    {"getChunkGridMode", ""}, {"configureChunkGridMode", "s"}, {"toggleChunkGrid", ""},
    {"getFeatureEnabled", "s"}, {"toggleTrajectoryPreview", ""}, {"toggleHotbarRefill", ""}, {"toggleAutoTool", ""},
    {"toggleAutoFarmer", ""}, {"toggleAutoBreed", ""},
    {"readChestPagerStatus", ""}, {"listChestPagerPages", ""}, {"readChestPagerPage", "is"},
    {"readChestPagerWindow", "is"}, {"readChestPagerInventory", "s"}, {"toggleChestPager", ""},
    {"configureProjectionPrinterRate", "i"}, {"getProjectionPrinterRate", ""}, {"getProjectionState", ""},
    {"getPrinterState", ""}, {"getProjectionMaterials", "ii"}, {"getCameraPresentationState", ""},
    {"getHeartTrailSettings", ""}, {"getDepthOfFieldSettings", ""},
    {"toggleHitEffect", ""}, {"toggleDynamicLight", ""}, {"toggleFreeCam", ""}, {"toggleMotionTrails", ""}, {"toggleNightSkyWonder", ""},
    {"toggleUnderwaterCaustics", ""}, {"toggleDeathDissolve", ""}, {"toggleWeatherEnhancement", ""},
    {"toggleSubtleEffects", ""}, {"toggleDepthOfFieldPreservingSettings", ""}, {"toggleHeartTrail", ""},
    {"toggleEntityOutline", ""}, {"toggleWeaponActionTrail", ""}, {"toggleToolGlow", ""}, {"toggleDroppedItem3D", ""}, {"toggleFirstPersonItemAnimation", ""}, {"toggleBarrelRoll", ""},
    {"configureHeartTrail", "nnnn"}, {"configureDepthOfField", "nnn"},
    {"getPlayerRenderLayers", ""}, {"configurePlayerRenderLayers", "nnn"}, {"togglePlayerRender", ""},
    {"configureRenderScale", "sn"}, {"getRenderScale", "s"}, {"configureRenderStyle", "ssn"},
    {"getRenderStyle", "s"}, {"getClientVisualSettings", ""}, {"configureClientVisuals", "s"},
    {nullptr, nullptr}
};

Api::Api(const std::filesystem::path& directory, const std::string& filename, Shared shared,
    std::function<void(std::string)> log)
    : files(directory / ".data" / filename), settingsPath(directory / ".settings" / (filename + ".json")),
      shared(std::move(shared)), log(std::move(log)) {
    createDirectoryTree(settingsPath.parent_path());
    const auto status = std::filesystem::symlink_status(settingsPath);
    if (std::filesystem::exists(status)) {
        if (!std::filesystem::is_regular_file(status) || std::filesystem::hard_link_count(settingsPath) != 1)
            throw Error("script_store", "脚本设置文件被重定向");
        settings = Value::parse(readFile(settingsPath, 64 * 1024));
        if (!settings.is_object()) throw Error("script_store", "脚本设置格式无效");
    }
}

void Api::save(Value next) {
    const auto bytes = next.dump();
    if (next.size() > 256 || bytes.size() > 64 * 1024) throw Error("script_quota", "脚本设置超出限制");
    publishFile(settingsPath, bytes);
    settings = std::move(next);
}

Value Api::call(const Value& arguments) {
    if (!arguments.is_array() || arguments.empty() || !arguments[0].is_string())
        throw Error("script_argument", "脚本调用格式无效");
    const auto name = argument(arguments, 0);
    // A reader's lifetime ends even when a script has spent its call quota.
    if (name == "$inventoryWatch" || name == "$hotbarWatch") return shared(name, arguments);
    const auto now = std::chrono::steady_clock::now();
    if (now - window >= std::chrono::seconds(1)) { window = now; calls = 0; }
    if (++calls > 80) throw Error("script_rate", "bridge rate limit");
    if (name == "$methods") {
        validate(arguments, "");
        auto result = Value::array();
        for (const auto* table : {serviceMethods, Files::methods, sharedMethods})
            for (auto* entry = table; entry->first; ++entry) result.push_back(entry->first);
        return result;
    }
    if (name == "$labels" || name == "$drawing" || name == "$chunkGrid") return shared(name, arguments);
    if (name == "$spatialAudio") {
        validate(arguments, "s");
        return shared(name, arguments);
    }
    if (name == "$trajectorySnapshot" || name == "$trajectoryLaunchState") {
        validate(arguments, "");
        return shared(name, arguments);
    }
    if (name == "$inventoryWrite" || name == "$chestPager" || name == "$building" ||
        name == "$playerAction" || name == "$rankTools") {
        validate(arguments, "s");
        return shared(name, arguments);
    }
    if (name == "$drawView") {
        validate(arguments, "s");
        return shared(name, arguments);
    }
    if (name == "$entities") {
        validate(arguments, "iss");
        return shared(name, arguments);
    }
    if (name == "$inventoryEvents") {
        validate(arguments, "sss");
        return shared(name, arguments);
    }
    if (name == "$log") {
        validate(arguments, "s");
        log(truncateText(argument(arguments, 1), 500));
        return nullptr;
    }
    const char* signature = nullptr;
    for (const auto* table : {serviceMethods, Files::methods, sharedMethods})
        for (auto* entry = table; entry->first; ++entry) if (name == entry->first) signature = entry->second;
    if (!signature) throw Error("script_api", "unknown API " + name);
    validate(arguments, signature);
    if (name.starts_with("scriptFs")) return files.call(name, arguments);
    if (name == "scriptCodec") return codec(arguments);
    if (name.starts_with("scriptMedia")) return media(arguments);
    if (name == "scriptThreadInfo") {
        return Value{{"name", threadName}, {"id", std::to_string(::syscall(SYS_gettid))}};
    }
    if (name == "scriptThreadName") {
        const auto next = argument(arguments, 1);
        if (blank(next) || textLength(next) > 64)
            throw Error("script_argument", "线程名称无效");
        threadName = next;
        return nullptr;
    }
    if (name == "scriptStoreGet") {
        const auto stored = settings.find(argument(arguments, 1));
        return stored ? *stored : Value{};
    }
    if (name == "scriptStoreClear") { save(Value::object()); return nullptr; }
    if (name == "scriptStorePut" || name == "scriptStoreRemove") {
        const auto key = argument(arguments, 1);
        Value next = settings.copy();
        next.erase(key);
        if (name == "scriptStorePut") {
            const auto type = argument(arguments, 2), data = argument(arguments, 3);
            if (key.empty() || textLength(key) > 128 || textLength(data) > 16384 ||
                (type != "String" && type != "Int" && type != "Long" && type != "Float" && type != "Double" && type != "Boolean"))
                throw Error("script_argument", "脚本设置参数无效");
            next.set(key, {{"type", type}, {"value", data}});
        }
        save(std::move(next));
        return nullptr;
    }
    return shared(name, arguments);
}

Value Api::media(const Value& args) {
    constexpr int supportedModeBits = 0x01 | 0x08; // LOOP_OFF and 2D
    const std::string& method = argument(args, 0);
    std::string bytes;
    std::string name;
    if (method == "scriptMediaCreate") {
        const std::string& source = argument(args, 1);
        const int binary = args[2].integer();
        const int mode = args[3].integer();
        if ((mode & ~supportedModeBits) != 0) throw Error("script_audio", "unsupported script audio mode");
        if (binary == 0) std::tie(name, bytes) = files.readMedia(source);
        else if (binary == 1) bytes = unhex(source);
        else throw Error("script_audio", "invalid script audio flag");
        if (bytes.empty()) throw Error("script_audio", "script audio is empty");
    } else if (method == "scriptMediaSetPaused" || method == "scriptMediaSetMute" || method == "scriptMediaPlay") {
        const int flag = args[2].integer();
        if (flag != 0 && flag != 1) throw Error("script_audio", "invalid script audio flag");
    } else if (method == "scriptMediaSetVolume") {
        const double volume = args[2].number();
        if (volume < 0 || volume > 1) throw Error("script_audio", "script audio volume is outside 0 to 1");
    }
    if (!playback) playback = openPlayback();
    if (method == "scriptMediaCreate") return playback(Value::array({method, name}), bytes);
    return playback(args, {});
}

Value Api::codec(const Value& args) {
    const auto operation = argument(args, 1), input = unhex(argument(args, 2));
    const auto level = args[5].integer();
    std::string output;
    if (operation == "md5" || operation == "sha1" || operation == "sha256" || operation == "sha384" || operation == "sha512") {
        crypto::Digest algorithm = crypto::Digest::Sha512;
        if (operation == "md5") algorithm = crypto::Digest::Md5;
        else if (operation == "sha1") algorithm = crypto::Digest::Sha1;
        else if (operation == "sha256") algorithm = crypto::Digest::Sha256;
        else if (operation == "sha384") algorithm = crypto::Digest::Sha384;
        try {
            output = crypto::digest(algorithm, input);
        } catch (const Error&) {
            throw Error("script_codec", "摘要计算失败");
        }
    } else if (operation == "compress" || operation == "uncompress") {
        if (operation == "compress" && (level < -1 || level > 9)) throw Error("script_argument", "压缩级别无效");
        output.resize(operation == "compress" ? compressBound(input.size()) : codecLimit);
        uLongf size = output.size();
        const auto* bytes = reinterpret_cast<const Bytef*>(input.data());
        auto* destination = reinterpret_cast<Bytef*>(output.data());
        const auto result = operation == "compress" ? ::compress2(destination, &size, bytes, input.size(), level) :
            ::uncompress(destination, &size, bytes, input.size());
        if (result != Z_OK) throw Error("script_codec", "压缩数据无效或超过 48 KiB");
        output.resize(size);
    } else if (operation == "encrypt" || operation == "decrypt") {
        auto key = unhex(argument(args, 3)), iv = unhex(argument(args, 4));
        crypto::Wipe wipe(key);
        if ((level != 16 && level != 24 && level != 32) || key.size() != static_cast<size_t>(level) || iv.size() != 16)
            throw Error("script_argument", "AES 密钥或向量长度无效");
        crypto::Cbc cipher;
        output.resize(input.size() + crypto::aesBlockSize);
        int size = 0;
        int tail = 0;
        if (!cipher.start(key, iv, operation == "encrypt") ||
            !cipher.update(input, output.data(), size) ||
            !cipher.finish(output.data() + size, tail)) {
            throw Error("script_codec", "AES 数据或填充无效");
        }
        output.resize(size + tail);
    } else throw Error("script_argument", "unknown codec");
    if (output.size() > codecLimit) throw Error("script_quota", "编码结果超过 48 KiB");
    return crypto::hex(output);
}

}
