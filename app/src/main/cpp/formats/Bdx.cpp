#include "Bdx.h"
#include "Brotli.h"
#include "core/Json.h"
#include "infinite_rust_formats.h"
#include <cstring>

namespace infinite::formats {
namespace {

constexpr size_t maxBytes = 1024U * 1024U * 1024U;

std::string copyBytes(const IrBytes& value) {
    if (!value.ptr || value.len == 0) return {};
    return std::string(reinterpret_cast<const char*>(value.ptr), value.len);
}

IrSlice sliceOf(const std::string& text) {
    return {reinterpret_cast<const uint8_t*>(text.data()), text.size()};
}

struct RuntimeContext {
    const Bdx::RuntimeLookup& lookup;
    std::optional<Error> caught;
};

bool runtimeBridge(void* ctx, uint8_t pool, uint32_t id,
                   uint8_t* nameBuf, size_t nameCap, size_t* nameLen, uint16_t* outAux) {
    RuntimeContext* state = static_cast<RuntimeContext*>(ctx);
    try {
        const Bdx::RuntimeBlock value = state->lookup(pool, id);
        if (value.identifier.size() > nameCap) {
            state->caught.emplace("bdx_file", "BDX runtime block identifier exceeds buffer");
            return false;
        }
        if (!value.identifier.empty())
            std::memcpy(nameBuf, value.identifier.data(), value.identifier.size());
        *nameLen = value.identifier.size();
        *outAux = value.aux;
        return true;
    } catch (const Error& err) {
        state->caught.emplace(err.code, err.what());
        return false;
    }
}

}

Bdx readBdx(std::span<const uint8_t> source, const Bdx::RuntimeLookup& runtime) {
    if (source.size() < 4 || source.size() > maxBytes || source[0] != 'B' || source[1] != 'D' || source[2] != '@')
        throw Error("bdx_file", "BDX requires its BD@ Brotli header");
    const std::vector<uint8_t> decoded = decodeBrotli(source.subspan(3), maxBytes, "bdx_file");

    struct Guard {
        IrBdxDoc raw{};
        ~Guard() { ir_bdx_free(&raw); }
    } guard;
    RuntimeContext ctx{runtime, std::nullopt};
    const IrBdxRuntimeCallback cb = runtime ? &runtimeBridge : nullptr;
    IrError err{};
    if (!ir_bdx_parse(decoded.data(), decoded.size(), cb, &ctx, &guard.raw, &err)) {
        if (ctx.caught) throw *ctx.caught;
        throw Error(err.code, err.message);
    }

    Bdx doc;
    doc.author = copyBytes(guard.raw.author);
    doc.blocks.reserve(guard.raw.blocks_len);
    for (size_t i = 0; i < guard.raw.blocks_len; ++i) {
        const IrBdxBlock& src = guard.raw.blocks_ptr[i];
        Bdx::Block block;
        block.position = {src.position[0], src.position[1], src.position[2]};
        block.identifier = copyBytes(src.identifier);
        block.states = copyBytes(src.states);
        block.aux = src.aux;
        if (src.has_command) {
            block.command = Bdx::Command{
                src.command.mode,
                src.command.tick_delay,
                copyBytes(src.command.text),
                copyBytes(src.command.name),
                copyBytes(src.command.last_output),
                src.command.execute_first,
                src.command.track_output,
                src.command.conditional,
                src.command.need_redstone,
            };
        }
        block.items.reserve(src.items_len);
        for (size_t j = 0; j < src.items_len; ++j) {
            const IrBdxItem& item = src.items_ptr[j];
            block.items.push_back({copyBytes(item.identifier), item.count, item.slot, item.aux});
        }
        if (src.entity_nbt.ptr && src.entity_nbt.len > 0)
            block.entityNbt.assign(src.entity_nbt.ptr, src.entity_nbt.ptr + src.entity_nbt.len);
        doc.blocks.push_back(std::move(block));
    }
    return doc;
}

std::vector<uint8_t> writeBdx(const Bdx& document) {
    std::vector<IrBdxItemView> allItems;
    size_t totalItems = 0;
    for (const Bdx::Block& blk : document.blocks) totalItems += blk.items.size();
    allItems.reserve(totalItems);

    std::vector<IrBdxBlockView> blocks;
    blocks.reserve(document.blocks.size());
    for (const Bdx::Block& blk : document.blocks) {
        const size_t itemOffset = allItems.size();
        for (const Bdx::Item& item : blk.items)
            allItems.push_back({sliceOf(item.identifier), item.count, item.slot, item.aux});
        IrBdxCommandView cmd{};
        if (blk.command) {
            cmd = {
                blk.command->mode,
                blk.command->tickDelay,
                sliceOf(blk.command->text),
                sliceOf(blk.command->name),
                sliceOf(blk.command->lastOutput),
                blk.command->executeFirst,
                blk.command->trackOutput,
                blk.command->conditional,
                blk.command->needRedstone,
            };
        }
        blocks.push_back({
            {blk.position[0], blk.position[1], blk.position[2]},
            sliceOf(blk.identifier),
            sliceOf(blk.states),
            blk.aux,
            blk.command.has_value(),
            cmd,
            blk.items.empty() ? nullptr : allItems.data() + itemOffset,
            blk.items.size(),
            {blk.entityNbt.data(), blk.entityNbt.size()},
        });
    }

    const IrBdxDocView view{sliceOf(document.author), blocks.data(), blocks.size()};
    IrBytes raw{};
    IrError err{};
    if (!ir_bdx_write(&view, &raw, &err))
        throw Error(err.code, err.message);
    struct Guard {
        IrBytes bytes;
        ~Guard() { ir_bytes_free(bytes); }
    } guard{raw};

    const std::vector<uint8_t> payload = encodeBrotli(std::span<const uint8_t>(raw.ptr, raw.len), "bdx_file");
    std::vector<uint8_t> compressed{'B', 'D', '@'};
    compressed.insert(compressed.end(), payload.begin(), payload.end());
    return compressed;
}

}
