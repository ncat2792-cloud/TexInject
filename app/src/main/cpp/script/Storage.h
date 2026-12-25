#pragma once

#include "Value.h"
#include <filesystem>
#include <optional>

namespace infinite::script {

std::string readFile(const std::filesystem::path& path, size_t limit);
void publishFile(const std::filesystem::path& path, std::string_view bytes,
    std::optional<int64_t> modified = std::nullopt);
std::string unhex(const std::string& input, size_t limit = 48 * 1024);
std::string truncateText(std::string_view text, size_t characters);
void createDirectoryTree(const std::filesystem::path& directory);

class Files {
public:
    explicit Files(std::filesystem::path root);
    Value call(const std::string& name, const Value& arguments);
    std::pair<std::string, std::string> readMedia(const std::string& path) const;
    static const std::pair<const char*, const char*> methods[];
private:
    struct Usage { size_t entries = 0; uintmax_t bytes = 0; };
    std::filesystem::path resolve(const std::string& path) const;
    std::string virtualPath(const std::filesystem::path& path) const;
    Usage usage() const;
    void reserve(size_t entries, int64_t bytes) const;
    void write(const std::filesystem::path& path, std::string_view bytes);
    void writable(const std::filesystem::path& path) const;
    Value status(const std::filesystem::path& path) const;
    bool copy(const std::filesystem::path& from, const std::filesystem::path& to, int flags, bool fileOnly);
    std::filesystem::path root, current;
};

}
