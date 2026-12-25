#include "Infinity.h"
#include "Brotli.h"
#include "core/Json.h"
#include "infinite_rust_storage.h"
#include "platform/crypto/Crypto.h"

#include <algorithm>
#include <array>

namespace infinite::formats {
namespace {
using Bytes = std::span<const uint8_t>;
constexpr std::array<uint8_t, 8> cryptoMagic{'I', 'N', 'F', 'C', 'R', 'Y', 'P', 'T'};
constexpr std::array<uint8_t, 8> compressionMagic{'I', 'N', 'F', 'C', 'O', 'M', 'P', 0};
constexpr size_t cryptoHeaderSize = 64, compressionHeaderSize = 32;
constexpr size_t nonceSize = 12;
constexpr const char* errorCode = "infinity_file";

std::string_view text(Bytes bytes) {
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}


bool starts(Bytes source, Bytes prefix) {
    return source.size() >= prefix.size() && std::equal(prefix.begin(), prefix.end(), source.begin());
}
}

const std::string& infinityFormatKey() {
    static const std::string key = [] {
        constexpr std::array<uint8_t, 32> mask{
            0xd4, 0xf9, 0x67, 0x09, 0xf9, 0x7e, 0xf4, 0x68, 0x0e, 0x57, 0x59, 0xf6, 0xb4, 0x3f, 0x54, 0x2d,
            0x1e, 0x28, 0xaf, 0x8d, 0xd4, 0xde, 0xe4, 0x7e, 0x85, 0x95, 0x84, 0x10, 0x71, 0xf7, 0xe1, 0xe2};
        constexpr std::array<uint8_t, 32> masked{
            0x87, 0x75, 0x3a, 0xde, 0xee, 0xeb, 0x61, 0x71, 0xac, 0x94, 0xc2, 0x0d, 0x5a, 0xab, 0xae, 0x8d,
            0x72, 0x40, 0x63, 0x20, 0xd3, 0x69, 0x3f, 0xca, 0xd7, 0x22, 0x08, 0xa9, 0xf9, 0x86, 0x62, 0xb9};
        std::string value(mask.size(), '\0');
        for (size_t index = 0; index < mask.size(); ++index)
            value[index] = static_cast<char>(mask[index] ^ masked[index]);
        return value;
    }();
    return key;
}

IBuild readInfinity(Bytes source) {
    std::string plaintext;
    crypto::Wipe wipe(plaintext);
    if (starts(source, cryptoMagic)) {
        uint64_t payloadLength = 0;
        std::array<uint8_t, nonceSize> nonce{};
        IrError err{};
        if (!ir_infinity_parse_crypto_header(source.data(), source.size(), &payloadLength, nonce.data(), &err))
            throw Error(err.code, err.message);
        plaintext = crypto::decryptGcm(infinityFormatKey(), text(nonce),
            text(source.subspan(cryptoHeaderSize)), text(source.first(cryptoHeaderSize)));
        source = {reinterpret_cast<const uint8_t*>(plaintext.data()), plaintext.size()};
    }
    if (!starts(source, compressionMagic)) return readIBuild(source);
    uint64_t decodedLength = 0;
    IrError err{};
    if (!ir_infinity_parse_comp_header(source.data(), source.size(), &decodedLength, &err))
        throw Error(err.code, err.message);
    const std::vector<uint8_t> decoded = decodeBrotli(source.subspan(compressionHeaderSize), decodedLength, errorCode);
    if (decoded.size() != decodedLength) throw Error(errorCode, "Infinity decoded length differs from its header");
    return readIBuild(decoded);
}

std::vector<uint8_t> writeInfinity(const IBuild& document) {
    const std::vector<uint8_t> plain = writeIBuild(document);
    const std::vector<uint8_t> compressed = encodeBrotli(plain, errorCode);
    std::vector<uint8_t> packed(compressionHeaderSize);
    IrError err{};
    if (!ir_infinity_build_comp_header(plain.size(), packed.data(), &err))
        throw Error(err.code, err.message);
    packed.insert(packed.end(), compressed.begin(), compressed.end());

    std::vector<uint8_t> output(cryptoHeaderSize);
    const std::string nonce = crypto::random(nonceSize);
    if (!ir_infinity_build_crypto_header(
            packed.size(), reinterpret_cast<const uint8_t*>(nonce.data()), output.data(), &err))
        throw Error(err.code, err.message);
    const std::string sealed = crypto::encryptGcm(infinityFormatKey(), nonce, text(packed), text(output));
    output.insert(output.end(), sealed.begin(), sealed.end());
    return output;
}

}
