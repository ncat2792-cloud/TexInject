#include "Storage.h"
#include "platform/crypto/Crypto.h"
#include <fcntl.h>
#include <unistd.h>
#include <fstream>
#include <vector>
#include <sys/stat.h>

namespace infinite::script {

void createDirectoryTree(const std::filesystem::path& directory) {
    auto cursor = directory.root_path();
    for (const auto& component : directory.relative_path()) {
        cursor /= component;
        std::error_code error;
        std::filesystem::create_directory(cursor, error);
        if (error && error != std::errc::file_exists) throw std::filesystem::filesystem_error("create script directory", cursor, error);
        if (!std::filesystem::is_directory(std::filesystem::symlink_status(cursor)))
            throw Error("script_path", "脚本目录被重定向");
    }
}

std::string readFile(const std::filesystem::path& path, size_t limit) {
    std::ifstream input(path, std::ios::binary);
    if (!input) throw Error("script_file", "无法打开文件 " + path.filename().string());
    std::string result;
    char buffer[8192];
    while (input.read(buffer, sizeof(buffer)) || input.gcount()) {
        if (result.size() + static_cast<size_t>(input.gcount()) > limit) throw Error("script_quota", "文件大小超出限制");
        result.append(buffer, static_cast<size_t>(input.gcount()));
    }
    if (!input.eof()) throw Error("script_file", "无法读取文件");
    return result;
}

void publishFile(const std::filesystem::path& path, std::string_view bytes, std::optional<int64_t> modified) {
    auto pattern = (path.parent_path() / ".infinitecz-fs-write-XXXXXX").string();
    std::vector<char> name(pattern.begin(), pattern.end());
    name.push_back('\0');
    const auto fd = ::mkostemp(name.data(), O_CLOEXEC);
    if (fd < 0) throw Error("script_file", "无法创建写入文件");
    const std::string temporary(name.data());
    struct Pending {
        int fd;
        const std::string& path;
        ~Pending() { if (fd >= 0) ::close(fd); ::unlink(path.c_str()); }
    } pending{fd, temporary};
    while (!bytes.empty()) {
        const auto count = ::write(fd, bytes.data(), bytes.size());
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) throw Error("script_file", "文件写入失败");
        bytes.remove_prefix(static_cast<size_t>(count));
    }
    if (modified) {
        auto seconds = *modified / 1000000000LL;
        auto remainder = *modified % 1000000000LL;
        if (remainder < 0) { --seconds; remainder += 1000000000LL; }
        timespec times[2]{{0, UTIME_OMIT}, {static_cast<time_t>(seconds), static_cast<long>(remainder)}};
        if (::futimens(fd, times) != 0) throw Error("script_file", "无法更新修改时间");
    }
    if (::fsync(fd) != 0) throw Error("script_file", "文件保存失败");
    const auto closed = ::close(fd);
    pending.fd = -1;
    if (closed != 0 || ::rename(temporary.c_str(), path.c_str()) != 0) throw Error("script_file", "文件发布失败");
}

std::string unhex(const std::string& input, size_t limit) {
    if (input.size() % 2 || input.size() / 2 > limit) throw Error("script_argument", "十六进制数据大小无效");
    auto digit = [](char value) {
        if (value >= '0' && value <= '9') return value - '0';
        if (value >= 'a' && value <= 'f') return value - 'a' + 10;
        if (value >= 'A' && value <= 'F') return value - 'A' + 10;
        throw Error("script_argument", "十六进制数据无效");
    };
    std::string output(input.size() / 2, '\0');
    for (size_t i = 0; i < output.size(); ++i) output[i] = static_cast<char>((digit(input[i * 2]) << 4) | digit(input[i * 2 + 1]));
    return output;
}

std::string truncateText(std::string_view text, size_t characters) {
    size_t end = 0, length = 0;
    while (end < text.size()) {
        const auto byte = static_cast<unsigned char>(text[end]);
        length += byte >= 0xf0 ? 2 : 1;
        if (length > characters) break;
        end += byte < 0x80 ? 1 : byte < 0xe0 ? 2 : byte < 0xf0 ? 3 : 4;
    }
    return std::string(text.substr(0, end));
}

}
