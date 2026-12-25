#include "Crypto.h"
#include "core/Json.h"

#include <algorithm>
#include <cassert>
#include <climits>
#include <cstdlib>
#include <memory>
#include <openssl/crypto.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>

namespace infinite::crypto {
namespace {

void require(bool success) {
    if (!success) throw Error("crypto_failed", "密码学操作失败");
}

const unsigned char* bytes(std::string_view value) {
    return reinterpret_cast<const unsigned char*>(value.data());
}

unsigned char* bytes(std::string& value) {
    return reinterpret_cast<unsigned char*>(value.data());
}

}

std::recursive_mutex& opensslLock() {
    static std::recursive_mutex mutex;
    return mutex;
}

Cbc::Cbc() {
    std::lock_guard<std::recursive_mutex> guard(opensslLock());
    context = EVP_CIPHER_CTX_new();
}

Cbc::~Cbc() {
    std::lock_guard<std::recursive_mutex> guard(opensslLock());
    EVP_CIPHER_CTX_free(context);
}

bool Cbc::start(std::string_view key, std::string_view iv, bool encrypt) {
    assert(iv.size() == aesBlockSize);
    std::lock_guard<std::recursive_mutex> guard(opensslLock());
    const EVP_CIPHER* algorithm;
    switch (key.size()) {
        case 16: algorithm = EVP_aes_128_cbc(); break;
        case 24: algorithm = EVP_aes_192_cbc(); break;
        case 32: algorithm = EVP_aes_256_cbc(); break;
        default: std::abort();
    }
    return context && EVP_CipherInit_ex(context, algorithm, nullptr,
        bytes(key), bytes(iv), encrypt) == 1;
}

bool Cbc::update(std::string_view input, char* output, int& written) {
    assert(input.size() <= INT_MAX);
    std::lock_guard<std::recursive_mutex> guard(opensslLock());
    return EVP_CipherUpdate(context, reinterpret_cast<unsigned char*>(output), &written,
        bytes(input), static_cast<int>(input.size())) == 1;
}

bool Cbc::finish(char* output, int& written) {
    std::lock_guard<std::recursive_mutex> guard(opensslLock());
    return EVP_CipherFinal_ex(context, reinterpret_cast<unsigned char*>(output), &written) == 1;
}

void erase(std::string& value) {
    OPENSSL_cleanse(value.data(), value.size());
    value.clear();
}

bool constantTimeEqual(std::string_view left, std::string_view right) {
    if (left.size() != right.size()) return false;
    return left.empty() || CRYPTO_memcmp(left.data(), right.data(), left.size()) == 0;
}

std::string random(size_t size) {
    require(size <= static_cast<size_t>(INT_MAX));
    std::lock_guard<std::recursive_mutex> guard(opensslLock());
    std::string result(size, '\0');
    require(RAND_bytes(bytes(result), static_cast<int>(size)) == 1);
    return result;
}

std::string hex(std::string_view value) {
    constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(value.size() * 2);
    for (unsigned char c : value) {
        result.push_back(digits[c >> 4]);
        result.push_back(digits[c & 15]);
    }
    return result;
}

namespace {
const EVP_MD& digestMethod(Digest algorithm) {
    switch (algorithm) {
        case Digest::Md5: return *EVP_md5();
        case Digest::Sha1: return *EVP_sha1();
        case Digest::Sha256: return *EVP_sha256();
        case Digest::Sha384: return *EVP_sha384();
        case Digest::Sha512: return *EVP_sha512();
    }
    std::abort();
}
}

DigestStream::DigestStream() {
    std::lock_guard<std::recursive_mutex> guard(opensslLock());
    context = EVP_MD_CTX_new();
}

DigestStream::~DigestStream() {
    std::lock_guard<std::recursive_mutex> guard(opensslLock());
    EVP_MD_CTX_free(context);
}

bool DigestStream::start(Digest algorithm) {
    std::lock_guard<std::recursive_mutex> guard(opensslLock());
    return context && EVP_DigestInit_ex(context, &digestMethod(algorithm), nullptr) == 1;
}

bool DigestStream::update(std::string_view input) {
    std::lock_guard<std::recursive_mutex> guard(opensslLock());
    return EVP_DigestUpdate(context, input.data(), input.size()) == 1;
}

bool DigestStream::finish(std::string& output) {
    std::lock_guard<std::recursive_mutex> guard(opensslLock());
    output.resize(EVP_MAX_MD_SIZE);
    unsigned int size = 0;
    if (EVP_DigestFinal_ex(context, bytes(output), &size) != 1) return false;
    output.resize(size);
    return true;
}

std::string digest(Digest algorithm, std::string_view value) {
    std::lock_guard<std::recursive_mutex> guard(opensslLock());
    const EVP_MD* method = &digestMethod(algorithm);
    std::string result(EVP_MAX_MD_SIZE, '\0');
    unsigned int size = 0;
    require(EVP_Digest(value.data(), value.size(), bytes(result), &size, method, nullptr) == 1);
    result.resize(size);
    return result;
}

std::string sha256(std::string_view value) {
    return digest(Digest::Sha256, value);
}

std::string hmac(std::string_view key, std::string_view value) {
    require(key.size() <= static_cast<size_t>(INT_MAX));
    std::lock_guard<std::recursive_mutex> guard(opensslLock());
    std::string result(32, '\0');
    unsigned int size = 0;
    require(HMAC(EVP_sha256(), key.data(), static_cast<int>(key.size()), bytes(value), value.size(),
        bytes(result), &size) && size == 32);
    return result;
}

std::string base64(std::string_view value) {
    constexpr size_t maxInput = (static_cast<size_t>(INT_MAX) - 1) / 4 * 3;
    require(value.size() <= maxInput);
    std::string result((value.size() + 2) / 3 * 4 + 1, '\0');
    int size = EVP_EncodeBlock(bytes(result), bytes(value), static_cast<int>(value.size()));
    require(size >= 0);
    result.resize(size);
    return result;
}

std::string decode64(std::string_view encoded, bool url) {
    constexpr size_t maxEncoded = static_cast<size_t>(INT_MAX) - 4;
    if (encoded.empty() || encoded.size() > maxEncoded) throw Error("invalid_encoding", "Base64 编码无效");
    std::string input(encoded);
    Wipe inputWipe(input);
    const auto alphabet = url ? "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_" :
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/=";
    if (input.find_first_not_of(alphabet) != std::string::npos ||
        (url ? input.size() % 4 == 1 : input.size() % 4 != 0)) {
        throw Error("invalid_encoding", "Base64 编码无效");
    }
    if (url) {
        std::replace(input.begin(), input.end(), '-', '+');
        std::replace(input.begin(), input.end(), '_', '/');
        input.append((4 - input.size() % 4) % 4, '=');
    }
    std::string result(input.size() / 4 * 3, '\0');
    Wipe resultWipe(result);
    int size = EVP_DecodeBlock(bytes(result), bytes(input), static_cast<int>(input.size()));
    if (size < 0) throw Error("invalid_encoding", "Base64 解码失败");
    if (input.back() == '=') --size;
    if (input[input.size() - 2] == '=') --size;
    if (size < 0) throw Error("invalid_encoding", "Base64 填充无效");
    result.resize(size);
    std::string canonical = base64(result);
    Wipe canonicalWipe(canonical);
    if (url) {
        canonical.erase(canonical.find_last_not_of('=') + 1);
        std::replace(canonical.begin(), canonical.end(), '+', '-');
        std::replace(canonical.begin(), canonical.end(), '/', '_');
    }
    if (canonical != encoded) throw Error("invalid_encoding", "Base64 编码非规范");
    std::string output;
    output.swap(result);
    return output;
}

std::string encryptGcm(std::string_view key, std::string_view nonce, std::string_view plain, std::string_view aad) {
    [[maybe_unused]] constexpr size_t nonceSize = 12;
    constexpr size_t tagSize = 16;
    assert(key.size() == 32 && nonce.size() == nonceSize);
    if (plain.size() > INT_MAX || aad.size() > INT_MAX)
        throw Error("invalid_ciphertext", "GCM input exceeds its byte limit");
    std::lock_guard<std::recursive_mutex> guard(opensslLock());
    std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)> context(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
    std::string result(plain.size() + tagSize, '\0');
    int size = 0;
    require(context && EVP_EncryptInit_ex(context.get(), EVP_aes_256_gcm(), nullptr, bytes(key), bytes(nonce)) == 1 &&
        EVP_EncryptUpdate(context.get(), nullptr, &size, bytes(aad), static_cast<int>(aad.size())) == 1 &&
        EVP_EncryptUpdate(context.get(), bytes(result), &size, bytes(plain), static_cast<int>(plain.size())) == 1);
    int tail = 0;
    require(EVP_EncryptFinal_ex(context.get(), bytes(result) + size, &tail) == 1);
    const size_t ciphertextSize = static_cast<size_t>(size + tail);
    require(ciphertextSize == plain.size() &&
        EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_GCM_GET_TAG, tagSize, result.data() + ciphertextSize) == 1);
    return result;
}

