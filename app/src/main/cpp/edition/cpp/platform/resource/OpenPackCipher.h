#pragma once

#include <array>
#include <functional>
#include <istream>
#include <ostream>
#include <string_view>

namespace infinite::resource {

class OpenPackCipher {
public:
    explicit OpenPackCipher(std::string_view hexadecimalKey);
    ~OpenPackCipher();
    OpenPackCipher(const OpenPackCipher&) = delete;
    OpenPackCipher& operator=(const OpenPackCipher&) = delete;

    static bool matchesHeader(std::string_view prefix);
    void decryptStream(std::istream& input, std::ostream& output,
        const std::function<void()>& checkpoint = {}) const;

private:
    std::array<unsigned char, 16> key;
};

}
