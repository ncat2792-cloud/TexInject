#include "platform/resource/OpenPackCipher.h"
#include "core/Json.h"
#include "platform/crypto/Crypto.h"
#include "platform/resource/Archive.h"

#include <array>
#include <cstdint>
#include <fstream>
#include <openssl/crypto.h>
#include <vector>

namespace infinite::resource {
namespace {

constexpr std::string_view kOpenMagic = "ITOPEN01";
constexpr size_t kIvSize = crypto::aesBlockSize;
constexpr size_t kHeaderSize = kOpenMagic.size() + kIvSize;
constexpr size_t kBufferSize = 65536;

int hexNibble(char value) {
    if (value >= '0' && value <= '9') return value - '0';
    if (value >= 'a' && value <= 'f') return value - 'a' + 10;
    if (value >= 'A' && value <= 'F') return value - 'A' + 10;
    throw Error("resource_key", "资源密钥包含无效十六进制字符");
}

bool readExact(std::istream& input, uint8_t* target, size_t size) {
    if (size == 0) return true;
    input.read(reinterpret_cast<char*>(target), static_cast<std::streamsize>(size));
    return input.gcount() == static_cast<std::streamsize>(size);
}

void writeAll(std::ostream& output, const char* data, int size) {
    if (size <= 0) return;
    output.write(data, size);
    if (!output) throw Error("resource_io", "写入解密资源失败");
}

void decodeOpenStream(std::istream& input, std::ostream& output, const std::array<unsigned char, 16>& key,
    const std::function<void()>& checkpoint) {
    std::array<uint8_t, kHeaderSize> header{};
    if (!readExact(input, header.data(), header.size()) ||
        !OpenPackCipher::matchesHeader({reinterpret_cast<const char*>(header.data()), kOpenMagic.size()})) {
        throw Error("resource_cipher", "加密资源头无效或损坏");
    }

    const std::string_view keyView{reinterpret_cast<const char*>(key.data()), key.size()};
    const std::string_view ivView{reinterpret_cast<const char*>(header.data() + kOpenMagic.size()), kIvSize};
    crypto::Cbc cbc;
    if (!cbc.start(keyView, ivView, false)) {
        throw Error("resource_cipher", "AES-128 解密初始化失败");
    }

    std::vector<char> cipherBuffer(kBufferSize);
    std::vector<char> plainBuffer(kBufferSize + crypto::aesBlockSize);
    struct BufferCleaner {
        std::vector<char>& cipher;
        std::vector<char>& plain;
        ~BufferCleaner() {
            if (!cipher.empty()) OPENSSL_cleanse(cipher.data(), cipher.size());
            if (!plain.empty()) OPENSSL_cleanse(plain.data(), plain.size());
        }
    } cleaner{cipherBuffer, plainBuffer};

    size_t totalCipherBytes = 0;
    while (true) {
        if (checkpoint) checkpoint();
        input.read(cipherBuffer.data(), static_cast<std::streamsize>(cipherBuffer.size()));
        const std::streamsize got = input.gcount();
        if (got <= 0) break;
        totalCipherBytes += static_cast<size_t>(got);
        int written = 0;
        if (!cbc.update({cipherBuffer.data(), static_cast<size_t>(got)}, plainBuffer.data(), written)) {
            throw Error("resource_cipher", "AES-128 解密数据块失败");
        }
        writeAll(output, plainBuffer.data(), written);
    }

    if (input.bad()) throw Error("resource_io", "读取加密资源发生 I/O 错误");
    if (totalCipherBytes == 0 || totalCipherBytes % crypto::aesBlockSize != 0) {
        throw Error("resource_cipher", "加密资源密文长度无效");
    }

    std::array<char, crypto::aesBlockSize> finalBlock{};
    int finalWritten = 0;
    if (!cbc.finish(finalBlock.data(), finalWritten)) {
        OPENSSL_cleanse(finalBlock.data(), finalBlock.size());
        throw Error("resource_cipher", "加密资源校验未通过或密钥不匹配");
    }
    writeAll(output, finalBlock.data(), finalWritten);
    OPENSSL_cleanse(finalBlock.data(), finalBlock.size());

    output.flush();
    if (!output) throw Error("resource_io", "刷新解密资源失败");
}

}

OpenPackCipher::OpenPackCipher(std::string_view hexadecimalKey) {
    if (hexadecimalKey.size() != 32) {
        throw Error("resource_key", "资源密钥必须为 32 位十六进制字符串");
    }
    for (size_t index = 0; index < key.size(); ++index) {
        key[index] = static_cast<unsigned char>(
            (hexNibble(hexadecimalKey[index * 2]) << 4) | hexNibble(hexadecimalKey[index * 2 + 1]));
    }
}

OpenPackCipher::~OpenPackCipher() { OPENSSL_cleanse(key.data(), key.size()); }

bool OpenPackCipher::matchesHeader(std::string_view prefix) { return prefix.starts_with(kOpenMagic); }

void OpenPackCipher::decryptStream(std::istream& input, std::ostream& output,
    const std::function<void()>& checkpoint) const {
    decodeOpenStream(input, output, key, checkpoint);
}

void decodeEditionArchive(const std::filesystem::path& source, const std::filesystem::path& destination,
    const std::string& rawKey, const std::function<void()>& checkpoint) {
    if (rawKey.empty()) throw Error("resource_key", "资源密钥尚未就绪");
    std::ifstream input(source, std::ios::binary);
    if (!input) throw Error("resource_io", "无法打开加密归档");
    input.exceptions(std::ios::badbit);
    std::ofstream output(destination, std::ios::binary | std::ios::trunc);
    output.exceptions(std::ios::badbit | std::ios::failbit);
    const OpenPackCipher cipher(rawKey);
    cipher.decryptStream(input, output, checkpoint);
    output.close();
}

}
