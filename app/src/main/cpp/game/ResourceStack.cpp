#include "ResourceStack.h"
#include "generated/Layout.h"
#include <algorithm>

namespace infinite::game {
namespace {
ResourceStack* stack = nullptr;

struct IndexedAbsence {
    void* pack = nullptr;
    unsigned calls = 0;
    bool present = false;
};
thread_local IndexedAbsence* indexedAbsence = nullptr;

__attribute__((noinline)) int composeHook(void* manager, void* output, void* global, void* base) {
    const auto caller = reinterpret_cast<uintptr_t>(__builtin_extract_return_addr(__builtin_return_address(0)));
    return stack->compose(manager, output, global, base, caller);
}
void* lookupHook(void* manager, const void* path) { return stack->lookup(manager, path); }
bool readHook(void* manager, const void* location, void* output) { return stack->read(manager, location, output); }
__attribute__((noinline)) bool containsHook(void* pack, const void* path, int32_t subpack) {
    const auto caller = reinterpret_cast<uintptr_t>(__builtin_extract_return_addr(__builtin_return_address(0)));
    return stack->contains(pack, path, subpack, caller);
}
bool indexedReadHook(void* manager, const void* location, void* output, size_t count, const void* extensions) {
    return stack->readIndexed(manager, location, output, count, extensions);
}
}

class ResourceStack::Stack {
public:
    explicit Stack(const ResourceStack& owner) : owner(owner) {
        reinterpret_cast<void(*)(void*)>(owner.stackCtor)(storage.data());
    }
    ~Stack() { reinterpret_cast<void(*)(void*)>(owner.stackDestroy)(storage.data()); }
    void append(const std::vector<uintptr_t>& entries) {
        for (const auto entry : entries) {
            const auto end = field<uintptr_t>(storage.data(), abi::ResourceSource_selectionEndOffset);
            reinterpret_cast<void(*)(void*, uintptr_t, uintptr_t, uintptr_t, size_t)>(owner.stackInsert)(
                storage.data() + abi::ResourceSource_selectionBeginOffset, end, entry,
                entry + abi::ResourceSource_selectionEntryBytes, 1);
        }
    }
    void* get() { return storage.data(); }
private:
    const ResourceStack& owner;
    alignas(16) std::array<unsigned char, abi::ResourceSource_stackObjectBytes> storage{};
};

void ResourceStack::install(Signatures& signatures, HookManager& hooks) {
    std::lock_guard lock(installation);
    try {
        auto address = [&](const char* name) { return signatures.resolve(std::string("ResourceSource_") + name); };
        const auto compose = address("ComposeStacks");
        composeReturn = address("ApplyStacksWitness") + abi::ResourceSource_applyComposeCall + 4;
        stackCtor = address("StackCtor");
        stackDestroy = address("StackDestroy");
        stackInsert = address("StackInsertCopies");
        stackTable = address("StackTable");
        packManifest = address("PackManifest");
        manifestIdentity = address("ManifestIdentity");
        packAccess = address("PackAccess");
        accessRoot = address("AccessRoot");
        accessTable = address("AccessTable");
        const auto restrictedLookup = address("RestrictedLookup");
        const auto restrictedRead = address("RestrictedRead");
        const auto packContains = address("PackContains");
        const auto indexedExtensionRead = address("IndexedExtensionRead");
        extensionRead = address("ExtensionRead");
        indexedContainsReturn = indexedExtensionRead + abi::ResourceSource_indexedExtensionReadContainsCall + 4;
        anyLookup = address("AnyLookup");
        locationPath = address("LocationPath");
        packRead = address("PackRead");
        managerGetter = signatures.resolve("MinecraftGame_getResourcePackManager");
        const auto& image = signatures.image();
        if (image.branch(composeReturn - 4) != compose ||
            image.pointer(accessTable + abi::ResourceSource_accessRootSlot * 8) != accessRoot ||
            image.branch(restrictedLookup + abi::ResourceSource_lookupManifestCall) != packManifest ||
            image.branch(restrictedLookup + abi::ResourceSource_lookupIdentityCall) != manifestIdentity ||
            image.branch(anyLookup + abi::ResourceSource_lookupContainsCall) != packContains ||
            image.branch(packContains + abi::ResourceSource_containsAccessCall) != packAccess ||
            image.branch(indexedContainsReturn - 4) != packContains ||
            image.branch(restrictedRead + abi::ResourceSource_readLocationPathCall) != locationPath ||
            image.branch(restrictedRead + abi::ResourceSource_readPackReadCall) != packRead ||
            image.branch(packRead + abi::ResourceSource_readAccessCall) != packAccess)
            throw Error("game_signature", "资源栈组合与目录读取调用关系已变化");
        stack = this;
        source.stacks = this;
        hooks.install(compose, reinterpret_cast<void*>(composeHook), &original);
        hooks.install(restrictedLookup, reinterpret_cast<void*>(lookupHook), &lookupOriginal);
        hooks.install(restrictedRead, reinterpret_cast<void*>(readHook), &readOriginal);
        hooks.install(packContains, reinterpret_cast<void*>(containsHook), &containsOriginal);
        hooks.install(indexedExtensionRead, reinterpret_cast<void*>(indexedReadHook), &indexedReadOriginal);
        installed.store(true, std::memory_order_release);
        installationError.clear();
        state.store("ready", std::memory_order_release);
    } catch (const Error& error) {
        installationError = error.what();
        throw;
    }
}

std::optional<EngineUuid> ResourceStack::manifestUuid(void* pack) const {
    if (!pack) return {};
    const void* data = field<const void*>(pack, abi::ResourceSource_lookupPackDataOffset);
    if (!data) return {};
    void* manifest = reinterpret_cast<void*(*)(const void*)>(packManifest)(data);
    if (!manifest) return {};
    const void* id = reinterpret_cast<const void*(*)(void*)>(manifestIdentity)(manifest);
    if (!id) return {};
    return field<EngineUuid>(id, 0);
}

std::string ResourceStack::packPathText(void* pack) const {
    if (!pack) return {};
    const void* data = field<const void*>(pack, abi::ResourceSource_lookupPackDataOffset);
    if (!data) return {};
    void* access = reinterpret_cast<void*(*)(const void*)>(packAccess)(data);
    if (!access) return {};
    const uintptr_t table = field<uintptr_t>(access, 0);
    if (table == accessTable) {
        const EngineString* root = reinterpret_cast<const EngineString*(*)(void*)>(accessRoot)(access);
        return root ? normalizePackPath(stringView(*root)) : std::string{};
    }
    constexpr size_t packLocationSlot = 3U;
    using GetLocationFn = const void*(*)(const void*);
    const auto getLocation = field<GetLocationFn>(reinterpret_cast<const void*>(table), packLocationSlot * sizeof(uintptr_t));
    if (!getLocation) return {};
    const void* location = getLocation(access);
    if (!location) return {};
    return normalizePackPath(stringView(field<EngineString>(location, 8)));
}

std::string ResourceStack::packNameText(void* pack) const {
    if (!pack) return {};
    const void* data = field<const void*>(pack, abi::ResourceSource_lookupPackDataOffset);
    if (!data) return {};
    void* access = reinterpret_cast<void*(*)(const void*)>(packAccess)(data);
    if (!access) return {};
    const uintptr_t table = field<uintptr_t>(access, 0);
    constexpr size_t packNameSlot = 4U;
    using GetNameFn = const EngineString*(*)(const void*);
    const auto getName = field<GetNameFn>(reinterpret_cast<const void*>(table), packNameSlot * sizeof(uintptr_t));
    if (!getName) return {};
    const EngineString* name = getName(access);
    return name ? std::string(stringView(*name)) : std::string{};
}

std::optional<PackIdentity> ResourceStack::identity(void* pack) const {
    const std::string path = packPathText(pack);
    if (path.empty()) return {};
    const std::optional<EngineUuid> id = manifestUuid(pack);
    if (!id) return {};
    return PackIdentity{*id, path};
}

void ResourceStack::applyExclusions(void* output, const ResourceSelection& selection, const Exclusions& rules) {
    if (rules.paths.empty() && rules.uuids.empty() && !rules.blockNetworkPacks) return;
    if (!output || field<uintptr_t>(output, 0) != stackTable || !isTextureStack(output)) return;
    const uintptr_t begin = field<uintptr_t>(output, abi::ResourceSource_selectionBeginOffset);
    const uintptr_t end = field<uintptr_t>(output, abi::ResourceSource_selectionEndOffset);
    const size_t stride = abi::ResourceSource_selectionEntryBytes;
    if (!begin || end <= begin || (end - begin) % stride != 0) return;
    const std::string dataRoot = std::filesystem::path(source.root).parent_path().generic_string();
    std::vector<uintptr_t> kept;
    kept.reserve((end - begin) / stride);
    bool removedAny = false;
    for (uintptr_t entry = begin; entry < end; entry += stride) {
        void* pack = field<void*>(reinterpret_cast<const void*>(entry), abi::ResourceSource_lookupEntryPackOffset);
        if (entryExcluded(pack, identity(pack), selection, rules, dataRoot)) {
            removedAny = true;
            continue;
        }
        kept.push_back(entry);
    }
    if (!removedAny) return;
    Stack filtered(*this);
    filtered.append(kept);
    auto* dest = static_cast<uint8_t*>(output) + abi::ResourceSource_selectionBeginOffset;
    auto* src = static_cast<uint8_t*>(filtered.get()) + abi::ResourceSource_selectionBeginOffset;
    std::swap_ranges(dest, dest + 3 * sizeof(uintptr_t), src);
}

std::vector<PackEntry> ResourceStack::entries(void* value) const {
    if (!value) throw Error("resource_stack", "游戏资源栈尚未创建");
    if (field<uintptr_t>(value, 0) != stackTable) throw Error("resource_stack", "游戏返回了其他类型的资源栈");
    const auto begin = field<uintptr_t>(value, abi::ResourceSource_selectionBeginOffset);
    const auto end = field<uintptr_t>(value, abi::ResourceSource_selectionEndOffset);
    std::vector<PackEntry> result;
    result.reserve((end - begin) / abi::ResourceSource_selectionEntryBytes);
    for (auto entry = begin; entry < end; entry += abi::ResourceSource_selectionEntryBytes) {
        const auto pack = field<void*>(reinterpret_cast<const void*>(entry), abi::ResourceSource_lookupEntryPackOffset);
        const auto subpack = field<int32_t>(reinterpret_cast<const void*>(entry), abi::ResourceSource_lookupEntrySubpackOffset);
        result.push_back({entry, pack, subpack, identity(pack)});
    }
    return result;
}

int ResourceStack::compose(void* manager, void* output, void* global, void* base, uintptr_t caller) {
    const auto native = reinterpret_cast<int(*)(void*, void*, void*, void*)>(__atomic_load_n(&original, __ATOMIC_ACQUIRE));
    const auto applyActiveExclusions = [&](const ResourceSelection& sel) {
        if (!installed.load(std::memory_order_acquire) || !manager) return;
        if (field<void*>(manager, abi::ResourceSource_lookupActiveStackOffset) != output) return;
        if (const std::shared_ptr<const Exclusions> rules = std::atomic_load(&exclusions)) {
            applyExclusions(output, sel, *rules);
        }
    };
    if (!installed.load(std::memory_order_acquire) || !source.enabled() || !manager || caller != composeReturn ||
        output == base || output == global ||
        field<void*>(manager, abi::ResourceSource_stackBaseSlotOffset) != base ||
        field<void*>(manager, abi::ResourceSource_stackGlobalSlotOffset) != global) {
        const int result = native(manager, output, global, base);
        if (const std::shared_ptr<const ResourceSelection> sel = source.snapshot()) applyActiveExclusions(*sel);
        return result;
    }
    const auto selection = source.snapshot();
    std::optional<PackOrder> plan;
    try {
        plan = arrangePacks(selection->enabled, selection->managed, entries(base), entries(global));
    } catch (const Error&) {
        state.store("resource_stack_unavailable", std::memory_order_release);
        const int result = native(manager, output, global, base);
        applyActiveExclusions(*selection);
        return result;
    }
    if (!plan) {
        state.store("library_selection_incomplete", std::memory_order_release);
        const int result = native(manager, output, global, base);
        applyActiveExclusions(*selection);
        return result;
    }
    Stack arrangedBase(*this);
    Stack arrangedGlobal(*this);
    arrangedBase.append(plan->base);
    arrangedGlobal.append(plan->global);
    const auto next = std::make_shared<const Rendered>(Rendered{manager, output, selection});
    // The engine owns copied entries, reference counts and both temporary stacks.
    // A throwing native composer may already have mutated output, so call it once.
    const int result = native(manager, output, arrangedGlobal.get(), arrangedBase.get());
    if (field<void*>(manager, abi::ResourceSource_lookupActiveStackOffset) == output) {
        std::atomic_store(&rendered, next);
        applyActiveExclusions(*selection);
    }
    state.store("library_composed", std::memory_order_release);
    return result;
}

void* ResourceStack::ownedResource(void* manager, const void* path) const {
    if (!installed.load(std::memory_order_acquire) || !source.enabled()) return nullptr;
    if (!field<bool>(manager, abi::ResourceSource_lookupRestrictedFlagOffset) ||
        !field<bool>(manager, abi::ResourceSource_lookupAllowlistFlagOffset)) return nullptr;
    const auto published = std::atomic_load(&rendered);
    if (!published || published->manager != manager) return nullptr;
    const auto active = field<void*>(manager, abi::ResourceSource_lookupActiveStackOffset);
    if (active != published->active) return nullptr;
    const auto& selection = published->selection;
    auto* candidate = reinterpret_cast<void*(*)(void*, const void*)>(anyLookup)(manager, path);
    if (!candidate) return nullptr;
    // AnyLookup lends an entry from the current stack for this call only.
    const auto begin = field<uintptr_t>(active, abi::ResourceSource_selectionBeginOffset);
    const auto end = field<uintptr_t>(active, abi::ResourceSource_selectionEndOffset);
    const auto position = reinterpret_cast<uintptr_t>(candidate);
    if (position < begin || position >= end || (position - begin) % abi::ResourceSource_selectionEntryBytes)
        return nullptr;
    const auto pack = field<void*>(candidate, abi::ResourceSource_lookupEntryPackOffset);
    const auto id = identity(pack);
    if (id && std::find(selection->enabled.begin(), selection->enabled.end(), *id) != selection->enabled.end())
        return candidate;
    return nullptr;
}

void* ResourceStack::lookup(void* manager, const void* path) const {
    void* candidate = ownedResource(manager, path);
    if (candidate) return candidate;
    return reinterpret_cast<void*(*)(void*, const void*)>(__atomic_load_n(&lookupOriginal, __ATOMIC_ACQUIRE))(manager, path);
}

bool ResourceStack::read(void* manager, const void* location, void* output) const {
    const auto* path = reinterpret_cast<const EngineString*(*)(const void*)>(locationPath)(location);
    void* candidate = ownedResource(manager, path);
    if (candidate) {
        EngineText copy(source.stringInit, source.stringRelease, stringView(*path));
        const auto pack = field<void*>(candidate, abi::ResourceSource_lookupEntryPackOffset);
        const auto subpack = field<int32_t>(candidate, abi::ResourceSource_lookupEntrySubpackOffset);
        return reinterpret_cast<bool(*)(void*, const void*, void*, int32_t)>(packRead)(pack, &copy.value, output, subpack);
    }
    return reinterpret_cast<bool(*)(void*, const void*, void*)>(__atomic_load_n(&readOriginal, __ATOMIC_ACQUIRE))(manager, location, output);
}

void ResourceStack::prepareLooseTextures(const std::shared_ptr<const ResourceSelection>& selection) {
    std::vector<std::optional<LooseTextureIndex>> next;
    if (selection) {
        next.reserve(selection->enabled.size());
        for (const PackIdentity& pack : selection->enabled)
            next.push_back(LooseTextureIndex::scan(pack.path));
    }
    std::unique_lock lock(looseMutex);
    looseIndexes = std::move(next);
    loosePacks.clear();
    looseActive.store(false, std::memory_order_release);
}

void ResourceStack::bindLooseTextures(const std::vector<void*>& packs) {
    std::unique_lock lock(looseMutex);
    loosePacks = packs;
    looseActive.store(!loosePacks.empty() && loosePacks.size() == looseIndexes.size(), std::memory_order_release);
}

void ResourceStack::endLooseTextureReload() {
    // Keep looseIndexes/loosePacks active post-reload so lazy-loaded entities, models, items,
    // and chunks continue falling back to lower packs or vanilla until the next reload replaces them.
}

bool ResourceStack::knownAbsentInOwnedPack(void* pack, const void* path) const {
    if (!looseActive.load(std::memory_order_acquire) || !pack || !path) return false;
    std::shared_lock lock(looseMutex);
    for (size_t i = 0; i < loosePacks.size() && i < looseIndexes.size(); ++i) {
        if (loosePacks[i] != pack) continue;
        if (!looseIndexes[i]) return false;
        return looseIndexes[i]->missing(stringView(*static_cast<const EngineString*>(path)));
    }
    return false;
}

bool ResourceStack::borrowIndexedPack(void* manager, const void* location, IndexedBorrow& out) const {
    if (!manager || !location) return false;
    const int32_t index = field<int32_t>(location, abi::ResourceSource_locationPackIndexOffset);
    if (index < 0) return false;
    out.stack = field<void*>(manager, abi::ResourceSource_lookupActiveStackOffset);
    if (!out.stack) return false;
    out.begin = field<uintptr_t>(out.stack, abi::ResourceSource_selectionBeginOffset);
    out.end = field<uintptr_t>(out.stack, abi::ResourceSource_selectionEndOffset);
    const size_t stride = abi::ResourceSource_selectionEntryBytes;
    if (!out.begin || out.end < out.begin || (out.end - out.begin) % stride) return false;
    const size_t count = (out.end - out.begin) / stride;
    if (count > 256 || static_cast<size_t>(index) >= count) return false;
    out.pack = field<void*>(reinterpret_cast<const void*>(out.begin + static_cast<size_t>(index) * stride),
        abi::ResourceSource_lookupEntryPackOffset);
    const auto published = std::atomic_load(&rendered);
    if (!published || !published->selection) return false;
    const std::optional<PackIdentity> id = identity(out.pack);
    return id && std::find(published->selection->enabled.begin(), published->selection->enabled.end(), *id) !=
        published->selection->enabled.end();
}

bool ResourceStack::contains(void* pack, const void* path, int32_t subpack, uintptr_t caller) const {
    const auto native = reinterpret_cast<bool(*)(void*, const void*, int32_t)>(
        __atomic_load_n(&containsOriginal, __ATOMIC_ACQUIRE));
    bool result = native(pack, path, subpack);
    if (result && knownAbsentInOwnedPack(pack, path)) result = false;
    if (caller == indexedContainsReturn && indexedAbsence && indexedAbsence->pack == pack) {
        ++indexedAbsence->calls;
        indexedAbsence->present = indexedAbsence->present || result;
    }
    return result;
}

bool ResourceStack::readIndexed(void* manager, const void* location, void* output, size_t count, const void* extensions) const {
    const auto native = reinterpret_cast<bool(*)(void*, const void*, void*, size_t, const void*)>(
        __atomic_load_n(&indexedReadOriginal, __ATOMIC_ACQUIRE));
    IndexedBorrow before{};
    const bool owned = looseActive.load(std::memory_order_acquire) && source.enabled() &&
        borrowIndexedPack(manager, location, before);
    IndexedAbsence frame{before.pack, 0, false};
    struct Scope {
        IndexedAbsence* previous = indexedAbsence;
        explicit Scope(IndexedAbsence* current) { indexedAbsence = current; }
        ~Scope() { indexedAbsence = previous; }
    } scope(owned ? &frame : nullptr);
    if (native(manager, location, output, count, extensions)) return true;
    IndexedBorrow after{};
    if (!owned || !frame.calls || frame.present || !borrowIndexedPack(manager, location, after) || before != after)
        return false;
    indexedAbsence = nullptr;
    return reinterpret_cast<bool(*)(void*, const void*, void*, size_t, const void*)>(extensionRead)(
        manager, location, output, count, extensions);
}

Json ResourceStack::capture(void* game) const {
    if (!installed.load(std::memory_order_acquire)) throw Error("resource_stack", "资源栈入口尚未安装");
    const auto active = entries(field<void*>(manager(game), abi::ResourceSource_lookupActiveStackOffset));
    const auto selection = source.snapshot();
    auto result = object();
    cJSON_AddBoolToObject(result.get(), "ready", true);
    cJSON_AddBoolToObject(result.get(), "applied", matches(active, *selection));
    cJSON_AddNumberToObject(result.get(), "activeCount", static_cast<double>(active.size()));
    auto* paths = cJSON_AddArrayToObject(result.get(), "managedPaths");
    for (const auto& entry : active) {
        if (entry.identity && std::find(selection->managed.begin(), selection->managed.end(), *entry.identity) != selection->managed.end())
            cJSON_AddItemToArray(paths, cJSON_CreateString(entry.identity->path.c_str()));
    }
    return result;
}

Json ResourceStack::scriptCapture(void* game, uint64_t worldRevision) const {
    if (!installed.load(std::memory_order_acquire)) throw Error("resource_stack", "资源栈入口尚未安装");
    const auto active = entries(field<void*>(manager(game), abi::ResourceSource_lookupActiveStackOffset));
    const auto selection = source.snapshot();
    auto result = object();
    cJSON_AddBoolToObject(result.get(), "ready", true);
    setString(result.get(), "worldRevision", std::to_string(worldRevision));
    auto* list = cJSON_AddArrayToObject(result.get(), "entries");
    const auto dataRoot = std::filesystem::path(source.root).parent_path().generic_string();
    for (size_t index = 0; index < active.size(); ++index) {
        const auto& entry = active[index];
        const char* category = "other";
        if (entry.identity) {
            const auto& id = *entry.identity;
            if (std::find(selection->managed.begin(), selection->managed.end(), id) != selection->managed.end())
                category = "managed";
            else category = packSource(id.path, dataRoot);
        }
        auto item = object();
        cJSON_AddNumberToObject(item.get(), "priority", static_cast<double>(index));
        setString(item.get(), "source", category);
        cJSON_AddItemToArray(list, item.release());
    }
    return result;
}

void* ResourceStack::manager(void* game) const {
    const auto result = reinterpret_cast<void*(*)(void*)>(managerGetter)(game);
    if (!result) throw Error("resource_stack", "游戏资源管理器尚未创建");
    return result;
}

bool ResourceStack::matches(const std::vector<PackEntry>& active, const ResourceSelection& selection) const {
    bool applied = active.size() >= selection.enabled.size();
    const std::shared_ptr<const Exclusions> rules = std::atomic_load(&exclusions);
    const bool checkExclusions = rules && (!rules->paths.empty() || !rules->uuids.empty() || rules->blockNetworkPacks);
    const std::string dataRoot = checkExclusions
        ? std::filesystem::path(source.root).parent_path().generic_string() : std::string{};
    for (size_t i = 0; i < active.size(); ++i) {
        if (i < selection.enabled.size()) applied = applied && active[i].identity == selection.enabled[i];
        else if (active[i].identity && std::find(selection.managed.begin(), selection.managed.end(), *active[i].identity) != selection.managed.end()) applied = false;
        if (applied && checkExclusions && entryExcluded(active[i].pack, active[i].identity, selection, *rules, dataRoot))
            applied = false;
    }
    return applied;
}

Json ResourceStack::status() const {
    std::lock_guard lock(installation);
    auto result = object();
    cJSON_AddBoolToObject(result.get(), "installed", installed.load(std::memory_order_acquire));
    const ResourceSource::State sourceState = source.state.load(std::memory_order_acquire);
    if (sourceState == ResourceSource::State::DirectoryUnavailable)
        setString(result.get(), "state", "resource_directory_unavailable");
    else if (sourceState == ResourceSource::State::InvalidSelection)
        setString(result.get(), "state", "resource_selection_invalid");
    else setString(result.get(), "state", state.load(std::memory_order_acquire));
    setString(result.get(), "reason", installationError);
    return result;
}

}
