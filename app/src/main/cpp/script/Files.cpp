#include "Storage.h"
#include "platform/crypto/Crypto.h"
#include <algorithm>
#include <charconv>
#include <sys/stat.h>
#include <fcntl.h>
#include <vector>
#include <cctype>

namespace infinite::script {
namespace fs = std::filesystem;
namespace {
constexpr size_t fileLimit = 48 * 1024, entryLimit = 256, storageLimit = 2 * 1024 * 1024;
constexpr const char* pendingName = ".infinitecz-fs-write";

std::string arg(const Value& args, int index) { return argument(args, index); }
int number(const Value& args, int index) { return args[index].integer(); }
bool flag(const Value& args, int index) {
    const auto value = number(args, index);
    if (value != 0 && value != 1) throw Error("script_argument", "文件标志必须为 0 或 1");
    return value;
}
int64_t decimal(const std::string& text) {
    int64_t result;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), result);
    if (error != std::errc{} || end != text.data() + text.size()) throw Error("script_argument", "整数格式无效");
    return result;
}
int64_t nanos(const fs::path& path) {
    struct stat info{};
    if (::stat(path.c_str(), &info) != 0) throw Error("script_file", "无法读取修改时间");
    return static_cast<int64_t>(info.st_mtim.tv_sec) * 1000000000LL + info.st_mtim.tv_nsec;
}
void setNanos(const fs::path& path, int64_t time) {
    auto seconds = time / 1000000000LL;
    auto remainder = time % 1000000000LL;
    if (remainder < 0) { --seconds; remainder += 1000000000LL; }
    timespec times[2]{{0, UTIME_OMIT}, {static_cast<time_t>(seconds), static_cast<long>(remainder)}};
    if (::utimensat(AT_FDCWD, path.c_str(), times, AT_SYMLINK_NOFOLLOW) != 0) throw Error("script_file", "无法更新修改时间");
}
bool within(const fs::path& path, const fs::path& parent) {
    const auto relative = path.lexically_relative(parent);
    return !relative.empty() && *relative.begin() != "..";
}
bool reservedName(std::string name) {
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return std::toupper(c); });
    const auto base = name.substr(0, name.find('.'));
    return base == "CON" || base == "PRN" || base == "AUX" || base == "NUL" ||
        (base.size() == 4 && (base.starts_with("COM") || base.starts_with("LPT")) && base[3] >= '1' && base[3] <= '9') ||
        name.starts_with(".INFINITECZ-FS-WRITE");
}
}

const std::pair<const char*, const char*> Files::methods[] = {
    {"scriptFsAbsolute", "s"}, {"scriptFsCanonical", "si"}, {"scriptFsRelative", "ss"},
    {"scriptFsCurrent", ""}, {"scriptFsSetCurrent", "s"}, {"scriptFsTemp", ""},
    {"scriptFsStatus", "s"}, {"scriptFsEquivalent", "ss"}, {"scriptFsSize", "s"}, {"scriptFsEmpty", "s"},
    {"scriptFsTime", "s"}, {"scriptFsSetTime", "ss"}, {"scriptFsSpace", "s"}, {"scriptFsList", "si"},
    {"scriptFsRead", "si"}, {"scriptFsWrite", "ssi"}, {"scriptFsMkdir", "ssi"}, {"scriptFsRemove", "si"},
    {"scriptFsRename", "ss"}, {"scriptFsResize", "ss"}, {"scriptFsCopy", "ssii"}, {nullptr, nullptr}
};

Files::Files(fs::path directory) : root(fs::absolute(std::move(directory)).lexically_normal()), current(root) {
    // This is the private installed/.data/name directory, exclusively owned by one worker.
    createDirectoryTree(root);
    for (const auto& entry : fs::recursive_directory_iterator(root))
        if (entry.path().filename().string().starts_with(pendingName)) fs::remove(entry.path());
}

std::pair<std::string, std::string> Files::readMedia(const std::string& input) const {
    const fs::path path = resolve(input);
    return {path.filename().string(), readFile(path, fileLimit)};
}

std::string Files::virtualPath(const fs::path& path) const {
    const auto relative = path.lexically_relative(root).generic_string();
    return relative == "." ? "/script" : "/script/" + relative;
}

