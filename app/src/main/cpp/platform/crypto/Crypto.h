#pragma once

#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <openssl/evp.h>

namespace infinite::crypto {

// Prebuilt Android libcrypto.a uses threads_none.o; serialize all stateful OpenSSL calls.
std::recursive_mutex& opensslLock();

void erase(std::string& value);
bool constantTimeEqual(std::string_view left, std::string_view right);

class Wipe {
public:
    explicit Wipe(std::string& value) : value(value) {}
    ~Wipe() { erase(value); }
    Wipe(const Wipe&) = delete;
    Wipe& operator=(const Wipe&) = delete;
private:
    std::string& value;
};

std::string random(size_t size);
std::string hex(std::string_view bytes);
enum class Digest { Md5, Sha1, Sha256, Sha384, Sha512 };
std::string digest(Digest algorithm, std::string_view bytes);

class DigestStream {
public:
    DigestStream();
    ~DigestStream();
    DigestStream(const DigestStream&) = delete;
    DigestStream& operator=(const DigestStream&) = delete;
    bool start(Digest algorithm);
    bool update(std::string_view input);
    bool finish(std::string& output);
private:
    EVP_MD_CTX* context = nullptr;
};
std::string sha256(std::string_view bytes);

constexpr size_t aesBlockSize = 16;

class Cbc {
public:
    Cbc();
    ~Cbc();
    Cbc(const Cbc&) = delete;
    Cbc& operator=(const Cbc&) = delete;
    bool start(std::string_view key, std::string_view iv, bool encrypt);
    bool update(std::string_view input, char* output, int& written);
    bool finish(char* output, int& written);
private:
    EVP_CIPHER_CTX* context = nullptr;
};
std::string hmac(std::string_view key, std::string_view bytes);
std::string base64(std::string_view bytes);
std::string decode64(std::string_view encoded, bool url = false);
// Raw GCM output is ciphertext followed by its 16-byte authentication tag.
std::string encryptGcm(std::string_view key, std::string_view nonce, std::string_view plain, std::string_view aad);
std::string decryptGcm(std::string_view key, std::string_view nonce, std::string_view packed, std::string_view aad);

class GcmStream {
public:
    GcmStream();
    ~GcmStream();
    GcmStream(const GcmStream&) = delete;
    GcmStream& operator=(const GcmStream&) = delete;
    bool start(std::string_view key, std::string_view nonce, std::string_view aad, bool encrypt);
    bool update(const uint8_t* input, size_t length, uint8_t* output, int& written);
    bool finishEncrypt(uint8_t* output, int& written, std::span<uint8_t, 16> tag);
    bool finishDecrypt(std::span<const uint8_t, 16> tag, uint8_t* output, int& written);
private:
    EVP_CIPHER_CTX* context = nullptr;
    bool encrypting = false;
};

}
