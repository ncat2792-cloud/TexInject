#include "StreamIo.h"
#include "core/Json.h"
#include <algorithm>
#include <cstring>

namespace infinite::formats {
namespace {

constexpr size_t ioChunkBytes = 256U * 1024U;
constexpr int maxNbtDepth = 64;

const std::array<uint32_t, 256>& crc32Table() {
    static const std::array<uint32_t, 256> table = [] {
        std::array<uint32_t, 256> out{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int bit = 0; bit < 8; ++bit) c = (c & 1u) ? ((c >> 1) ^ 0xEDB88320u) : (c >> 1);
            out[i] = c;
        }
        return out;
    }();
    return table;
}

} // namespace

void ByteReader::readExact(uint8_t* dst, size_t count, const char* errCode) {
    size_t done = 0;
    while (done < count) {
        const size_t got = readSome(dst + done, count - done);
        if (got == 0) throw Error(errCode, "流式读取提前到达文件末尾");
        done += got;
    }
}

void ByteReader::skip(uint64_t count, const char* errCode) {
    std::array<uint8_t, 16384> scratch;
    while (count > 0) {
        const size_t chunk = static_cast<size_t>(std::min<uint64_t>(count, scratch.size()));
        readExact(scratch.data(), chunk, errCode);
        count -= chunk;
    }
}

uint8_t ByteReader::readU8(const char* errCode) {
    uint8_t value = 0;
    readExact(&value, 1, errCode);
    return value;
}

uint16_t ByteReader::readBE16(const char* errCode) {
    uint8_t b[2];
    readExact(b, 2, errCode);
    return static_cast<uint16_t>((uint16_t{b[0]} << 8) | b[1]);
}

uint32_t ByteReader::readBE32(const char* errCode) {
    uint8_t b[4];
    readExact(b, 4, errCode);
    return (uint32_t{b[0]} << 24) | (uint32_t{b[1]} << 16) | (uint32_t{b[2]} << 8) | b[3];
}

uint64_t ByteReader::readBE64(const char* errCode) {
    uint8_t b[8];
    readExact(b, 8, errCode);
    uint64_t out = 0;
    for (uint8_t byte : b) out = (out << 8) | byte;
    return out;
}

uint16_t ByteReader::readLE16(const char* errCode) {
    uint8_t b[2];
    readExact(b, 2, errCode);
    return static_cast<uint16_t>(b[0] | (uint16_t{b[1]} << 8));
}

uint32_t ByteReader::readLE32(const char* errCode) {
    uint8_t b[4];
    readExact(b, 4, errCode);
    return uint32_t{b[0]} | (uint32_t{b[1]} << 8) | (uint32_t{b[2]} << 16) | (uint32_t{b[3]} << 24);
}

uint64_t ByteReader::readLE64(const char* errCode) {
    uint8_t b[8];
    readExact(b, 8, errCode);
    uint64_t out = 0;
    for (int i = 7; i >= 0; --i) out = (out << 8) | b[i];
    return out;
}

int16_t ByteReader::readBEI16(const char* errCode) { return static_cast<int16_t>(readBE16(errCode)); }
int32_t ByteReader::readBEI32(const char* errCode) { return static_cast<int32_t>(readBE32(errCode)); }
int64_t ByteReader::readBEI64(const char* errCode) { return static_cast<int64_t>(readBE64(errCode)); }
int32_t ByteReader::readLEI32(const char* errCode) { return static_cast<int32_t>(readLE32(errCode)); }

std::string ByteReader::readNbtString(const char* errCode) {
    const uint16_t len = readBE16(errCode);
    std::string out(len, '\0');
    if (len > 0) readExact(reinterpret_cast<uint8_t*>(out.data()), len, errCode);
    return out;
}

enum class NbtTag : uint8_t {
    End = 0, Byte = 1, Short = 2, Int = 3, Long = 4, Float = 5, Double = 6,
    ByteArray = 7, String = 8, List = 9, Compound = 10, IntArray = 11, LongArray = 12
};

