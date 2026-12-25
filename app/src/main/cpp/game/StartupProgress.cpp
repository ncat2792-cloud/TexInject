#include "StartupProgress.h"
#include "EngineTypes.h"
#include "generated/Layout.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>

namespace infinite::game {
namespace {

StartupProgress* activeObserver = nullptr;

constexpr int32_t kStageMaxBasic = 8;
constexpr int32_t kStageMaxCocos = 18;
constexpr int64_t kSpeedLifetimeMs = 5000;
constexpr size_t kMaxLogEntries = 128;
constexpr size_t kMaxEventBytes = 80;
constexpr size_t kMaxPatchStateBytes = 40;
constexpr size_t kMaxDictMask = 15;
constexpr size_t kDictEntryBytes = 40;
constexpr size_t kCocosTouchInvokeSlotOffset = 0x30;

using ChangeFn = void (*)(void*, int32_t);
using NotifyFn = void (*)(void*, const void*, const void*);
using NotifyNoArgFn = void (*)(void*, const void*);
using NotifyCstrFn = void (*)(void*, const void*, const char*);
using CocosTickFn = void (*)(void*, float);

void changeHook(void* machine, int32_t stage) { activeObserver->onStageChange(machine, stage); }
void progressHook(void* manager, const void* event, const void* payload) { activeObserver->onProgressEvent(manager, event, payload); }
void promptHook(void* manager, const void* event, const void* payload) { activeObserver->onPromptEvent(manager, event, payload); }
void noArgHook(void* manager, const void* event) { activeObserver->onNoArgEvent(manager, event); }
void cocosTickHook(void* director, float delta) { activeObserver->onCocosTick(director, delta); }

void* patchOriginals[6]{};
template <size_t Index>
void patchStateHook(void* manager, const void* event, const char* arg) {
    activeObserver->onPatchStateEvent(manager, event, arg, __atomic_load_n(&patchOriginals[Index], __ATOMIC_ACQUIRE));
}

std::string_view readEventName(const void* event) noexcept {
    if (!event) return {};
    std::string_view name = stringView(event);
    if (name.size() > kMaxEventBytes) name = name.substr(0, kMaxEventBytes);
    while (!name.empty() && (name.front() == '*' || name.front() == ',' || name.front() == '"' || name.front() == '$')) {
        name.remove_prefix(1);
    }
    return name;
}

bool isSignedDigits(std::string_view value) noexcept {
    if (value.empty() || value.size() > 12) return false;
    const size_t start = value.front() == '-' ? 1 : 0;
    if (start >= value.size()) return false;
    for (size_t i = start; i < value.size(); ++i) {
        if (value[i] < '0' || value[i] > '9') return false;
    }
    return true;
}

struct PatchProgress {
    int32_t percent = -1;
    int32_t speed = 0;
    int64_t curBytes = -1;
    int64_t totalBytes = -1;
};

int64_t readDictBytes(const uint8_t* entry, uint32_t type) noexcept {
    if (type == 2) return field<int64_t>(entry, 32);
    if (type != 4) return -1;
    const double raw = field<double>(entry, 32);
    return (std::isfinite(raw) && raw >= 0.0 && raw < 9e18) ? static_cast<int64_t>(raw) : -1;
}

PatchProgress readProgressDict(const void* payload) noexcept {
    if (!payload) return {};
    const size_t mask = field<size_t>(payload, 0);
    if (mask < 3 || mask > kMaxDictMask || (mask & (mask + 1)) != 0) return {};
    const uint8_t* controls = field<const uint8_t*>(payload, 16);
    const uint8_t* entries = field<const uint8_t*>(payload, 24);
    if (!controls || !entries || controls[mask] != 0xff) return {};
    PatchProgress result;
    for (size_t i = 0; i < mask; ++i) {
        if (controls[i] >= 0x80) continue;
        const uint8_t* entry = entries + i * kDictEntryBytes;
        if (entry[0] & 1u) continue;
        const size_t keyLen = entry[0] >> 1;
        if (keyLen != 3 && keyLen != 5) continue;
        const std::string_view key(reinterpret_cast<const char*>(entry + 1), keyLen);
        const uint32_t type = field<uint32_t>(entry, 24);
        if (key == "ratio" && type == 4) {
            const double value = field<double>(entry, 32);
            if (std::isfinite(value) && value >= 0.0 && value <= 100.0) result.percent = static_cast<int32_t>(value);
        } else if (key == "speed" && type == 2) {
            const int64_t rate = field<int64_t>(entry, 32);
            if (rate > 0 && rate <= INT32_MAX) result.speed = static_cast<int32_t>(rate);
        } else if (key == "cur") {
            const int64_t bytes = readDictBytes(entry, type);
            if (bytes >= 0) result.curBytes = bytes;
        } else if (key == "total") {
            const int64_t bytes = readDictBytes(entry, type);
            if (bytes > 0) result.totalBytes = bytes;
        }
    }
    return result;
}

}

int64_t StartupProgress::steadyNowMs() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

int64_t StartupProgress::wallNowMs() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

void StartupProgress::appendLogLocked(std::string message, bool error) {
    if (message.empty()) return;
    if (rich.logs.size() >= kMaxLogEntries) rich.logs.pop_front();
    rich.logs.push_back({++rich.logSequence, wallNowMs(), error, std::move(message)});
}

void StartupProgress::updateStatusLocked(std::string_view state, std::string_view message, int32_t minProgress) {
    if (state != "patch_progress" || rich.patchState != "patch_progress") {
        rich.downloadPercent = -1;
        rich.downloadBps = -1;
        rich.downloadSampleMs = 0;
        rich.downloadCurBytes = -1;
        rich.downloadTotalBytes = -1;
        rich.lastLoggedPercent = -1;
    }
    const bool changed = state != rich.patchState || message != rich.statusMessage;
    rich.patchState = std::string(state);
    rich.statusMessage = std::string(message);
    if (minProgress >= 0) rich.progress = std::clamp(std::max(rich.progress, minProgress), 0, 100);
    if (changed) appendLogLocked(std::string(message) + " [" + std::string(state) + "]", rich.failed);
}

void StartupProgress::markFailureLocked(const char* state, std::string_view message) {
    if (enteredHall.load(std::memory_order_acquire)) return;
    if (rich.patchState == "force_update" || rich.patchState == "out_of_storage" ||
        rich.patchState == "patchlistdownloadfail" || rich.patchState == "patchdownloaderr") return;
    rich.failed = true;
    updateStatusLocked(state, message);
}

void StartupProgress::applyStageLocked(int32_t stage) {
    rich.stage = stage;
    if (rich.failed) {
        const bool loginResumed = rich.patchState == "login_failed" && stage >= 11 && stage <= 18;
        const bool downloadResumed = rich.patchState == "patch_retry" && stage >= 8;
        if (!loginResumed && !downloadResumed) return;
        rich.failed = false;
    }
    if (stage >= 8) rich.patchPromptEvent = false;
    if (stage < 8 && rich.patchState == "need_update") return;
    switch (stage) {
    case 0: updateStatusLocked("boot", "正在启动游戏…", 5); break;
    case 1: case 2: case 3: case 4: updateStatusLocked("checking", "正在检查版本与服务器信息…", 15); break;
    case 5: updateStatusLocked("patchlistdownload", "正在检查网易资源包更新…", 28); break;
    case 6: case 7:
        if (rich.patchState == "patch_progress" || rich.patchState == "unzip" ||
            rich.patchState == "checkmd5" || rich.patchState == "waitmergeresource") break;
        updateStatusLocked(stage == 6 ? "patch_update" : "applying",
            stage == 6 ? "正在下载并更新游戏资源…" : "正在应用游戏资源…", stage == 6 ? 55 : 72);
        break;
    case 8: updateStatusLocked("reload_script", "资源准备完成，正在初始化脚本…", 80); break;
    case 9: case 10: updateStatusLocked("login_view", "更新完成，正在进入游戏登录…", 86); break;
    case 11: case 12: case 13: updateStatusLocked("unisdk", "正在校验账号会话…", 91); break;
    case 14: case 15: case 16: case 17: updateStatusLocked("authenticating", "正在连接网易大厅服务器…", 95); break;
    case 18: updateStatusLocked("entering_hall", "认证成功，正在进入大厅…", 97); break;
    default: break;
    }
}

void StartupProgress::installOptionalPatches(Signatures& signatures, HookManager& hooks) {
    try {
        hooks.install(signatures.resolve("StartupLauncher_notifyNoArg"), reinterpret_cast<void*>(noArgHook), &originalNoArg);
    } catch (const Error&) {}
    static constexpr const char* names[6] = {
        "StartupLauncher_patchStateList", "StartupLauncher_patchStateListFail", "StartupLauncher_patchStateCheck",
        "StartupLauncher_patchStateUnzip", "StartupLauncher_patchStateDownloadErr", "StartupLauncher_patchStateFinish"
    };
    void* callbacks[6] = {
        reinterpret_cast<void*>(patchStateHook<0>), reinterpret_cast<void*>(patchStateHook<1>),
        reinterpret_cast<void*>(patchStateHook<2>), reinterpret_cast<void*>(patchStateHook<3>),
        reinterpret_cast<void*>(patchStateHook<4>), reinterpret_cast<void*>(patchStateHook<5>)
    };
    for (size_t i = 0; i < 6; ++i) {
        try {
            hooks.install(signatures.resolve(names[i]), callbacks[i], &patchOriginals[i]);
        } catch (const Error&) {}
    }
}

void StartupProgress::installCocos(Signatures& signatures, HookManager& hooks) {
    if (cocosInstalled.load(std::memory_order_acquire)) return;
    try {
        const uintptr_t tick = signatures.resolve("StartupLauncher_cocosTick");
        const uintptr_t textTable = signatures.resolve("StartupLauncher_cocosTextTable");
        const uintptr_t labelTable = signatures.resolve("StartupLauncher_cocosLabelTable");
        hooks.install(tick, reinterpret_cast<void*>(cocosTickHook), &originalCocosTick);
        cocosTextTable = textTable;
        cocosLabelTable = labelTable;
        try {
            const uintptr_t touchTable = signatures.resolve("StartupLauncher_cocosTouchCallbackTable");
            const uintptr_t touchInvoke = signatures.resolve("StartupLauncher_cocosTouchCallbackInvoke");
            if (signatures.image().pointer(touchTable + kCocosTouchInvokeSlotOffset) == touchInvoke) {
                cocosTouchTable = touchTable;
                cocosTouchInvoke = touchInvoke;
                cocosTouchReady.store(true, std::memory_order_release);
            }
        } catch (const Error&) {}
        cocosInstalled.store(true, std::memory_order_release);
    } catch (const Error&) {}
}

void StartupProgress::install(Signatures& signatures, HookManager& hooks) {
    if (installedFlag.load(std::memory_order_acquire)) return;
    const uintptr_t machine = signatures.resolve("StartupLauncher_machine");
    const uintptr_t manager = signatures.resolve("StartupLauncher_notifyManager");
    const int32_t stage = field<int32_t>(reinterpret_cast<const void*>(machine), abi::StartupLauncher_stageOffset);
    if (stage < 0 || stage > kStageMaxBasic) throw Error("startup_progress", "游戏启动器初始阶段无效");
    machineAddress = machine;
    managerAddress = manager;
    activeObserver = this;
    hooks.install(signatures.resolve("StartupLauncher_loginChange"), reinterpret_cast<void*>(changeHook), &originalChange);
    hooks.install(signatures.resolve("StartupLauncher_notifyString"), reinterpret_cast<void*>(promptHook), &originalPrompt);
    hooks.install(signatures.resolve("StartupLauncher_notifyDict"), reinterpret_cast<void*>(progressHook), &originalProgress);
    installOptionalPatches(signatures, hooks);
    installCocos(signatures, hooks);
    {
        std::lock_guard lock(mutex);
        rich = RichState{};
        rich.stage = stage;
        rich.originalUi = false;
        applyStageLocked(stage);
        appendLogLocked(cocosTouchReady.load(std::memory_order_acquire)
            ? "原生启动观察器已就绪（3.10.5 Cocos 自动入厅模式）"
            : (cocosInstalled.load(std::memory_order_acquire)
                ? "原生启动观察器已就绪（3.10.5 Cocos 大厅模式）" : "原生启动观察器已就绪（基础补丁模式）"));
    }
    currentStage.store(stage, std::memory_order_release);
    lastCocosSampleMs.store(0, std::memory_order_relaxed);
    lastCocosStage.store(-1, std::memory_order_relaxed);
    enteredHall.store(false, std::memory_order_release);
    handedBack.store(false, std::memory_order_release);
    installedFlag.store(true, std::memory_order_release);
}

void StartupProgress::onStageChange(void* machine, int32_t requestedStage) {
    reinterpret_cast<ChangeFn>(__atomic_load_n(&originalChange, __ATOMIC_ACQUIRE))(machine, requestedStage);
    if (handedBack.load(std::memory_order_acquire) || reinterpret_cast<uintptr_t>(machine) != machineAddress) return;
    const int32_t stage = field<int32_t>(reinterpret_cast<const void*>(machineAddress), abi::StartupLauncher_stageOffset);
    const int32_t maxStage = cocosInstalled.load(std::memory_order_acquire) ? kStageMaxCocos : kStageMaxBasic;
    std::lock_guard lock(mutex);
    if (stage < 0 || stage > maxStage) {
        handedBack.store(true, std::memory_order_release);
        rich.stage = stage;
        rich.originalUi = true;
        return;
    }
    currentStage.store(stage, std::memory_order_release);
    applyStageLocked(stage);
}

void StartupProgress::onProgressEvent(void* manager, const void* event, const void* payload) {
    const bool active = !handedBack.load(std::memory_order_acquire) && reinterpret_cast<uintptr_t>(manager) == managerAddress;
    const std::string_view ev = active ? readEventName(event) : std::string_view{};
    const int32_t stage = currentStage.load(std::memory_order_acquire);
    const bool isProgress = active && stage >= 5 && stage <= 6 && ev == "ev_patcher_patchprogress";
    const PatchProgress progress = isProgress ? readProgressDict(payload) : PatchProgress{};
    reinterpret_cast<NotifyFn>(__atomic_load_n(&originalProgress, __ATOMIC_ACQUIRE))(manager, event, payload);
    if (!active) return;
    std::lock_guard lock(mutex);
    if (ev == "ev_patcher_forceUpdatePackage") { markFailureLocked("force_update", "需要更新网易客户端包"); return; }
    if (ev == "ev_login_stage_fail") { markFailureLocked("login_failed", "游戏登录失败，请在原版界面查看原因"); return; }
    if (!isProgress || rich.stage >= 8) return;
    if (rich.failed && rich.patchState != "patch_retry") return;
    if (rich.patchPromptEvent && progress.percent < 0) return;
    rich.failed = false;
    rich.patchPromptEvent = false;
    updateStatusLocked("patch_progress", "正在下载网易资源更新…", 62);
    if (progress.percent >= 0) {
        rich.downloadPercent = progress.percent;
        if (rich.lastLoggedPercent < 0 || progress.percent / 10 > rich.lastLoggedPercent / 10) {
            rich.lastLoggedPercent = progress.percent;
            appendLogLocked("宿主资源已下载 " + std::to_string(progress.percent) + "%");
        }
    }
    if (progress.curBytes >= 0) rich.downloadCurBytes = progress.curBytes;
    if (progress.totalBytes > 0) rich.downloadTotalBytes = progress.totalBytes;
    rich.downloadBps = progress.percent == 100 ? -1 : (progress.speed > 0 ? progress.speed : rich.downloadBps);
    rich.downloadSampleMs = steadyNowMs();
}

void StartupProgress::onPromptEvent(void* manager, const void* event, const void* payload) {
    if (!handedBack.load(std::memory_order_acquire) && reinterpret_cast<uintptr_t>(manager) == managerAddress) {
        const std::string_view ev = readEventName(event);
        std::lock_guard lock(mutex);
        if (ev == "ev_patcher_onNeedPatchUpdate" && !rich.failed && rich.stage < 8 && rich.patchState != "patch_progress") {
            if (!cocosInstalled.load(std::memory_order_acquire)) rich.patchPromptEvent = true;
            updateStatusLocked("need_update", "检测到网易资源更新，正在准备下载…", 38);
        } else if (ev == "ev_patcher_error_code" && payload) {
            const std::string_view arg = stringView(payload);
            if (isSignedDigits(arg)) appendLogLocked("资源更新错误码 " + std::string(arg), true);
        } else if (ev == "ev_event_request_serverlist_fail") {
            markFailureLocked("server_list_failed", "无法获取服务器列表");
        } else if (ev == "ev_login_unisdk_callback_state" && payload) {
            const std::string_view arg = stringView(payload);
            if (!arg.empty() && arg != "0") {
                markFailureLocked("login_failed", isSignedDigits(arg)
                    ? "账号 SDK 认证未完成，状态码 " + std::string(arg) : "账号 SDK 认证未完成，请在原版界面查看原因");
            } else if (arg == "0" && rich.patchState == "login_failed") {
                rich.failed = false;
                updateStatusLocked("unisdk", "正在执行账号认证…", 92);
            }
        }
    }
    reinterpret_cast<NotifyFn>(__atomic_load_n(&originalPrompt, __ATOMIC_ACQUIRE))(manager, event, payload);
}

void StartupProgress::onNoArgEvent(void* manager, const void* event) {
    if (!handedBack.load(std::memory_order_acquire) && reinterpret_cast<uintptr_t>(manager) == managerAddress) {
        const std::string_view ev = readEventName(event);
        std::lock_guard lock(mutex);
        if (ev == "ev_patcher_patchdownloadfail") markFailureLocked("patch_retry", "资源下载失败，请重试");
        else if (ev == "ev_patcher_outofstorage") markFailureLocked("out_of_storage", "设备空间不足");
    }
    reinterpret_cast<NotifyNoArgFn>(__atomic_load_n(&originalNoArg, __ATOMIC_ACQUIRE))(manager, event);
}

void StartupProgress::onPatchStateEvent(void* manager, const void* event, const char* arg, void* originalFn) {
    if (!handedBack.load(std::memory_order_acquire) && reinterpret_cast<uintptr_t>(manager) == managerAddress &&
        readEventName(event) == "ev_patcher_patchstate" && arg) {
        const size_t length = strnlen(arg, kMaxPatchStateBytes);
        const std::string_view state(arg, length);
        std::lock_guard lock(mutex);
        if (state == "patchlistdownloadfail" || state == "patchdownloaderr") {
            markFailureLocked(state == "patchlistdownloadfail" ? "patchlistdownloadfail" : "patchdownloaderr",
                state == "patchlistdownloadfail" ? "下载资源更新列表失败" : "下载资源更新包失败");
        } else if (!state.empty() && !(rich.patchState == "need_update" && state == "checking") && rich.stage < 9 && !rich.failed) {
            if (state == "patchlistdownload") updateStatusLocked(state, "正在下载资源更新列表…", 32);
            else if (state == "checking") updateStatusLocked(state, "正在检查本地资源完整性…", 42);
            else if (state == "checkmd5") updateStatusLocked(state, "正在校验资源 MD5…", 54);
            else if (state == "unzip") updateStatusLocked(state, "正在解压网易资源包…", 68);
            else if (state == "waitmergeresource") updateStatusLocked(state, "正在合并资源文件…", 78);
            else if (state == "patchfinish") updateStatusLocked(state, "网易资源更新完成，正在启动…", 85);
        }
    }
    reinterpret_cast<NotifyCstrFn>(originalFn)(manager, event, arg);
}

Json StartupProgress::snapshot() const {
    Json result = object();
    if (!installedFlag.load(std::memory_order_acquire)) {
        cJSON_AddBoolToObject(result.get(), "ready", false);
        return result;
    }
    std::lock_guard lock(mutex);
    const int64_t now = steadyNowMs();
    const int64_t bps = (rich.downloadBps > 0 && now - rich.downloadSampleMs < kSpeedLifetimeMs) ? rich.downloadBps : -1;
    const bool hall = enteredHall.load(std::memory_order_acquire);
    const bool official = !hall && officialUiVisibleLocked();
    cJSON_AddBoolToObject(result.get(), "ready", true);
    cJSON_AddBoolToObject(result.get(), "cocosReady", cocosInstalled.load(std::memory_order_acquire));
    cJSON_AddNumberToObject(result.get(), "stage", rich.stage);
    cJSON_AddNumberToObject(result.get(), "progress", rich.progress);
    setString(result.get(), "patchState", rich.patchState);
    setString(result.get(), "statusMessage", rich.statusMessage);
    cJSON_AddNumberToObject(result.get(), "downloadPercent", rich.downloadPercent);
    cJSON_AddNumberToObject(result.get(), "downloadBytesPerSecond", static_cast<double>(bps));
    cJSON_AddNumberToObject(result.get(), "downloadCurrentBytes", static_cast<double>(rich.downloadCurBytes));
    cJSON_AddNumberToObject(result.get(), "downloadTotalBytes", static_cast<double>(rich.downloadTotalBytes));
    cJSON_AddBoolToObject(result.get(), "failed", rich.failed);
    cJSON_AddBoolToObject(result.get(), "officialUiVisible", official);
    cJSON_AddBoolToObject(result.get(), "enteredHall", hall);
    cJSON_AddBoolToObject(result.get(), "originalUi", rich.originalUi);
    return result;
}

Json StartupProgress::logsSince(int64_t lastSequence) const {
    Json result = object();
    cJSON* rows = cJSON_AddArrayToObject(result.get(), "logs");
    if (!installedFlag.load(std::memory_order_acquire)) return result;
    std::lock_guard lock(mutex);
    for (const LogEntry& entry : rich.logs) {
        if (entry.sequence <= lastSequence) continue;
        Json row = object();
        cJSON_AddNumberToObject(row.get(), "seq", static_cast<double>(entry.sequence));
        cJSON_AddNumberToObject(row.get(), "ts", static_cast<double>(entry.timestampMs));
        cJSON_AddBoolToObject(row.get(), "err", entry.error);
        setString(row.get(), "msg", entry.message);
        cJSON_AddItemToArray(rows, row.release());
    }
    return result;
}

}
