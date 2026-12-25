#pragma once

#include "HookManager.h"
#include "Image.h"
#include "platform/auth/Session.h"
#include <filesystem>
#include <string>

namespace infinite::game {

class ResourceRead {
public:
    static void install(const Image& image, HookManager& hooks, auth::Session& session);
    static bool readFile(const std::filesystem::path& filePath, auth::Session& session, std::string& output);
};

}
