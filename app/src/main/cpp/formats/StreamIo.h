#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <zlib.h>
#include <brotli/decode.h>
#include <brotli/encode.h>
#include "platform/crypto/Crypto.h"

namespace infinite::formats {

class ByteReader {
public:
    virtual ~ByteReader() = default;
    virtual size_t readSome(uint8_t* dst, size_t maxBytes) = 0;

    void readExact(uint8_t* dst, size_t count, const char* errCode);
    void skip(uint64_t count, const char* errCode);
    uint8_t readU8(const char* errCode);
    uint16_t readBE16(const char* errCode);
    uint32_t readBE32(const char* errCode);
    uint64_t readBE64(const char* errCode);
    uint16_t readLE16(const char* errCode);
    uint32_t readLE32(const char* errCode);
    uint64_t readLE64(const char* errCode);
    int16_t readBEI16(const char* errCode);
    int32_t readBEI32(const char* errCode);
    int64_t readBEI64(const char* errCode);
    int32_t readLEI32(const char* errCode);
    std::string readNbtString(const char* errCode);
    void skipNbtTag(uint8_t tagType, const char* errCode, int depth = 0);
    void copyToFile(uint64_t count, FILE* out, const char* errCode);
};

class FileByteReader final : public ByteReader {
public:
    FileByteReader(const std::filesystem::path& path, const char* errCode);
    ~FileByteReader() override;
    FileByteReader(const FileByteReader&) = delete;
    FileByteReader& operator=(const FileByteReader&) = delete;
    size_t readSome(uint8_t* dst, size_t maxBytes) override;
    uint64_t size() const { return totalSize; }
    void rewindTo(uint64_t offset, const char* errCode);

private:
    FILE* file = nullptr;
    uint64_t totalSize = 0;
    std::vector<uint8_t> ioBuffer;
};

class MemoryByteReader final : public ByteReader {
public:
    explicit MemoryByteReader(std::span<const uint8_t> data) : bytes(data) {}
    size_t readSome(uint8_t* dst, size_t maxBytes) override;
    void rewindTo(size_t offset) { cursor = offset; }
    size_t size() const { return bytes.size(); }

private:
    std::span<const uint8_t> bytes;
    size_t cursor = 0;
};

class GzipByteReader final : public ByteReader {
public:
    GzipByteReader(ByteReader& source, const char* errCode);
    ~GzipByteReader() override;
    GzipByteReader(const GzipByteReader&) = delete;
    GzipByteReader& operator=(const GzipByteReader&) = delete;
    size_t readSome(uint8_t* dst, size_t maxBytes) override;

private:
    ByteReader& upstream;
    const char* code;
    z_stream stream{};
    std::vector<uint8_t> inBuf;
    bool initialized = false;
    bool finished = false;
};

class BrotliByteReader final : public ByteReader {
public:
    BrotliByteReader(ByteReader& source, const char* errCode);
    ~BrotliByteReader() override;
    BrotliByteReader(const BrotliByteReader&) = delete;
    BrotliByteReader& operator=(const BrotliByteReader&) = delete;
    size_t readSome(uint8_t* dst, size_t maxBytes) override;

private:
    ByteReader& upstream;
    const char* code;
    BrotliDecoderState* state = nullptr;
    std::vector<uint8_t> inBuf;
    const uint8_t* nextIn = nullptr;
    size_t availIn = 0;
    bool finished = false;
};

class GcmByteReader final : public ByteReader {
public:
    GcmByteReader(ByteReader& source, uint64_t cipherBytes, std::string_view key,
        std::string_view nonce, std::string_view aad, const char* errCode);
    size_t readSome(uint8_t* dst, size_t maxBytes) override;
    void verifyFinished();

private:
    ByteReader& upstream;
    uint64_t remaining;
    const char* code;
    crypto::GcmStream gcm;
    std::vector<uint8_t> inBuf;
    bool verified = false;
};

class ByteWriter {
public:
    virtual ~ByteWriter() = default;
    virtual void write(const uint8_t* src, size_t count) = 0;
    virtual void finish() {}

    void writeU8(uint8_t v);
    void writeBE16(uint16_t v);
    void writeBE32(uint32_t v);
    void writeBE64(uint64_t v);
    void writeLE16(uint16_t v);
    void writeLE32(uint32_t v);
    void writeLE64(uint64_t v);
    void writeNbtString(std::string_view text);
    void writeVarU32(uint32_t v);
    void writeCString(std::string_view text);
};

class FileByteWriter final : public ByteWriter {
public:
    FileByteWriter(const std::filesystem::path& path, const char* errCode);
    ~FileByteWriter() override;
    FileByteWriter(const FileByteWriter&) = delete;
    FileByteWriter& operator=(const FileByteWriter&) = delete;
    void write(const uint8_t* src, size_t count) override;
    void finish() override;
    uint64_t bytesWritten() const { return written; }

private:
    FILE* file = nullptr;
    const char* code;
    uint64_t written = 0;
    std::vector<uint8_t> ioBuffer;
    bool closed = false;
};

class Crc32ByteWriter final : public ByteWriter {
public:
    explicit Crc32ByteWriter(ByteWriter& target) : downstream(target) {}
    void write(const uint8_t* src, size_t count) override;
    uint32_t checksum() const { return ~crc; }
    uint64_t bytesWritten() const { return written; }

private:
    ByteWriter& downstream;
    uint32_t crc = 0xFFFFFFFFu;
    uint64_t written = 0;
};

class GzipByteWriter final : public ByteWriter {
public:
    GzipByteWriter(ByteWriter& target, const char* errCode, int level = 1);
    ~GzipByteWriter() override;
    GzipByteWriter(const GzipByteWriter&) = delete;
    GzipByteWriter& operator=(const GzipByteWriter&) = delete;
    void write(const uint8_t* src, size_t count) override;
    void finish() override;

private:
    ByteWriter& downstream;
    const char* code;
    z_stream stream{};
    std::vector<uint8_t> outBuf;
    bool initialized = false;
    bool finished = false;
};

class BrotliByteWriter final : public ByteWriter {
public:
    BrotliByteWriter(ByteWriter& target, const char* errCode, int quality = 2);
    ~BrotliByteWriter() override;
    BrotliByteWriter(const BrotliByteWriter&) = delete;
    BrotliByteWriter& operator=(const BrotliByteWriter&) = delete;
    void write(const uint8_t* src, size_t count) override;
    void finish() override;

private:
    void drain(BrotliEncoderOperation op, const uint8_t* src, size_t count);
    ByteWriter& downstream;
    const char* code;
    BrotliEncoderState* state = nullptr;
    std::vector<uint8_t> outBuf;
    bool finished = false;
};

class GcmByteWriter final : public ByteWriter {
public:
    GcmByteWriter(ByteWriter& target, std::string_view key, std::string_view nonce,
        std::string_view aad, const char* errCode);
    void write(const uint8_t* src, size_t count) override;
    void finish() override;

private:
    ByteWriter& downstream;
    const char* code;
    crypto::GcmStream gcm;
    std::vector<uint8_t> outBuf;
    bool finished = false;
};

}
