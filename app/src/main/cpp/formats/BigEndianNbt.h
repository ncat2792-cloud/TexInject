#pragma once

#include "core/Json.h"
#include <algorithm>
#include <array>
#include <limits>
#include <span>
#include <vector>
#include <zlib.h>

namespace infinite::formats::nbt {

using Bytes = std::span<const uint8_t>;
inline constexpr int gzipWindow = MAX_WBITS + 16;

[[noreturn]] inline void invalid(const char* code, const char* reason) {
    throw Error(code, reason);
}

class ZipStream {
public:
    ZipStream(bool writing, const char* code) : writing(writing) {
        constexpr int memoryLevel = 8;
        const int result = writing
            ? deflateInit2(&stream, Z_DEFAULT_COMPRESSION, Z_DEFLATED, gzipWindow, memoryLevel, Z_DEFAULT_STRATEGY)
            : inflateInit2(&stream, gzipWindow);
        if (result != Z_OK) invalid(code, "Cannot initialize NBT gzip");
    }
    ~ZipStream() {
        if (writing) deflateEnd(&stream);
        else inflateEnd(&stream);
    }
    ZipStream(const ZipStream&) = delete;
    ZipStream& operator=(const ZipStream&) = delete;
    z_stream stream{};
private:
    bool writing;
};

inline std::vector<uint8_t> gzipTransform(Bytes source, size_t limit, bool writing, const char* code) {
    if (source.size() > std::numeric_limits<uInt>::max()) invalid(code, "NBT gzip input exceeds the supported size");
    ZipStream zip(writing, code);
    zip.stream.next_in = const_cast<Bytef*>(source.data());
    zip.stream.avail_in = static_cast<uInt>(source.size());
    constexpr size_t chunkBytes = 64U * 1024U;
    std::array<uint8_t, chunkBytes> buffer;
    std::vector<uint8_t> result;
    int status;
    do {
        zip.stream.next_out = buffer.data();
        zip.stream.avail_out = static_cast<uInt>(buffer.size());
        status = writing ? deflate(&zip.stream, Z_FINISH) : inflate(&zip.stream, Z_NO_FLUSH);
        if (status != Z_OK && status != Z_STREAM_END) invalid(code, "Invalid or incomplete NBT gzip");
        const size_t produced = buffer.size() - zip.stream.avail_out;
        if (produced > limit - result.size()) invalid(code, "NBT exceeds the byte limit");
        result.insert(result.end(), buffer.begin(), buffer.begin() + produced);
    } while (status != Z_STREAM_END);
    if (zip.stream.avail_in != 0) invalid(code, "Trailing data after NBT gzip");
    return result;
}

inline bool isGzip(Bytes source) {
    constexpr std::array<uint8_t, 2> magic{0x1f, 0x8b};
    return source.size() >= magic.size() && std::equal(magic.begin(), magic.end(), source.begin());
}

}
