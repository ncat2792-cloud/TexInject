#include "PixelArt.h"

#include "core/Json.h"
#include "infinite_rust_storage.h"

#include <cassert>

namespace infinite::building {

PixelArtPreview previewPixelArt(std::span<const uint8_t> argb, size_t width) {
    assert(width > 0);
    struct Guard {
        IrPixelArtPreview raw{};
        ~Guard() { ir_pixel_art_preview_free(&raw); }
    } guard;
    IrError err{};
    if (!ir_pixel_art_preview(argb.data(), argb.size(), width, &guard.raw, &err))
        throw Error(err.code, err.message);
    PixelArtPreview result;
    result.indices.assign(guard.raw.indices.ptr, guard.raw.indices.ptr + guard.raw.indices.len);
    result.materials.reserve(guard.raw.materials_len);
    for (size_t i = 0; i < guard.raw.materials_len; ++i) {
        const IrPixelArtMaterial& entry = guard.raw.materials_ptr[i];
        result.materials.push_back({
            entry.index,
            entry.argb,
            std::string_view(reinterpret_cast<const char*>(entry.name_ptr), entry.name_len),
            entry.data,
            entry.count,
        });
    }
    return result;
}

std::string encodePixelArtBuilding(std::span<const uint8_t> indices, size_t width, size_t height,
    int rotateX, int rotateY) {
    assert(width > 0 && height > 0);
    IrBytes raw{};
    IrError err{};
    if (!ir_pixel_art_encode_ibuild(indices.data(), indices.size(), width, height, rotateX, rotateY, &raw, &err))
        throw Error(err.code, err.message);
    struct Guard {
        IrBytes bytes;
        ~Guard() { ir_bytes_free(bytes); }
    } guard{raw};
    return std::string(reinterpret_cast<const char*>(raw.ptr), raw.len);
}

}