void ByteReader::skipNbtTag(uint8_t tagType, const char* errCode, int depth) {
    if (depth > maxNbtDepth) throw Error(errCode, "NBT 嵌套层数超出限制");
    switch (static_cast<NbtTag>(tagType)) {
    case NbtTag::Byte: skip(1, errCode); return;
    case NbtTag::Short: skip(2, errCode); return;
    case NbtTag::Int: case NbtTag::Float: skip(4, errCode); return;
    case NbtTag::Long: case NbtTag::Double: skip(8, errCode); return;
    case NbtTag::ByteArray: {
        const int32_t len = readBEI32(errCode);
        if (len < 0) throw Error(errCode, "NBT ByteArray 长度无效");
        skip(static_cast<uint64_t>(len), errCode);
        return;
    }
    case NbtTag::String: skip(readBE16(errCode), errCode); return;
    case NbtTag::List: {
        const uint8_t childType = readU8(errCode);
        const int32_t count = readBEI32(errCode);
        if (count < 0) throw Error(errCode, "NBT List 长度无效");
        for (int32_t i = 0; i < count; ++i) skipNbtTag(childType, errCode, depth + 1);
        return;
    }
    case NbtTag::Compound:
        for (;;) {
            const uint8_t childType = readU8(errCode);
            if (childType == static_cast<uint8_t>(NbtTag::End)) return;
            skip(readBE16(errCode), errCode);
            skipNbtTag(childType, errCode, depth + 1);
        }
    case NbtTag::IntArray: {
        const int32_t len = readBEI32(errCode);
        if (len < 0) throw Error(errCode, "NBT IntArray 长度无效");
        skip(static_cast<uint64_t>(len) * 4ULL, errCode);
        return;
    }
    case NbtTag::LongArray: {
        const int32_t len = readBEI32(errCode);
        if (len < 0) throw Error(errCode, "NBT LongArray 长度无效");
        skip(static_cast<uint64_t>(len) * 8ULL, errCode);
        return;
    }
    default: throw Error(errCode, "未知 NBT 标签类型");
    }
}

void ByteReader::copyToFile(uint64_t count, FILE* out, const char* errCode) {
    std::vector<uint8_t> buf(ioChunkBytes);
    while (count > 0) {
        const size_t chunk = static_cast<size_t>(std::min<uint64_t>(count, buf.size()));
        readExact(buf.data(), chunk, errCode);
        if (std::fwrite(buf.data(), 1, chunk, out) != chunk)
            throw Error(errCode, "写入临时流文件失败");
        count -= chunk;
    }
}

FileByteReader::FileByteReader(const std::filesystem::path& path, const char* errCode)
    : ioBuffer(ioChunkBytes) {
    file = std::fopen(path.c_str(), "rb");
    if (!file) throw Error(errCode, "无法打开建筑文件");
    std::setvbuf(file, reinterpret_cast<char*>(ioBuffer.data()), _IOFBF, ioBuffer.size());
    std::error_code ec;
    totalSize = std::filesystem::file_size(path, ec);
    if (ec) {
        std::fclose(file);
        file = nullptr;
        throw Error(errCode, "无法读取建筑文件大小");
    }
}

FileByteReader::~FileByteReader() {
    if (file) std::fclose(file);
}

size_t FileByteReader::readSome(uint8_t* dst, size_t maxBytes) {
    return std::fread(dst, 1, maxBytes, file);
}

void FileByteReader::rewindTo(uint64_t offset, const char* errCode) {
    if (fseeko(file, static_cast<off_t>(offset), SEEK_SET) != 0)
        throw Error(errCode, "文件定位失败");
}

size_t MemoryByteReader::readSome(uint8_t* dst, size_t maxBytes) {
    if (cursor >= bytes.size()) return 0;
    const size_t take = std::min(maxBytes, bytes.size() - cursor);
    std::memcpy(dst, bytes.data() + cursor, take);
    cursor += take;
    return take;
}

GzipByteReader::GzipByteReader(ByteReader& source, const char* errCode)
    : upstream(source), code(errCode), inBuf(ioChunkBytes) {
    if (inflateInit2(&stream, MAX_WBITS + 16) != Z_OK)
        throw Error(code, "无法初始化 Gzip 流式解码器");
    initialized = true;
}

GzipByteReader::~GzipByteReader() {
    if (initialized) inflateEnd(&stream);
}