fs::path Files::resolve(const std::string& input) const {
    if (input.empty() || input.size() > 1024 || input.find('\0') != std::string::npos) throw Error("script_path", "脚本路径无效");
    std::string relative = input;
    auto result = current;
    if (relative.front() == '/') {
        if (relative != "/script" && !relative.starts_with("/script/")) throw Error("script_path", "路径超出脚本数据目录");
        relative.erase(0, 7);
        result = root;
    }
    for (size_t start = 0; start <= relative.size();) {
        const auto end = relative.find('/', start);
        const auto part = relative.substr(start, end == std::string::npos ? end : end - start);
        if (part == "..") {
            if (result == root) throw Error("script_path", "路径超出脚本数据目录");
            result = result.parent_path();
        } else if (!part.empty() && part != ".") {
            if (part.size() > 255 || part.find_first_of("\\:*?\"<>|") != std::string::npos ||
                part.back() == '.' || part.back() == ' ' || reservedName(part) ||
                std::any_of(part.begin(), part.end(), [](unsigned char c) { return c < 32 || c == 127; }))
                throw Error("script_path", "脚本文件名无效");
            result /= part;
        }
        if (end == std::string::npos) break;
        start = end + 1;
    }
    const auto suffix = result.lexically_relative(root);
    if (std::distance(suffix.begin(), suffix.end()) > 16 || virtualPath(result).size() > 1024)
        throw Error("script_path", "脚本路径超出限制");
    auto cursor = root;
    for (const auto& part : suffix) {
        cursor /= part;
        const auto status = fs::symlink_status(cursor);
        if (status.type() == fs::file_type::not_found) break;
        if (!(fs::is_directory(status) || fs::is_regular_file(status)) ||
            (fs::is_regular_file(status) && fs::hard_link_count(cursor) != 1))
            throw Error("script_path", "脚本数据包含链接或特殊文件");
        if (fs::is_regular_file(status) && cursor != result) break;
    }
    return result;
}

Files::Usage Files::usage() const {
    Usage result;
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
        if (entry.path().filename().string().starts_with(pendingName)) continue;
        resolve(virtualPath(entry.path()));
        ++result.entries;
        if (entry.is_regular_file()) result.bytes += entry.file_size();
        if (result.entries > entryLimit || result.bytes > storageLimit) throw Error("script_quota", "脚本存储超出限制");
    }
    return result;
}

void Files::reserve(size_t entries, int64_t bytes) const {
    if (!entries && bytes <= 0) return;
    const auto stored = usage();
    if (stored.entries + entries > entryLimit || static_cast<int64_t>(stored.bytes) + bytes > static_cast<int64_t>(storageLimit))
        throw Error("script_quota", "脚本存储超出限制");
}

void Files::writable(const fs::path& path) const {
    if (path == root || !fs::is_directory(path.parent_path())) throw Error("script_path", "父目录不存在或目标是数据根目录");
}

void Files::write(const fs::path& path, std::string_view bytes) {
    writable(path);
    const auto exists = fs::exists(path);
    if (exists && !fs::is_regular_file(path)) throw Error("script_file", "目标不是普通文件");
    if (bytes.size() > fileLimit) throw Error("script_quota", "脚本文件超过 48 KiB");
    reserve(exists ? 0 : 1, static_cast<int64_t>(bytes.size()) - (exists ? static_cast<int64_t>(fs::file_size(path)) : 0));
    publishFile(path, bytes);
}

Value Files::status(const fs::path& path) const {
    const auto info = fs::status(path);
    auto result = Value::object();
    result.set("type", fs::is_regular_file(info) ? 1 : fs::is_directory(info) ? 2 : -1);
    result.set("permissions", fs::exists(info) ? static_cast<unsigned>(info.permissions()) & 07777 : 0xffff);
    return result;
}

