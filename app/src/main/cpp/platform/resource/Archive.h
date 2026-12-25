#pragma once

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace infinite::resource {

void decodeEditionArchive(const std::filesystem::path& source, const std::filesystem::path& destination,
    const std::string& key, const std::function<void()>& checkpoint);
void decodeArchive(const std::filesystem::path& source, const std::filesystem::path& destination,
    const std::string& key, const std::function<void()>& checkpoint);
std::vector<std::string> extractArchive(const std::filesystem::path& source,
    const std::filesystem::path& destination, const std::function<void(size_t, size_t)>& progress);
std::vector<std::string> archiveConflictNames(const std::filesystem::path& source);
void extractLibraryArchive(const std::filesystem::path& source, const std::filesystem::path& destination,
    const std::function<void()>& checkpoint);
std::string fileMd5(const std::filesystem::path& file);

}
