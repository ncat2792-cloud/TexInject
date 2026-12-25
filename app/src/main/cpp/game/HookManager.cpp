#include "HookManager.h"
#include "core/Json.h"
#include <dobby.h>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <sys/mman.h>
#include <unistd.h>

namespace infinite::game {
namespace {

bool parseMapsEntry(const char* line, uintptr_t& begin, uintptr_t& end, const char*& flags) {
    const char* dash = std::strchr(line, '-');
    if (!dash) return false;
    const char* space = std::strchr(dash + 1, ' ');
    if (!space) return false;
    const auto r1 = std::from_chars(line, dash, begin, 16);
    const auto r2 = std::from_chars(dash + 1, space, end, 16);
    if (r1.ec != std::errc() || r1.ptr != dash || r2.ec != std::errc() || r2.ptr != space) return false;
    flags = space + 1;
    return flags[0] != '\0' && flags[1] != '\0' && flags[2] != '\0';
}

int protectionOf(uintptr_t address) {
    auto* maps = std::fopen("/proc/self/maps", "r");
    if (!maps) throw Error("hook_install", "无法读取导入槽的页保护");
    char line[512];
    int protection = -1;
    while (std::fgets(line, sizeof(line), maps)) {
        uintptr_t begin = 0, end = 0;
        const char* flags = nullptr;
        if (parseMapsEntry(line, begin, end, flags) && address >= begin && address < end) {
            protection = (flags[0] == 'r' ? PROT_READ : 0) | (flags[1] == 'w' ? PROT_WRITE : 0) | (flags[2] == 'x' ? PROT_EXEC : 0);
            break;
        }
    }
    std::fclose(maps);
    if (protection < 0) throw Error("hook_install", "游戏导入槽没有对应映射");
    return protection;
}

}

void HookManager::install(uintptr_t target, void* replacement, void** original) {
    std::lock_guard lock(mutex);
    if (const auto found = entries.find(target); found != entries.end()) {
        if (found->second.replacement != replacement) throw Error("hook_conflict", "同一游戏入口已有其他分发器");
        *original = found->second.original;
        if (found->second.result) throw Error("hook_install", "游戏入口 hook 安装失败，已保留原始跳板");
        return;
    }
    const auto result = DobbyHook(reinterpret_cast<void*>(target), replacement, original);
    const auto trampoline = __atomic_load_n(original, __ATOMIC_ACQUIRE);
    // Dobby publishes this trampoline before activating the target patch.
    // Activation can fail after that publication, so this target cannot be retried.
    if (trampoline) entries.emplace(target, Entry{replacement, trampoline, result});
    if (result || !trampoline) throw Error("hook_install", "游戏入口 hook 安装失败");
}

void HookManager::replaceImport(uintptr_t* slot, void* replacement, void** original) {
    std::lock_guard lock(mutex);
    const auto address = reinterpret_cast<uintptr_t>(slot);
    if (const auto found = entries.find(address); found != entries.end()) {
        if (found->second.replacement != replacement) throw Error("hook_conflict", "导入槽已有其他适配器");
        *original = found->second.original;
        return;
    }
    const auto protection = protectionOf(address);
    const auto pageSize = static_cast<uintptr_t>(sysconf(_SC_PAGESIZE));
    auto* page = reinterpret_cast<void*>(address - address % pageSize);
    if (mprotect(page, pageSize, protection | PROT_WRITE)) throw Error("hook_install", "无法写入游戏导入槽");
    *original = reinterpret_cast<void*>(__atomic_load_n(slot, __ATOMIC_ACQUIRE));
    __atomic_store_n(slot, reinterpret_cast<uintptr_t>(replacement), __ATOMIC_RELEASE);
    if (mprotect(page, pageSize, protection)) {
        __atomic_store_n(slot, reinterpret_cast<uintptr_t>(*original), __ATOMIC_RELEASE);
        mprotect(page, pageSize, protection);
        throw Error("hook_install", "无法恢复游戏导入槽的页保护");
    }
    entries.emplace(address, Entry{replacement, *original});
}

void HookManager::instrument(uintptr_t target, void* callback) {
    std::lock_guard lock(mutex);
    if (const auto found = entries.find(target); found != entries.end()) {
        if (found->second.replacement != callback || found->second.original)
            throw Error("hook_conflict", "游戏入口已有其他分发器");
        if (found->second.result) throw Error("hook_install", "游戏入口观察器安装失败");
        return;
    }
    const auto result = DobbyInstrument(reinterpret_cast<void*>(target), reinterpret_cast<dobby_instrument_callback_t>(callback));
    entries.emplace(target, Entry{callback, nullptr, result});
    if (result) throw Error("hook_install", "游戏入口观察器安装失败");
}

}