std::string decryptGcm(std::string_view key, std::string_view nonce, std::string_view packed, std::string_view aad) {
    [[maybe_unused]] constexpr size_t nonceSize = 12;
    constexpr size_t tagSize = 16;
    assert(key.size() == 32 && nonce.size() == nonceSize);
    if (packed.size() < tagSize || packed.size() - tagSize > INT_MAX || aad.size() > INT_MAX)
        throw Error("invalid_ciphertext", "GCM ciphertext length is invalid");
    const size_t ciphertextSize = packed.size() - tagSize;
    std::lock_guard<std::recursive_mutex> guard(opensslLock());
    std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)> context(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
    std::string result(ciphertextSize + tagSize, '\0');
    Wipe wipe(result);
    int size = 0;
    require(context && EVP_DecryptInit_ex(context.get(), EVP_aes_256_gcm(), nullptr, bytes(key), bytes(nonce)) == 1 &&
        EVP_DecryptUpdate(context.get(), nullptr, &size, bytes(aad), static_cast<int>(aad.size())) == 1 &&
        EVP_DecryptUpdate(context.get(), bytes(result), &size, bytes(packed), static_cast<int>(ciphertextSize)) == 1 &&
        EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_GCM_SET_TAG, tagSize,
            const_cast<char*>(packed.data() + ciphertextSize)) == 1);
    int tail = 0;
    if (EVP_DecryptFinal_ex(context.get(), bytes(result) + size, &tail) != 1)
        throw Error("invalid_ciphertext", "加密响应认证失败");
    result.resize(static_cast<size_t>(size + tail));
    return std::string(result);
}