size_t GzipByteReader::readSome(uint8_t* dst, size_t maxBytes) {
    if (finished || maxBytes == 0) return 0;
    stream.next_out = dst;
    stream.avail_out = static_cast<uInt>(std::min<size_t>(maxBytes, 0x40000000u));
    while (stream.avail_out > 0) {
        if (stream.avail_in == 0) {
            const size_t got = upstream.readSome(inBuf.data(), inBuf.size());
            if (got == 0) {
                if (stream.next_out != dst) break;
                throw Error(code, "Gzip 压缩流不完整");
            }
            stream.next_in = inBuf.data();
            stream.avail_in = static_cast<uInt>(got);
        }
        const int rc = inflate(&stream, Z_NO_FLUSH);
        if (rc == Z_STREAM_END) {
            finished = true;
            break;
        }
        if (rc != Z_OK) throw Error(code, "Gzip 压缩流损坏");
        if (stream.next_out != dst) break;
    }
    return static_cast<size_t>(stream.next_out - dst);
}

BrotliByteReader::BrotliByteReader(ByteReader& source, const char* errCode)
    : upstream(source), code(errCode), inBuf(ioChunkBytes) {
    state = BrotliDecoderCreateInstance(nullptr, nullptr, nullptr);
    if (!state) throw Error(code, "无法初始化 Brotli 流式解码器");
}

BrotliByteReader::~BrotliByteReader() {
    if (state) BrotliDecoderDestroyInstance(state);
}

size_t BrotliByteReader::readSome(uint8_t* dst, size_t maxBytes) {
    if (finished || maxBytes == 0) return 0;
    uint8_t* nextOut = dst;
    size_t availOut = maxBytes;
    while (availOut > 0) {
        if (availIn == 0) {
            const size_t got = upstream.readSome(inBuf.data(), inBuf.size());
            nextIn = inBuf.data();
            availIn = got;
        }
        const BrotliDecoderResult res = BrotliDecoderDecompressStream(
            state, &availIn, &nextIn, &availOut, &nextOut, nullptr);
        if (res == BROTLI_DECODER_RESULT_SUCCESS) {
            finished = true;
            break;
        }
        if (res == BROTLI_DECODER_RESULT_ERROR) throw Error(code, "Brotli 压缩流损坏");
        if (res == BROTLI_DECODER_RESULT_NEEDS_MORE_INPUT && availIn == 0 && nextOut == dst)
            throw Error(code, "Brotli 压缩流不完整");
        if (nextOut != dst) break;
    }
    return static_cast<size_t>(nextOut - dst);
}

GcmByteReader::GcmByteReader(ByteReader& source, uint64_t cipherBytes, std::string_view key,
    std::string_view nonce, std::string_view aad, const char* errCode)
    : upstream(source), remaining(cipherBytes), code(errCode), inBuf(ioChunkBytes) {
    if (!gcm.start(key, nonce, aad, false)) throw Error(code, "无法初始化 GCM 流式解密");
}

size_t GcmByteReader::readSome(uint8_t* dst, size_t maxBytes) {
    if (remaining == 0 || maxBytes == 0) {
        if (remaining == 0 && !verified) verifyFinished();
        return 0;
    }
    const size_t want = static_cast<size_t>(std::min<uint64_t>({remaining, maxBytes, inBuf.size()}));
    const size_t got = upstream.readSome(inBuf.data(), want);
    if (got == 0) throw Error(code, "加密建筑流提前结束");
    int written = 0;
    if (!gcm.update(inBuf.data(), got, dst, written)) throw Error(code, "GCM 解密失败");
    remaining -= got;
    if (remaining == 0 && !verified) verifyFinished();
    return static_cast<size_t>(written);
}

void GcmByteReader::verifyFinished() {
    if (verified) return;
    if (remaining != 0) throw Error(code, "加密载荷未完全读取");
    std::array<uint8_t, 16> tag{};
    upstream.readExact(tag.data(), tag.size(), code);
    std::array<uint8_t, 32> tail{};
    int written = 0;
    if (!gcm.finishDecrypt(tag, tail.data(), written))
        throw Error(code, "Infinity 文件认证校验失败");
    verified = true;
}

void ByteWriter::writeU8(uint8_t v) { write(&v, 1); }

void ByteWriter::writeBE16(uint16_t v) {
    const uint8_t b[2]{static_cast<uint8_t>(v >> 8), static_cast<uint8_t>(v)};
    write(b, 2);
}

