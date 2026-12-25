#pragma once

#include "Storage.h"
#include <chrono>
#include <functional>

namespace infinite::script {

using Playback = std::function<Value(const Value&, std::string_view)>;
Playback openPlayback();

class Api {
public:
    using Shared = std::function<Value(const std::string&, const Value&)>;
    Api(const std::filesystem::path& directory, const std::string& filename, Shared shared,
        std::function<void(std::string)> log);
    Value call(const Value& arguments);
    static const std::pair<const char*, const char*> sharedMethods[];
private:
    void save(Value next);
    Value codec(const Value& arguments);
    Value media(const Value& arguments);
    Playback playback;
    Files files;
    std::filesystem::path settingsPath;
    Value settings = Value::object();
    Shared shared;
    std::function<void(std::string)> log;
    std::string threadName = "Infinitecz-LocalJS";
    std::chrono::steady_clock::time_point window{};
    unsigned calls = 0;
};

}
