#include "Signatures.h"
#include "core/Json.h"
#include <algorithm>
#include <cstring>
#include <elf.h>
#include <set>
#include <tuple>
#include <android/log.h>

namespace infinite::game {
namespace {

struct Word { uint32_t value, mask; };
struct Pattern { const Word* words = nullptr; size_t count = 0; ptrdiff_t delta = 0; };
enum class Kind { Direct, Branch, TailBranch, VtableSlot, Vtable, DerivedWindow, OwnedCallableEntry, OwnedBranch, CallIdentity, Data, NamedData, ClassTableIdentity };
struct Rule {
    Kind kind = Kind::Direct;
    Pattern first{};
    Pattern body{};
    Pattern second{};
    const char* owner = nullptr;
    size_t slot = 0;
    size_t branchWord = 0;
    size_t secondBranchWord = 0;
    const Rule* dependency = nullptr;
    ptrdiff_t offset = 0;
    size_t adrp[2]{};
    size_t consumer[2]{};
    size_t targetSize = 0;
    size_t alignment = 0;
    bool writable = false;
    const Rule* const* alternatives = nullptr;
    size_t alternativeCount = 0;
    const unsigned char* targetBytes = nullptr;
    size_t targetBytesCount = 0;
};
struct NamedRule { const char* name; const Rule* rule; };
struct ResolutionCache {
    std::map<std::tuple<const Word*, size_t, ptrdiff_t>, std::set<uintptr_t>> patterns;
    std::map<std::string, std::set<uintptr_t>> tables;
};

#include "generated/Signatures.inc"

uint32_t wordAt(uintptr_t address) {
    uint32_t value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
    return value;
}

bool matches(const Image& image, uintptr_t address, Pattern pattern) {
    if (!image.contains(address, pattern.count * 4, PF_R | PF_X)) return false;
    for (size_t i = 0; i < pattern.count; ++i) {
        const auto& expected = pattern.words[i];
        if ((wordAt(address + i * 4) & expected.mask) != (expected.value & expected.mask)) return false;
    }
    return true;
}

std::set<uintptr_t> scan(const Image& image, Pattern pattern) {
    std::set<uintptr_t> result;
    size_t anchor = 0;
    for (size_t i = 0; i < pattern.count; ++i) {
        if (pattern.words[i].mask == UINT32_MAX) { anchor = i; break; }
    }
    const auto& expected = pattern.words[anchor];
    for (const auto& segment : image.segments) {
        if ((segment.flags & (PF_R | PF_X)) != (PF_R | PF_X) || segment.size < pattern.count * 4) continue;
        const auto end = segment.begin + segment.size - pattern.count * 4;
        for (auto position = segment.begin; position <= end; position += 4) {
            if ((wordAt(position + anchor * 4) & expected.mask) == (expected.value & expected.mask) && matches(image, position, pattern))
                result.insert(position + pattern.delta);
        }
    }
    return result;
}

std::set<uintptr_t> tables(const Image& image, const char* owner) {
    std::set<uintptr_t> names, types, result;
    for (const auto& segment : image.segments) {
        if (!(segment.flags & PF_R)) continue;
        std::string_view bytes(reinterpret_cast<const char*>(segment.begin), segment.size);
        const std::string_view name(owner);
        auto position = bytes.find(name);
        while (position != bytes.npos) {
            if (position + name.size() < bytes.size() && bytes[position + name.size()] == 0) names.insert(segment.begin + position);
            position = bytes.find(name, position + 1);
        }
    }
    for (const auto& segment : image.segments) {
        if (!(segment.flags & PF_R) || (segment.flags & PF_X)) continue;
        for (auto position = segment.begin + 8; position + 8 <= segment.begin + segment.size; position += 8) {
            if (names.count(image.pointer(position))) types.insert(position - 8);
        }
    }
    for (const auto& segment : image.segments) {
        if (!(segment.flags & PF_R) || (segment.flags & PF_X)) continue;
        for (auto position = segment.begin + 8; position + 32 <= segment.begin + segment.size; position += 8) {
            if (!types.count(image.pointer(position)) || image.pointer(position - 8) != 0) continue;
            bool callable = true;
            for (size_t entry = 1; entry <= 3; ++entry) {
                const auto target = image.pointer(position + entry * 8);
                callable &= !(target & 3U) && image.contains(target, 4, PF_R | PF_X);
            }
            if (callable) result.insert(position + 8);
        }
    }
    return result;
}

uintptr_t unique(const std::set<uintptr_t>& addresses) {
    if (addresses.size() > 1) throw Error("game_signature", "游戏特征存在多个独立匹配");
    return addresses.empty() ? 0 : *addresses.begin();
}

uintptr_t resolveRule(const Image& image, const Rule& rule, ResolutionCache* cache = nullptr);

uintptr_t resolveOne(const Image& image, const Rule& rule, ResolutionCache* cache) {
    const auto findPattern = [&](Pattern pattern) {
        if (!cache) return scan(image, pattern);
        const auto key = std::make_tuple(pattern.words, pattern.count, pattern.delta);
        const auto found = cache->patterns.find(key);
        if (found != cache->patterns.end()) return found->second;
        return cache->patterns.emplace(key, scan(image, pattern)).first->second;
    };
    uintptr_t address = 0;
    if (rule.kind == Kind::Vtable || rule.kind == Kind::VtableSlot) {
        if (cache) {
            const auto found = cache->tables.find(rule.owner);
            if (found != cache->tables.end()) address = unique(found->second);
            else address = unique(cache->tables.emplace(rule.owner, tables(image, rule.owner)).first->second);
        } else address = unique(tables(image, rule.owner));
        if (!address || rule.kind == Kind::Vtable) return address;
        if (rule.second.count && !unique(findPattern(rule.second))) return 0;
        const auto slot = address + rule.slot * 8;
        if (!image.contains(slot, 8)) return 0;
        address = image.pointer(slot) + rule.offset;
        if (rule.first.count) {
            const auto witness = unique(findPattern(rule.first));
            if (!witness) return 0;
            if (witness != address) throw Error("game_signature", "虚表槽与独立代码见证不一致");
        }
    } else if (rule.kind == Kind::DerivedWindow || rule.kind == Kind::OwnedCallableEntry || rule.kind == Kind::OwnedBranch) {
        const auto owner = resolveRule(image, *rule.dependency, cache);
        if (!owner) return 0;
        address = owner + rule.offset;
        if (rule.kind == Kind::OwnedBranch) {
            if (!matches(image, owner, rule.first)) return 0;
            const bool linked = (rule.first.words[rule.branchWord].value & 0xfc000000U) == 0x94000000U;
            address = image.branch(owner + rule.branchWord * 4, linked);
        }
        if (rule.kind == Kind::OwnedCallableEntry) {
            const auto table = image.pageAddress(owner + rule.adrp[0] * 4, owner + rule.consumer[0] * 4);
            if ((table & 7U) || !image.contains(table, rule.targetSize)) return 0;
            if (!matches(image, image.pointer(table), rule.body)) return 0;
            address = image.pointer(table + rule.slot * 8);
            return matches(image, address, rule.second) ? address : 0;
        }
    } else if (rule.kind == Kind::ClassTableIdentity) {
        std::set<uintptr_t> addressPoints;
        if (cache) {
            const std::map<std::string, std::set<uintptr_t>>::const_iterator found = cache->tables.find(rule.owner);
            if (found != cache->tables.end()) addressPoints = found->second;
            else addressPoints = cache->tables.emplace(rule.owner, tables(image, rule.owner)).first->second;
        } else addressPoints = tables(image, rule.owner);
        const uintptr_t table = unique(addressPoints);
        if (table == 0) return 0;
        std::set<uintptr_t> candidates;
        for (uintptr_t candidate : findPattern(rule.first)) {
            if (image.pageAddress(candidate + rule.adrp[0] * sizeof(uint32_t),
                    candidate + rule.consumer[0] * sizeof(uint32_t)) == table) candidates.insert(candidate);
        }
        return unique(candidates);
    } else if (rule.kind == Kind::CallIdentity) {
        std::set<uintptr_t> owners;
        for (const auto candidate : findPattern(rule.first)) {
            const bool linked = (rule.first.words[rule.branchWord].value & 0xfc000000U) == 0x94000000U;
            if (matches(image, image.branch(candidate + rule.branchWord * 4, linked), rule.body)) owners.insert(candidate);
        }
        return unique(owners);
    } else {
        address = unique(findPattern(rule.first));
        if (!address) return 0;
        if (rule.kind == Kind::Branch || rule.kind == Kind::TailBranch) {
            address = image.branch(address + rule.branchWord * 4, rule.kind == Kind::Branch);
            if (rule.second.count) {
                const auto witness = unique(findPattern(rule.second));
                if (!witness) return 0;
                if (image.branch(witness + rule.secondBranchWord * 4) != address)
                    throw Error("game_signature", "两个调用者指向不同游戏入口");
            }
        }
        if (rule.kind == Kind::Data || rule.kind == Kind::NamedData) {
            const auto owner = address;
            address = image.pageAddress(owner + rule.adrp[0] * 4, owner + rule.consumer[0] * 4);
            if (rule.kind == Kind::NamedData) {
                const auto name = image.pageAddress(owner + rule.adrp[1] * 4, owner + rule.consumer[1] * 4);
                if (!image.contains(name, rule.targetBytesCount) ||
                    std::memcmp(reinterpret_cast<const void*>(name), rule.targetBytes, rule.targetBytesCount)) return 0;
            } else if (rule.second.count) {
                const auto witness = unique(findPattern(rule.second));
                if (!witness) return 0;
                if (address != image.pageAddress(witness + rule.adrp[1] * 4, witness + rule.consumer[1] * 4))
                    throw Error("game_signature", "两个数据地址见证不一致");
            }
            const auto flags = PF_R | (rule.writable ? PF_W : 0);
            return address && address % rule.alignment == 0 && image.contains(address, rule.targetSize, flags) ? address : 0;
        }
    }
    return address && !(address & 3U) && matches(image, address, rule.body) ? address : 0;
}

uintptr_t resolveRule(const Image& image, const Rule& rule, ResolutionCache* cache) {
    auto address = resolveOne(image, rule, cache);
    for (size_t i = 0; i < rule.alternativeCount; ++i) {
        const auto alternative = resolveRule(image, *rule.alternatives[i], cache);
        if (address && alternative && address != alternative) throw Error("game_signature", "已审阅版本匹配到不同游戏入口");
        if (alternative) address = alternative;
    }
    return address;
}

}

Signatures::Signatures(Image image) : loaded(std::move(image)) {}

void Signatures::prepare() {
    // Resolve each capability against the original image before any hook patches it.
    // A missing dependency is reported when its owning service asks for it.
    std::lock_guard lock(operation);
    ResolutionCache cache;
    for (const auto& entry : catalog) {
        if (resolved.count(entry.name) || unavailable.count(entry.name)) continue;
        try {
            const auto address = resolveRule(loaded, *entry.rule, &cache);
            if (!address) throw Error("game_signature", std::string(entry.name) + " 没有通过完整依赖匹配");
            resolved.emplace(entry.name, address);
        } catch (const Error&) {
            unavailable.emplace(entry.name, std::current_exception());
        }
    }
    {
        // 诊断：3.10.35 上有多少签名没中、分别是哪些。
        __android_log_print(ANDROID_LOG_INFO, "TexInjectSig",
            "prepare: resolved=%zu unavailable=%zu", resolved.size(), unavailable.size());
        std::string names;
        for (const auto& entry : unavailable) {
            if (!names.empty()) names += ",";
            names += entry.first;
        }
        __android_log_print(ANDROID_LOG_INFO, "TexInjectSig", "unavailable: %s", names.c_str());
    }
}

uintptr_t Signatures::resolve(const std::string& name) {
    std::lock_guard lock(operation);
    if (const auto found = resolved.find(name); found != resolved.end()) return found->second;
    if (const auto found = unavailable.find(name); found != unavailable.end()) std::rethrow_exception(found->second);
    const auto entry = std::find_if(std::begin(catalog), std::end(catalog), [&](const auto& item) { return name == item.name; });
    if (entry == std::end(catalog)) throw Error("game_signature", "中央签名依赖尚未生成 " + name);
    try {
        const auto address = resolveRule(loaded, *entry->rule);
        if (!address) throw Error("game_signature", name + " 没有通过完整依赖匹配");
        resolved.emplace(name, address);
        return address;
    } catch (const Error&) {
        unavailable.emplace(name, std::current_exception());
        throw;
    }
}

}