bool Files::copy(const fs::path& from, const fs::path& to, int flags, bool fileOnly) {
    const auto allowed = fileOnly ? 7 : 7 | 8 | 64;
    const auto existing = flags & 7;
    if ((flags & ~allowed) || (existing && (existing & (existing - 1)))) throw Error("script_argument", "复制选项无效");
    const bool directory = fs::is_directory(from);
    if (fileOnly && directory) throw Error("script_file", "源不是普通文件");
    auto target = !fileOnly && !directory && fs::is_directory(to) ? to / from.filename() : to;
    if (from == target || (directory && (within(target, from) || within(from, target)))) throw Error("script_path", "复制路径重叠");
    writable(target);
    if (!directory && (flags & 64)) return false;
    if (directory && !(flags & 8) && flags) {
        if (fs::is_regular_file(target)) throw Error("script_file", "目标不是目录");
        return false;
    }
    struct Copy { fs::path source, target; };
    std::vector<Copy> files;
    std::vector<Copy> directories;
    auto collect = [&](const fs::path& source, const fs::path& destination) {
        resolve(virtualPath(source));
        resolve(virtualPath(destination));
        if (fs::is_directory(source)) {
            if (fs::exists(destination) && !fs::is_directory(destination)) throw Error("script_file", "目标类型冲突");
            if (!fs::exists(destination)) directories.push_back({source, destination});
        } else if (!(flags & 64)) {
            if (fs::file_size(source) > fileLimit) throw Error("script_quota", "源文件超过 48 KiB");
            if (fs::exists(destination)) {
                if (!fs::is_regular_file(destination)) throw Error("script_file", "目标类型冲突");
                if ((flags & 1) || ((flags & 4) && nanos(source) <= nanos(destination))) return;
                if (!existing) throw Error("script_file", "目标已存在");
            }
            files.push_back({source, destination});
        }
    };
    collect(from, target);
    if (directory) {
        if (flags & 8) {
            for (const auto& entry : fs::recursive_directory_iterator(from)) collect(entry.path(), target / entry.path().lexically_relative(from));
        } else {
            for (const auto& entry : fs::directory_iterator(from)) if (entry.is_regular_file()) collect(entry.path(), target / entry.path().filename());
        }
    }
    size_t added = directories.size();
    int64_t bytes = 0;
    for (const auto& entry : files) {
        const auto exists = fs::exists(entry.target);
        added += !exists;
        bytes += std::max<int64_t>(0, static_cast<int64_t>(fs::file_size(entry.source)) -
            (exists ? static_cast<int64_t>(fs::file_size(entry.target)) : 0));
    }
    reserve(added, bytes);
    for (const auto& entry : directories) {
        const auto mode = static_cast<unsigned>(fs::status(entry.source).permissions()) & 0777;
        if (::mkdir(entry.target.c_str(), mode) != 0) throw Error("script_file", "无法创建目录");
    }
    for (const auto& entry : files) {
        publishFile(entry.target, readFile(entry.source, fileLimit), nanos(entry.source));
    }
    return !files.empty() || !directories.empty();
}