GcmStream::GcmStream() = default;

GcmStream::~GcmStream() {
    if (!context) return;
    std::lock_guard<std::recursive_mutex> guard(opensslLock());
    EVP_CIPHER_CTX_free(context);
}

bool GcmStream::start(std::string_view key, std::string_view nonce, std::string_view aad, bool encrypt) {
    constexpr size_t nonceSize = 12;
    if (key.size() != 32 || nonce.size() != nonceSize || aad.size() > INT_MAX) return false;
    std::lock_guard<std::recursive_mutex> guard(opensslLock());
    if (context) EVP_CIPHER_CTX_free(context);
    context = EVP_CIPHER_CTX_new();
    encrypting = encrypt;
    if (!context) return false;
    const int initOk = encrypt
        ? EVP_EncryptInit_ex(context, EVP_aes_256_gcm(), nullptr, bytes(key), bytes(nonce))
        : EVP_DecryptInit_ex(context, EVP_aes_256_gcm(), nullptr, bytes(key), bytes(nonce));
    if (initOk != 1) return false;
    int ignored = 0;
    if (!aad.empty()) {
        const int aadOk = encrypt
            ? EVP_EncryptUpdate(context, nullptr, &ignored, bytes(aad), static_cast<int>(aad.size()))
            : EVP_DecryptUpdate(context, nullptr, &ignored, bytes(aad), static_cast<int>(aad.size()));
        if (aadOk != 1) return false;
    }
    return true;
}

bool GcmStream::update(const uint8_t* input, size_t length, uint8_t* output, int& written) {
    if (!context || length > static_cast<size_t>(INT_MAX)) return false;
    std::lock_guard<std::recursive_mutex> guard(opensslLock());
    written = 0;
    if (length == 0) return true;
    const int ok = encrypting
        ? EVP_EncryptUpdate(context, output, &written, input, static_cast<int>(length))
        : EVP_DecryptUpdate(context, output, &written, input, static_cast<int>(length));
    return ok == 1;
}

bool GcmStream::finishEncrypt(uint8_t* output, int& written, std::span<uint8_t, 16> tag) {
    if (!context || !encrypting) return false;
    std::lock_guard<std::recursive_mutex> guard(opensslLock());
    written = 0;
    return EVP_EncryptFinal_ex(context, output, &written) == 1 &&
        EVP_CIPHER_CTX_ctrl(context, EVP_CTRL_GCM_GET_TAG, 16, tag.data()) == 1;
}

bool GcmStream::finishDecrypt(std::span<const uint8_t, 16> tag, uint8_t* output, int& written) {
    if (!context || encrypting) return false;
    std::lock_guard<std::recursive_mutex> guard(opensslLock());
    written = 0;
    return EVP_CIPHER_CTX_ctrl(context, EVP_CTRL_GCM_SET_TAG, 16, const_cast<uint8_t*>(tag.data())) == 1 &&
        EVP_DecryptFinal_ex(context, output, &written) == 1;
}

}
