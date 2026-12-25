#pragma once

#include <string>

namespace infinite::net {

inline std::string rewriteUniFixUrl(std::string url) {
    size_t position = 0;
    while ((position = url.find(".com", position)) != std::string::npos) {
        url.replace(position, 4, ".dev");
        position += 4;
    }
    return url;
}

}
