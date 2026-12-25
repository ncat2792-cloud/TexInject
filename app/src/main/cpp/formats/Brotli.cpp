#include "Brotli.h"
#include "core/Json.h"
#include <brotli/decode.h>
#include <brotli/encode.h>
#include <array>
#include <memory>

namespace infinite::formats {

std::vector<uint8_t> decodeBrotli(std::span<const uint8_t> source, size_t limit, const char* errorCode) {
    const std::unique_ptr<BrotliDecoderState, decltype(&BrotliDecoderDestroyInstance)> decoder(
        BrotliDecoderCreateInstance(nullptr, nullptr, nullptr), BrotliDecoderDestroyInstance);
    if (!decoder) throw std::bad_alloc();
    const uint8_t* input = source.data();
    size_t available = source.size();
    std::vector<uint8_t> result;
    std::array<uint8_t, 65'536> buffer{};
    BrotliDecoderResult state = BROTLI_DECODER_RESULT_NEEDS_MORE_OUTPUT;
    while (state == BROTLI_DECODER_RESULT_NEEDS_MORE_OUTPUT) {
        uint8_t* output = buffer.data();
        size_t space = buffer.size();
        state = BrotliDecoderDecompressStream(decoder.get(), &available, &input, &space, &output, nullptr);
        const size_t produced = buffer.size() - space;
        if (produced > limit - result.size()) throw Error(errorCode, "Brotli decoded stream exceeds its byte limit");
        result.insert(result.end(), buffer.begin(), buffer.begin() + produced);
    }
    if (state != BROTLI_DECODER_RESULT_SUCCESS || available != 0)
        throw Error(errorCode, "Brotli stream is incomplete or contains trailing bytes");
    return result;
}

std::vector<uint8_t> encodeBrotli(std::span<const uint8_t> source, const char* errorCode) {
    size_t size = BrotliEncoderMaxCompressedSize(source.size());
    std::vector<uint8_t> result(size);
    if (!BrotliEncoderCompress(5, 22, BROTLI_MODE_GENERIC, source.size(), source.data(), &size, result.data()))
        throw Error(errorCode, "Brotli compression failed");
    result.resize(size);
    return result;
}

}