Value Files::call(const std::string& name, const Value& args) {
    const auto operation = name.substr(8);
    if (operation == "Current") return virtualPath(current);
    if (operation == "Temp") {
        auto path = resolve("/script/.tmp");
        if (!fs::exists(path)) { reserve(1, 0); fs::create_directory(path); }
        return virtualPath(path);
    }
    const auto path = resolve(arg(args, 1));
    if (operation == "Absolute") return virtualPath(path);
    if (operation == "Canonical") {
        if (!flag(args, 2) && !fs::exists(path)) throw Error("script_file", "路径不存在");
        return virtualPath(path);
    }
    if (operation == "Relative") {
        const auto base = arg(args, 2).empty() ? current : resolve(arg(args, 2));
        return path.lexically_relative(base).generic_string();
    }
    if (operation == "Status") return status(path);
    if (operation == "Equivalent") {
        const auto second = resolve(arg(args, 2));
        if (!fs::exists(path) && !fs::exists(second)) throw Error("script_file", "路径不存在");
        return fs::exists(path) && fs::exists(second) && fs::equivalent(path, second);
    }
    if (operation == "Mkdir") {
        const bool recursive = flag(args, 3);
        if (fs::exists(path)) {
            if (!fs::is_directory(path)) throw Error("script_file", "目标已存在");
            return false;
        }
        size_t needed = 1;
        auto parent = path.parent_path();
        if (recursive) for (; !fs::exists(parent); parent = parent.parent_path()) ++needed;
        if (!fs::is_directory(parent)) throw Error("script_path", "父目录不存在");
        reserve(needed, 0);
        const auto attributes = arg(args, 2);
        if (recursive) return fs::create_directories(path);
        if (attributes.empty()) return fs::create_directory(path);
        const auto reference = resolve(attributes);
        if (!fs::is_directory(reference)) throw Error("script_file", "属性源不是目录");
        const auto mode = static_cast<unsigned>(fs::status(reference).permissions()) & 0777;
        if (::mkdir(path.c_str(), mode) != 0) throw Error("script_file", "无法创建目录");
        return true;
    }
    if (operation == "Write") {
        const auto bytes = unhex(arg(args, 2));
        const auto previous = flag(args, 3) && fs::exists(path) ? readFile(path, fileLimit) : std::string{};
        write(path, previous + bytes);
        return nullptr;
    }
    if (operation == "Remove") {
        if (within(current, path)) throw Error("script_path", "不能删除当前脚本目录");
        if (!fs::exists(path)) return 0;
        writable(path);
        const bool recursive = flag(args, 2);
        // Match filesystem semantics for absent paths, including missing parents.
        const auto removed = recursive ? fs::remove_all(path) : static_cast<uintmax_t>(fs::remove(path));
        return removed;
    }
    if (operation == "Copy") return copy(path, resolve(arg(args, 2)), number(args, 3), flag(args, 4));
    if (!fs::exists(path)) throw Error("script_file", "路径不存在");
    if (operation == "SetCurrent") {
        if (!fs::is_directory(path)) throw Error("script_file", "目标不是目录");
        current = path;
    } else if (operation == "Size") return std::to_string(fs::file_size(path));
    else if (operation == "Empty") return fs::is_empty(path);
    else if (operation == "Time") return std::to_string(nanos(path));
    else if (operation == "SetTime") setNanos(path, decimal(arg(args, 2)));
    else if (operation == "Space") {
        auto result = Value::object();
        result.set("capacity", std::to_string(storageLimit));
        result.set("free", std::to_string(storageLimit - usage().bytes));
        result.set("available", result.at("free"));
        return result;
    } else if (operation == "Read") {
        const auto bytes = readFile(path, fileLimit);
        const auto output = flag(args, 2) ? crypto::hex(bytes) : bytes;
        return output;
    } else if (operation == "Resize") {
        const auto size = decimal(arg(args, 2));
        if (size < 0 || size > static_cast<int64_t>(fileLimit)) throw Error("script_quota", "文件大小超出限制");
        auto bytes = readFile(path, fileLimit);
        bytes.resize(static_cast<size_t>(size));
        write(path, bytes);
    } else if (operation == "Rename") {
        const auto target = resolve(arg(args, 2));
        writable(path); writable(target);
        if (target == path) return nullptr;
        if (within(target, path) || within(path, target) || within(current, target))
            throw Error("script_path", "移动路径重叠");
        if (fs::exists(target) && fs::is_directory(path) != fs::is_directory(target))
            throw Error("script_file", "目标类型冲突");
        if (fs::is_directory(path)) {
            for (const auto& entry : fs::recursive_directory_iterator(path))
                resolve(virtualPath(target / entry.path().lexically_relative(path)));
        }
        fs::rename(path, target);
        if (within(current, path))
            current = target / current.lexically_relative(path);
    } else if (operation == "List") {
        const auto options = number(args, 2);
        if (options != 0 && options != 2) throw Error("script_argument", "列表选项无效");
        std::vector<fs::path> paths;
        const auto directoryOptions = options == 2 ? fs::directory_options::skip_permission_denied : fs::directory_options::none;
        for (const auto& entry : fs::directory_iterator(path, directoryOptions)) paths.push_back(entry.path());
        if (paths.size() > entryLimit) throw Error("script_quota", "目录条目超出限制");
        std::sort(paths.begin(), paths.end());
        auto result = Value::array();
        for (const auto& entry : paths) {
            if (entry.filename().string().starts_with(pendingName)) continue;
            resolve(virtualPath(entry));
            auto item = status(entry);
            item.set("path", virtualPath(entry));
            item.set("name", entry.filename().string());
            item.set("size", std::to_string(fs::is_regular_file(entry) ? fs::file_size(entry) : 0));
            item.set("time", nanos(entry) / 1000000);
            result.push_back(std::move(item));
        }
        return result;
    } else throw Error("script_api", "未知文件操作");
    return nullptr;
}

}