void ByteWriter::writeBE32(uint32_t v) {
    const uint8_t b[4]{static_cast<uint8_t>(v >> 24), static_cast<uint8_t>(v >> 16),
        static_cast<uint8_t>(v >> 8), static_cast<uint8_t>(v)};
    write(b, 4);
}

void ByteWriter::writeBE64(uint64_t v) {
    uint8_t b[8];
    for (int i = 7; i >= 0; --i) { b[i] = static_cast<uint8_t>(v); v >>= 8; }
    write(b, 8);
}

void ByteWriter::writeLE16(uint16_t v) {
    const uint8_t b[2]{static_cast<uint8_t>(v), static_cast<uint8_t>(v >> 8)};
    write(b, 2);
}

void ByteWriter::writeLE32(uint32_t v) {
    const uint8_t b[4]{static_cast<uint8_t>(v), static_cast<uint8_t>(v >> 8),
        static_cast<uint8_t>(v >> 16), static_cast<uint8_t>(v >> 24)};
    write(b, 4);
}

void ByteWriter::writeLE64(uint64_t v) {
    uint8_t b[8];
    for (int i = 0; i < 8; ++i) { b[i] = static_cast<uint8_t>(v); v >>= 8; }
    write(b, 8);
}

void ByteWriter::writeNbtString(std::string_view text) {
    writeBE16(static_cast<uint16_t>(text.size()));
    if (!text.empty()) write(reinterpret_cast<const uint8_t*>(text.data()), text.size());
}

void ByteWriter::writeVarU32(uint32_t v) {
    uint8_t b[5];
    size_t n = 0;
    do {
        uint8_t byte = static_cast<uint8_t>(v & 0x7Fu);
        v >>= 7;
        if (v != 0) byte |= 0x80u;
        b[n++] = byte;
    } while (v != 0);
    write(b, n);
}

void ByteWriter::writeCString(std::string_view text) {
    if (!text.empty()) write(reinterpret_cast<const uint8_t*>(text.data()), text.size());
    writeU8(0);
}

FileByteWriter::FileByteWriter(const std::filesystem::path& path, const char* errCode)
    : code(errCode), ioBuffer(ioChunkBytes) {
    file = std::fopen(path.c_str(), "wb");
    if (!file) throw Error(code, "无法创建输出建筑文件");
    std::setvbuf(file, reinterpret_cast<char*>(ioBuffer.data()), _IOFBF, ioBuffer.size());
}

FileByteWriter::~FileByteWriter() {
    if (file && !closed) std::fclose(file);
}

void FileByteWriter::write(const uint8_t* src, size_t count) {
    if (count == 0) return;
    if (std::fwrite(src, 1, count, file) != count) throw Error(code, "写入输出建筑文件失败");
    written += count;
}

void FileByteWriter::finish() {
    if (closed || !file) return;
    const int flushRc = std::fflush(file);
    const int closeRc = std::fclose(file);
    file = nullptr;
    closed = true;
    if (flushRc != 0 || closeRc != 0) throw Error(code, "刷盘输出建筑文件失败");
}

void Crc32ByteWriter::write(const uint8_t* src, size_t count) {
    const std::array<uint32_t, 256>& table = crc32Table();
    for (size_t i = 0; i < count; ++i) crc = table[(crc ^ src[i]) & 0xFFu] ^ (crc >> 8);
    written += count;
    downstream.write(src, count);
}

GzipByteWriter::GzipByteWriter(ByteWriter& target, const char* errCode, int level)
    : downstream(target), code(errCode), outBuf(ioChunkBytes) {
    if (deflateInit2(&stream, level, Z_DEFLATED, MAX_WBITS + 16, 8, Z_DEFAULT_STRATEGY) != Z_OK)
        throw Error(code, "无法初始化 Gzip 流式编码器");
    initialized = true;
}

GzipByteWriter::~GzipByteWriter() {
    if (initialized) deflateEnd(&stream);
}

