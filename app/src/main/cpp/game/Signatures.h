#pragma once

#include "Image.h"
#include <exception>
#include <map>
#include <mutex>
#include <string>

namespace infinite::game {

class Signatures {
public:
    explicit Signatures(Image image);
    void prepare();
    uintptr_t resolve(const std::string& name);
    const Image& image() const { return loaded; }
private:
    Image loaded;
    std::mutex operation;
    std::map<std::string, uintptr_t> resolved;
    std::map<std::string, std::exception_ptr> unavailable;
};

}
