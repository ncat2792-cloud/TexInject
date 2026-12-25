#include "StartupProgress.h"
#include "EngineTypes.h"
#include <algorithm>
#include <array>

namespace infinite::game {
namespace {

constexpr size_t kCocosDirectorRunningSceneOffset = 0x278;
constexpr size_t kCocosDirectorNextSceneOffset = 0x280;
constexpr size_t kCocosNodeVisibleFlagsOffset = 0x50;
constexpr uint16_t kCocosNodeVisibleMask = 0x80;
constexpr size_t kCocosNodeChildrenOffset = 0x120;
constexpr size_t kCocosNodeNameOffset = 0x140;
constexpr size_t kCocosTextLabelOffset = 0x328;
constexpr size_t kCocosLabelStringOffset = 0x290;
constexpr size_t kCocosWidgetTouchCallbackPtrOffset = 0x2b0;
constexpr size_t kCocosTouchCallbackInvokeSlotOffset = 0x30;
constexpr int64_t kCocosSampleIntervalMs = 150;
constexpr int64_t kAutoTriggerCooldownMs = 2300;
constexpr int64_t kLoginTapFallbackMs = 3500;
constexpr int64_t kNeedLoginAutoDelayMs = 400;
constexpr int64_t kLoginMainTapDebounceMs = 900;
constexpr int kMaxAutoEnterAttempts = 2;

using CocosTickFn = void (*)(void*, float);
using CocosTouchInvokeFn = void (*)(void*, void**, int32_t*, int32_t*);

bool isHallNodeName(std::string_view name) noexcept {
    return name == "hall.hall.view.HallDesktop2dNew.HallDesktop2dNew" ||
        name == "hall.hall.view.HallDesktop2dNewBase.HallDesktop2dNewBase" ||
        name == "hall.hall.view.HallDesktop2d.HallDesktop2d" ||
        name == "hall.hall.view.HallDesktop.HallDesktop";
}

bool isOfficialPopupName(std::string_view name, bool launcherScene) noexcept {
    if (launcherScene) return name == "btn_confirm" || name == "pnl_one_btn" || name == "launcher_pop_window";
    if (name.find("WebviewWindow") != std::string_view::npos || name.find("WebViewWindow") != std::string_view::npos)
        return true;
    static constexpr std::string_view popups[] = {
        "login.LoginAgreement.LoginAgreement", "login.LoginAnnounce.LoginAnnounce",
        "login.create_role.SetNameDesktop.SetNameDesktop", "login.create_role.SetHeadDesktop.SetHeadDesktop",
        "login.create_role.SetSkinNew.SetSkinNew", "login.create_role.SetRoleDisplay.SetRoleDisplay",
        "hall.novice_guide.view.NoviceVideo.NoviceVideo", "login.LoginLoading.LoginLoadingPopWindow",
        "login.LoginLoading.QuitLoginLoading", "common.commonwindow.CommonPopWindow.CommonPopWindow",
        "common.commonwindow.CommonPopWindow.CommonPopWindowMainLayer",
        "common.commonwindow.CommonDescriptionWindow.CommonDescriptionWindow",
        "common.commonwindow.CommonDoubleConfrimWindow.CommonDoubleConfrimWindow",
        "common.commonwindow.CommonInputWindow.CommonInputWindow",
        "common.commonwindow.CommonInputPopUpWindow.CommonInputPopUpWindow",
        "common.commonwindow.CommonPhoneNumberWindow.CommonPhoneNumberWindow",
        "hall.youth_protect.YouthProtectPopWindow.YouthProtectPopWindow",
        "hall.youth_protect.YouthProtectPasswordPopWindow.YouthProtectPasswordPopWindow",
    };
    return std::find(std::begin(popups), std::end(popups), name) != std::end(popups);
}

std::string_view readCocosText(const void* node, uintptr_t textTable, uintptr_t labelTable) noexcept {
    if (!node || !textTable || !labelTable) return {};
    if (field<uintptr_t>(node, 0) != textTable) return {};
    const void* label = field<const void*>(node, kCocosTextLabelOffset);
    if (!label || field<uintptr_t>(label, 0) != labelTable) return {};
    return stringView(static_cast<const uint8_t*>(label) + kCocosLabelStringOffset);
}

struct CocosObservation {
    bool validScene = false;
    bool launcherScene = false;
    bool sawHall = false;
    bool sawOfficialPopup = false;
    bool sawAgreement = false;
    bool sawLoginMain = false;
    bool sawLoginLoading = false;
    StartupProgress::LoginTextState loginText = StartupProgress::LoginTextState::None;
    void* loginIntoGameWidget = nullptr;
};

void classifyNode(const void* node, bool& inLoginMain, uintptr_t textTable, uintptr_t labelTable,
                  CocosObservation& result) noexcept {
    const std::string_view name = stringView(static_cast<const uint8_t*>(node) + kCocosNodeNameOffset);
    if (isHallNodeName(name)) { result.sawHall = true; return; }
    if (isOfficialPopupName(name, result.launcherScene)) {
        result.sawOfficialPopup = true;
        if (name == "login.LoginAgreement.LoginAgreement") result.sawAgreement = true;
        return;
    }
    if (!result.launcherScene && name == "login.LoginMain.LoginMain") {
        result.sawLoginMain = true;
        inLoginMain = true;
        return;
    }
    if (!result.launcherScene && name == "login.LoginLoading.LoginLoading") { result.sawLoginLoading = true; return; }
    if (inLoginMain && name == "pnl_into_game") { result.loginIntoGameWidget = const_cast<void*>(node); return; }
    if (!inLoginMain || name != "txt_click_into") return;
    const std::string_view text = readCocosText(node, textTable, labelTable);
    if (text.find("进入游戏") != std::string_view::npos) {
        result.loginText = StartupProgress::LoginTextState::ReadyToEnter;
    } else if (text.find("登录") != std::string_view::npos &&
               text.find("登录中") == std::string_view::npos &&
               text.find("稍候") == std::string_view::npos) {
        result.loginText = StartupProgress::LoginTextState::NeedLogin;
    }
}

CocosObservation inspectCocosScene(const void* director, uintptr_t textTable, uintptr_t labelTable) noexcept {
    CocosObservation result;
    if (!director) return result;
    const uint8_t* bytes = static_cast<const uint8_t*>(director);
    if (field<const void*>(bytes, kCocosDirectorNextSceneOffset) != nullptr) return result;
    const void* running = field<const void*>(bytes, kCocosDirectorRunningSceneOffset);
    if (!running) return result;
    result.validScene = true;
    result.launcherScene = stringView(static_cast<const uint8_t*>(running) + kCocosNodeNameOffset) == "launcher_scene";

    struct Frame { const void* node; uint8_t depth; bool inLoginMain; };
    constexpr size_t kMaxStack = 192;
    constexpr uint8_t kMaxDepth = 24;
    constexpr size_t kMaxVisited = 1024;
    std::array<Frame, kMaxStack> stack{};
    size_t top = 0;
    stack[top++] = {running, 0, false};
    size_t visited = 0;
    while (top > 0 && visited < kMaxVisited) {
        const Frame frame = stack[--top];
        ++visited;
        const uint8_t* nodeBytes = static_cast<const uint8_t*>(frame.node);
        if ((field<uint16_t>(nodeBytes, kCocosNodeVisibleFlagsOffset) & kCocosNodeVisibleMask) == 0) continue;
        bool inLoginMain = frame.inLoginMain;
        classifyNode(frame.node, inLoginMain, textTable, labelTable, result);
        if (frame.depth + 1 >= kMaxDepth) continue;
        const void* const* begin = field<const void* const*>(nodeBytes, kCocosNodeChildrenOffset);
        const void* const* end = field<const void* const*>(nodeBytes, kCocosNodeChildrenOffset + sizeof(void*));
        if (!begin || !end || end <= begin) continue;
        const size_t count = static_cast<size_t>(end - begin);
        if (count > 512) continue;
        const size_t take = std::min<size_t>(count, 64);
        for (size_t i = take; i > 0; --i) {
            if (begin[i - 1] && top < kMaxStack) stack[top++] = {begin[i - 1], static_cast<uint8_t>(frame.depth + 1), inLoginMain};
        }
    }
    return result;
}

bool triggerWidgetTouch(void* widget, uintptr_t touchTable, uintptr_t touchInvoke) noexcept {
    if (!widget || !touchTable || !touchInvoke) return false;
    void* funcObj = field<void*>(widget, kCocosWidgetTouchCallbackPtrOffset);
    if (!funcObj || field<uintptr_t>(funcObj, 0) != touchTable) return false;
    if (field<uintptr_t>(reinterpret_cast<const void*>(touchTable), kCocosTouchCallbackInvokeSlotOffset) != touchInvoke) return false;
    const CocosTouchInvokeFn invoke = reinterpret_cast<CocosTouchInvokeFn>(touchInvoke);
    void* target = widget;
    int32_t touchId = 0;
    int32_t began = 0;
    int32_t ended = 2;
    invoke(funcObj, &target, &began, &touchId);
    invoke(funcObj, &target, &ended, &touchId);
    return true;
}

enum class AutoTriggerKind { None, StartLogin, EnterGame };

struct CocosDecision {
    void* triggerWidget = nullptr;
    AutoTriggerKind triggerKind = AutoTriggerKind::None;
    bool handoffHall = false;
};

bool evaluateLoginTap(StartupProgress& self, StartupProgress::RichState& rich, const CocosObservation& obs,
                      bool canTouch, int64_t now, CocosDecision& decision) {
    if (!obs.sawLoginMain || obs.sawLoginLoading || obs.loginText == StartupProgress::LoginTextState::None) {
        rich.loginTapSinceMs = 0;
        return false;
    }
    if (rich.loginTapSinceMs == 0) rich.loginTapSinceMs = now;
    const bool cooldownOk = rich.lastAutoTriggerMs == 0 || now - rich.lastAutoTriggerMs >= kAutoTriggerCooldownMs;
    const bool readyToEnter = obs.loginText == StartupProgress::LoginTextState::ReadyToEnter;
    if (readyToEnter && canTouch && rich.autoEnterAttempts < kMaxAutoEnterAttempts && cooldownOk) {
        decision.triggerWidget = obs.loginIntoGameWidget;
        decision.triggerKind = AutoTriggerKind::EnterGame;
        ++rich.autoEnterAttempts;
        rich.lastAutoTriggerMs = now;
        rich.loginTapSinceMs = now;
        self.updateStatusLocked("auto_enter_hall", "登录已完成，正在自动进入游戏大厅…", 97);
        return false;
    }
    if (!readyToEnter && canTouch && rich.autoLoginAttempts == 0 && cooldownOk &&
        now - rich.loginTapSinceMs >= kNeedLoginAutoDelayMs) {
        decision.triggerWidget = obs.loginIntoGameWidget;
        decision.triggerKind = AutoTriggerKind::StartLogin;
        ++rich.autoLoginAttempts;
        rich.lastAutoTriggerMs = now;
        rich.loginTapSinceMs = now;
        self.updateStatusLocked("auto_login", "正在自动发起网易账号登录…", 89);
        return false;
    }
    if (canTouch && now - rich.loginTapSinceMs < kLoginTapFallbackMs) return false;
    if (!readyToEnter && now - rich.loginTapSinceMs < kLoginMainTapDebounceMs) return false;
    if (!rich.failed) {
        self.updateStatusLocked("login_await_tap",
            readyToEnter ? "登录已完成，请点击原版屏幕进入大厅" : "等待原版登录确认…",
            readyToEnter ? 96 : 88);
    }
    return true;
}

}

void StartupProgress::onCocosTick(void* director, float deltaSeconds) {
    reinterpret_cast<CocosTickFn>(__atomic_load_n(&originalCocosTick, __ATOMIC_ACQUIRE))(director, deltaSeconds);
    if (!installedFlag.load(std::memory_order_acquire) || enteredHall.load(std::memory_order_acquire) ||
        handedBack.load(std::memory_order_acquire)) return;

    static thread_local bool reentering = false;
    if (reentering) return;
    struct Guard { bool& flag; ~Guard() { flag = false; } } guard{reentering};
    reentering = true;

    const int64_t now = steadyNowMs();
    const int32_t stage = currentStage.load(std::memory_order_relaxed);
    const int64_t prevMs = lastCocosSampleMs.load(std::memory_order_relaxed);
    const int32_t prevStage = lastCocosStage.load(std::memory_order_relaxed);
    if (prevMs != 0 && prevStage == stage && now - prevMs < kCocosSampleIntervalMs) return;
    lastCocosSampleMs.store(now, std::memory_order_relaxed);
    lastCocosStage.store(stage, std::memory_order_relaxed);

    const CocosObservation obs = inspectCocosScene(director, cocosTextTable, cocosLabelTable);
    if (!obs.validScene) return;

    CocosDecision decision;
    {
        std::lock_guard lock(mutex);
        if (rich.originalUi) return;
        if (obs.sawHall && !obs.sawOfficialPopup && !obs.sawLoginLoading) {
            decision.handoffHall = true;
            rich.cocosOfficialUi = false;
            rich.patchPromptEvent = false;
            rich.originalUi = true;
            rich.progress = 100;
            updateStatusLocked("entered_hall", "已进入游戏大厅", 100);
        } else {
            if (obs.sawAgreement) rich.agreementSeen = true;
            else if (rich.agreementSeen) { rich.agreementSeen = false; rich.autoLoginAttempts = 0; rich.autoEnterAttempts = 0; }
            if (obs.sawLoginLoading) {
                rich.loginTapSinceMs = 0;
                if (!rich.failed) updateStatusLocked("entering_hall", "正在载入游戏大厅…", 98);
            }
            const bool canTouch = cocosTouchReady.load(std::memory_order_acquire) &&
                obs.loginIntoGameWidget && !obs.sawOfficialPopup && !rich.failed;
            const bool loginTapYield = evaluateLoginTap(*this, rich, obs, canTouch, now, decision);
            if (obs.launcherScene && !obs.sawOfficialPopup) rich.patchPromptEvent = false;
            const bool prevOfficial = rich.cocosOfficialUi;
            rich.cocosOfficialUi = obs.sawOfficialPopup || loginTapYield;
            if (rich.cocosOfficialUi && !prevOfficial) {
                appendLogLocked(obs.sawOfficialPopup ? "检测到官方弹窗，暂让启动台画面" : "检测到原版登录交互，暂让启动台画面");
            } else if (!rich.cocosOfficialUi && prevOfficial) {
                appendLogLocked("官方交互结束，恢复启动台进度");
            }
        }
    }
    if (decision.triggerWidget && decision.triggerKind != AutoTriggerKind::None) {
        const bool ok = triggerWidgetTouch(decision.triggerWidget, cocosTouchTable, cocosTouchInvoke);
        std::lock_guard lock(mutex);
        appendLogLocked(ok
            ? (decision.triggerKind == AutoTriggerKind::EnterGame ? "已自动触发进入游戏大厅（纯原生 Cocos 事件）" : "已自动触发网易登录流程（纯原生 Cocos 事件）")
            : "原生按钮回调校验未通过，将回退至原版点击", !ok);
    }
    if (decision.handoffHall) {
        enteredHall.store(true, std::memory_order_release);
        handedBack.store(true, std::memory_order_release);
    }
}

}