void GzipByteWriter::write(const uint8_t* src, size_t count) {
    if (count == 0) return;
    size_t offset = 0;
    while (offset < count) {
        const uInt step = static_cast<uInt>(std::min<size_t>(count - offset, 0x40000000u));
        stream.next_in = const_cast<Bytef*>(src + offset);
        stream.avail_in = step;
        while (stream.avail_in > 0) {
            stream.next_out = outBuf.data();
            stream.avail_out = static_cast<uInt>(outBuf.size());
            if (deflate(&stream, Z_NO_FLUSH) != Z_OK) throw Error(code, "Gzip 流式压缩失败");
            const size_t produced = outBuf.size() - stream.avail_out;
            if (produced > 0) downstream.write(outBuf.data(), produced);
        }
        offset += step;
    }
}

void GzipByteWriter::finish() {
    if (finished || !initialized) return;
    stream.next_in = nullptr;
    stream.avail_in = 0;
    for (;;) {
        stream.next_out = outBuf.data();
        stream.avail_out = static_cast<uInt>(outBuf.size());
        const int rc = deflate(&stream, Z_FINISH);
        if (rc != Z_OK && rc != Z_STREAM_END) throw Error(code, "Gzip 压缩收尾失败");
        const size_t produced = outBuf.size() - stream.avail_out;
        if (produced > 0) downstream.write(outBuf.data(), produced);
        if (rc == Z_STREAM_END) break;
    }
    finished = true;
}

BrotliByteWriter::BrotliByteWriter(ByteWriter& target, const char* errCode, int quality)
    : downstream(target), code(errCode), outBuf(ioChunkBytes) {
    state = BrotliEncoderCreateInstance(nullptr, nullptr, nullptr);
    if (!state) throw Error(code, "无法初始化 Brotli 流式编码器");
    BrotliEncoderSetParameter(state, BROTLI_PARAM_QUALITY, static_cast<uint32_t>(quality));
}

BrotliByteWriter::~BrotliByteWriter() {
    if (state) BrotliEncoderDestroyInstance(state);
}

void BrotliByteWriter::drain(BrotliEncoderOperation op, const uint8_t* src, size_t count) {
    size_t availIn = count;
    const uint8_t* nextIn = src;
    for (;;) {
        size_t availOut = outBuf.size();
        uint8_t* nextOut = outBuf.data();
        if (!BrotliEncoderCompressStream(state, op, &availIn, &nextIn, &availOut, &nextOut, nullptr))
            throw Error(code, "Brotli 流式压缩失败");
        const size_t produced = outBuf.size() - availOut;
        if (produced > 0) downstream.write(outBuf.data(), produced);
        if (op == BROTLI_OPERATION_PROCESS && availIn == 0 && !BrotliEncoderHasMoreOutput(state)) break;
        if (op == BROTLI_OPERATION_FINISH && BrotliEncoderIsFinished(state)) break;
    }
}

void BrotliByteWriter::write(const uint8_t* src, size_t count) {
    if (count > 0) drain(BROTLI_OPERATION_PROCESS, src, count);
}

void BrotliByteWriter::finish() {
    if (finished || !state) return;
    drain(BROTLI_OPERATION_FINISH, nullptr, 0);
    finished = true;
}

GcmByteWriter::GcmByteWriter(ByteWriter& target, std::string_view key, std::string_view nonce,
    std::string_view aad, const char* errCode)
    : downstream(target), code(errCode), outBuf(ioChunkBytes) {
    if (!gcm.start(key, nonce, aad, true)) throw Error(code, "无法初始化 GCM 流式加密");
}

void GcmByteWriter::write(const uint8_t* src, size_t count) {
    size_t offset = 0;
    while (offset < count) {
        const size_t step = std::min(count - offset, outBuf.size());
        int written = 0;
        if (!gcm.update(src + offset, step, outBuf.data(), written)) throw Error(code, "GCM 加密失败");
        if (written > 0) downstream.write(outBuf.data(), static_cast<size_t>(written));
        offset += step;
    }
}

void GcmByteWriter::finish() {
    if (finished) return;
    std::array<uint8_t, 32> tail{};
    std::array<uint8_t, 16> tag{};
    int written = 0;
    if (!gcm.finishEncrypt(tail.data(), written, tag)) throw Error(code, "GCM 加密收尾失败");
    if (written > 0) downstream.write(tail.data(), static_cast<size_t>(written));
    downstream.write(tag.data(), tag.size());
    finished = true;
}

}
