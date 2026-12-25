#include "ResourceSource.h"
#include "PackOrder.h"
#include "ResourceStack.h"
#include "generated/Layout.h"
#include <algorithm>
#include <array>
#include <cstring>

namespace infinite::game {
namespace {

ResourceSource* source = nullptr;

// Nontrivial return ABI, with direct prvalue forwarding for its self-referencing sentinel.
struct EngineSourceMap {
    std::array<uint64_t, 5> opaque{};
    EngineSourceMap() = default;
    EngineSourceMap(const EngineSourceMap&) = delete;
    EngineSourceMap(EngineSourceMap&&) = delete;
    ~EngineSourceMap() {}
};
static_assert(sizeof(EngineSourceMap) == 40);

void appendOwned(void* owner, void* factory) {
    if (!source->enabled()) return;
    void* composite = field<void*>(owner, abi::ResourceSource_sourceCompositeOffset);
    EngineText root = source->text(source->root);
    void* directory = reinterpret_cast<void*(*)(void*, const void*, int, int, bool)>(source->factory)(
        factory, &root.value, abi::ResourceSource_resourceKind, abi::ResourceSource_sourceOrigin, false);
    if (!directory) {
        source->state.store(ResourceSource::State::DirectoryUnavailable, std::memory_order_release);
        return;
    }
    source->directoryTable.store(field<uintptr_t>(directory, 0), std::memory_order_release);
    reinterpret_cast<void(*)(void*, void*)>(source->append)(composite, directory);
}

void initialBuild(void* owner, void* factory) {
    reinterpret_cast<void(*)(void*, void*)>(source->initialOriginal)(owner, factory);
    appendOwned(owner, factory);
}

void rebuild(void* owner, void* factory) {
    reinterpret_cast<void(*)(void*, void*)>(source->rebuildOriginal)(owner, factory);
    appendOwned(owner, factory);
}

EngineSourceMap loadDirectory(void* directory, void* reportValue, void* context) {
    const uintptr_t expectedTable = source->directoryTable.load(std::memory_order_acquire);
    if (source->enabled() && directory && reportValue && context && expectedTable &&
        field<uintptr_t>(directory, 0) == expectedTable) {
        const auto& path = *reinterpret_cast<const EngineString*>(static_cast<char*>(directory) + abi::ResourceSource_directoryPathOffset);
        if (normalizePackPath(stringView(path)) == normalizePackPath(source->root)) {
            const std::shared_ptr<const ResourceSelection> selection = source->snapshot();
            for (const PackIdentity& entry : selection->enabled) {
                EngineText pack = source->text(entry.path);
                reinterpret_cast<bool(*)(void*, const void*, void*, void*)>(source->discover)(directory, &pack.value, reportValue, context);
            }
        }
    }
    return reinterpret_cast<EngineSourceMap(*)(void*, void*, void*)>(source->directoryOriginal)(directory, reportValue, context);
}

struct SelectionFrame {
    bool claimed = false;
    std::string json;
    std::shared_ptr<const ResourceSelection> selection;
};
thread_local SelectionFrame* currentSelection = nullptr;

class SelectionScope {
public:
    explicit SelectionScope(SelectionFrame* frame) : previous(currentSelection) { currentSelection = frame; }
    ~SelectionScope() { currentSelection = previous; }
private:
    SelectionFrame* previous;
};

class MemoryStream {
public:
    MemoryStream() : text(source->text("[]")) {
        reinterpret_cast<void(*)(void*, const void*, int)>(source->memoryCtor)(storage.data(), &text.value, abi::ResourceSource_memoryStreamMode);
    }
    ~MemoryStream() { reinterpret_cast<void(*)(void*)>(source->memoryDestroy)(storage.data()); }
    void* get() { return storage.data(); }
private:
    EngineText text;
    // Complete caller's stack reservation covers this native stream carrier.
    alignas(16) std::array<unsigned char, 512> storage{};
};

bool streamMissing(void* stream) {
    uintptr_t table;
    std::memcpy(&table, stream, 8);
    ptrdiff_t offset;
    std::memcpy(&offset, reinterpret_cast<const void*>(table - abi::ResourceSource_streamVbaseDistance), 8);
    const auto flags = *(static_cast<unsigned char*>(stream) + offset + abi::ResourceSource_streamStateOffset);
    return flags & abi::ResourceSource_streamFailureMask;
}

__attribute__((noinline)) EngineSelection readSelection(void* stream, void* repository, void* error) {
    const auto caller = reinterpret_cast<uintptr_t>(__builtin_extract_return_addr(__builtin_return_address(0)));
    const auto original = reinterpret_cast<EngineSelection(*)(void*, void*, void*)>(source->selectionOriginal);
    SelectionFrame frame;
    const bool selected = source->enabled() && caller == source->selectionReturn && !currentSelection;
    if (selected) frame.selection = source->snapshot();
    SelectionScope scope(selected ? &frame : nullptr);
    if (selected && streamMissing(stream)) {
        MemoryStream empty;
        return original(empty.get(), repository, error);
    }
    return original(stream, repository, error);
}

__attribute__((noinline)) bool parseSelection(void* parser, const char* begin, const char* end, void* root, bool comments) {
    const auto caller = reinterpret_cast<uintptr_t>(__builtin_extract_return_addr(__builtin_return_address(0)));
    const auto original = reinterpret_cast<bool(*)(void*, const char*, const char*, void*, bool)>(source->jsonOriginal);
    auto* frame = currentSelection;
    if (frame && !frame->claimed && caller == source->jsonReturn) {
        frame->claimed = true;
        try {
            std::string_view raw(begin ? begin : "", static_cast<size_t>(end - begin));
            if (raw.starts_with("\xEF\xBB\xBF")) raw.remove_prefix(3);
            const size_t first = raw.find_first_not_of(" \t\r\n");
            auto list = parse(first == std::string_view::npos ? std::string_view("[]") : raw.substr(first));
            auto merged = frame->selection->library.merge(list.get());
            if (source->stacks != nullptr) {
                Json filtered(cJSON_CreateArray(), cJSON_Delete);
                for (const cJSON* item = merged->child; item; item = item->next) {
                    const cJSON* packId = cJSON_GetObjectItemCaseSensitive(item, "pack_id");
                    if (cJSON_IsString(packId) && source->stacks->isExcludedGlobalUuid(packId->valuestring)) continue;
                    cJSON_AddItemToArray(filtered.get(), cJSON_Duplicate(item, true));
                }
                merged = std::move(filtered);
            }
            frame->json = encode(merged.get());
            begin = frame->json.data();
            end = begin + frame->json.size();
        } catch (const Error&) {
            source->state.store(ResourceSource::State::InvalidSelection, std::memory_order_release);
            return false;
        }
    }
    return original(parser, begin, end, root, comments);
}

}

ResourceSource::ResourceSource(std::string dataDirectory, auth::Session& session)
    : root(std::move(dataDirectory) + "/infinitecz_resources"), authentication(session) {}

void ResourceSource::prepare(resource::PackLibrary& library) {
    auto next = std::make_shared<ResourceSelection>();
    next->session = authentication.resourceGeneration();
    next->library = library.selection();
    const auto identify = [&](const resource::LibraryPack& pack) {
        const EngineUuid id = reinterpret_cast<EngineUuid(*)(const char*, size_t)>(uuidParse)(
            pack.uuid.data(), pack.uuid.size());
        if (!id.first && !id.second) throw Error("resource_identity", "资源包 UUID 解析为空");
        return PackIdentity{id, library.path(pack).string()};
    };
    for (const auto& pack : next->library.enabled) next->enabled.push_back(identify(pack));
    for (const auto& pack : next->library.managed) next->managed.push_back(identify(pack));
    const auto remember = [&](const auto& entries) {
        for (const auto& entry : entries) {
            if (std::find(next->managed.begin(), next->managed.end(), entry) == next->managed.end()) next->managed.push_back(entry);
        }
    };
    remember(next->enabled);
    if (const auto previous = snapshot()) remember(previous->managed);
    authentication.publishResources(next->session, [&] {
        std::atomic_store(&selection, std::shared_ptr<const ResourceSelection>(std::move(next)));
    });
}

bool ResourceSource::enabled() const {
    return state.load(std::memory_order_acquire) == State::Active && authentication.authorized();
}

void ResourceSource::install(Signatures& signatures, HookManager& hooks) {
    // Resolve the whole dependency set before the first instruction is patched.
    auto address = [&](const char* name) { return signatures.resolve(std::string("ResourceSource_") + name); };
    initialBuild = address("SourceInitialBuild");
    rebuild = address("SourceRebuild");
    append = address("CompositeAppend");
    factory = address("DirectoryFactory");
    stringInit = address("StringInit");
    uuidParse = address("UuidParse");
    discover = address("DirectoryDiscoverOne");
    directoryLoad = address("DirectoryLoad");
    selectionRead = address("SelectionRead");
    jsonParse = address("JsonMemoryParse");
    memoryCtor = address("MemoryStreamCtor");
    memoryDestroy = address("MemoryStreamDestroy");
    selectionReturn = address("StackInputWitness") + abi::ResourceSource_selectionReadCall + 4;
    jsonReturn = address("JsonStreamParse") + abi::ResourceSource_jsonMemoryParseCall + 4;
    const auto& image = signatures.image();
    if (image.branch(selectionReturn - 4) != selectionRead || image.branch(jsonReturn - 4) != jsonParse)
        throw Error("game_signature", "全局资源选择调用关系已变化");
    const auto releasePlt = image.branch(address("DirectoryDestroy") + abi::ResourceSource_directoryReleaseCall);
    if (image.instruction(releasePlt + 12) != 0xd61f0220U) throw Error("game_signature", "游戏字符串释放导入已变化");
    stringRelease = image.pointer(image.pageAddress(releasePlt, releasePlt + 4));
    source = this;
    hooks.install(this->initialBuild, reinterpret_cast<void*>(::infinite::game::initialBuild), &initialOriginal);
    hooks.install(this->rebuild, reinterpret_cast<void*>(::infinite::game::rebuild), &rebuildOriginal);
    hooks.install(directoryLoad, reinterpret_cast<void*>(loadDirectory), &directoryOriginal);
    hooks.install(selectionRead, reinterpret_cast<void*>(readSelection), &selectionOriginal);
    hooks.install(jsonParse, reinterpret_cast<void*>(parseSelection), &jsonOriginal);
}

}
