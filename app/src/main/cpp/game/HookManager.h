#pragma once

#include <cstdint>
#include <map>
#include <mutex>

namespace infinite::game {

class HookManager {
public:
    void install(uintptr_t target, void* replacement, void** original);
    void instrument(uintptr_t target, void* callback);
    void replaceImport(uintptr_t* slot, void* replacement, void** original);
private:
    struct Entry { void* replacement; void* original; int result = 0; };
    std::mutex mutex;
    std::map<uintptr_t, Entry> entries;
};

}
