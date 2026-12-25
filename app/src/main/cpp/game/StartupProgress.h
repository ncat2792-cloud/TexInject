#pragma once

#include "HookManager.h"
#include "Signatures.h"
#include "core/Json.h"
#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>

namespace infinite::game {

class StartupProgress {
public:
    void install(Signatures& signatures, HookManager& hooks);
    bool ready() const noexcept { return installedFlag.load(std::memory_order_acquire); }
    Json snapshot() const;
    Json logsSince(int64_t lastSequence) const;

    struct LogEntry {
        int64_t sequence = 0;
        int64_t timestampMs = 0;
        bool error = false;
        std::string message;
    };

    enum class LoginTextState { None, NeedLogin, ReadyToEnter };

    struct RichState {
        int32_t stage = 0;
        int32_t progress = 0;
        std::string patchState = "idle";
        std::string statusMessage = "正在启动游戏…";
        int32_t downloadPercent = -1;
        int64_t downloadBps = -1;
        int64_t downloadSampleMs = 0;
        int64_t downloadCurBytes = -1;
        int64_t downloadTotalBytes = -1;
        int32_t lastLoggedPercent = -1;
        bool failed = false;
        bool patchPromptEvent = false;
        bool cocosOfficialUi = false;
        bool originalUi = true;
        int64_t loginTapSinceMs = 0;
        int64_t lastAutoTriggerMs = 0;
        int autoLoginAttempts = 0;
        int autoEnterAttempts = 0;
        bool agreementSeen = false;
        int64_t logSequence = 0;
        std::deque<LogEntry> logs;
    };

    static int64_t steadyNowMs() noexcept;
    static int64_t wallNowMs() noexcept;
    void appendLogLocked(std::string message, bool error = false);
    void updateStatusLocked(std::string_view state, std::string_view message, int32_t minProgress = -1);
    void markFailureLocked(const char* state, std::string_view message);
    void applyStageLocked(int32_t stage);
    bool officialUiVisibleLocked() const noexcept { return rich.patchPromptEvent || rich.cocosOfficialUi; }

    void onStageChange(void* machine, int32_t requestedStage);
    void onProgressEvent(void* manager, const void* event, const void* payload);
    void onPromptEvent(void* manager, const void* event, const void* payload);
    void onNoArgEvent(void* manager, const void* event);
    void onPatchStateEvent(void* manager, const void* event, const char* arg, void* originalFn);
    void onCocosTick(void* director, float deltaSeconds);

private:
    void installOptionalPatches(Signatures& signatures, HookManager& hooks);
    void installCocos(Signatures& signatures, HookManager& hooks);

    mutable std::mutex mutex;
    std::atomic<bool> installedFlag{false};
    std::atomic<bool> cocosInstalled{false};
    std::atomic<bool> cocosTouchReady{false};
    std::atomic<bool> enteredHall{false};
    std::atomic<bool> handedBack{true};
    std::atomic<int32_t> currentStage{0};
    std::atomic<int64_t> lastCocosSampleMs{0};
    std::atomic<int32_t> lastCocosStage{-1};

    uintptr_t machineAddress = 0;
    uintptr_t managerAddress = 0;
    uintptr_t cocosTextTable = 0;
    uintptr_t cocosLabelTable = 0;
    uintptr_t cocosTouchTable = 0;
    uintptr_t cocosTouchInvoke = 0;

    void* originalChange = nullptr;
    void* originalProgress = nullptr;
    void* originalPrompt = nullptr;
    void* originalNoArg = nullptr;
    void* originalPatchList = nullptr;
    void* originalPatchListFail = nullptr;
    void* originalPatchCheck = nullptr;
    void* originalPatchUnzip = nullptr;
    void* originalPatchDownloadErr = nullptr;
    void* originalPatchFinish = nullptr;
    void* originalCocosTick = nullptr;

    RichState rich;
};

}
