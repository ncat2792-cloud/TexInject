#include "game/ResourceRead.h"
#include "core/Json.h"
#include "platform/resource/OpenPackCipher.h"

#include <android/log.h>
#include <array>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <fcntl.h>
#include <fstream>
#include <memory>
#include <sstream>
#include <streambuf>
#include <sys/syscall.h>
#include <unistd.h>

namespace infinite::game {
namespace {

std::shared_ptr<resource::OpenPackCipher> localCipher;
void* origFopen = nullptr;
void* origOpen = nullptr;
void* origOpen2 = nullptr;

bool isManagedPackPath(const char* path) {
    if (!path) return false;
    const std::string_view value(path);
    return value.find("/infinitecz_resources/") != value.npos ||
        value.find("/netease_client_packs/") != value.npos ||
        value.find("/resource_packs/") != value.npos ||
        value.find("/packcache/") != value.npos;
}

class FdReader : public std::streambuf {
public:
    explicit FdReader(int fd) : fd(fd) {}
protected:
    int_type underflow() override {
        ssize_t got = 0;
        do { got = pread(fd, chunk.data(), chunk.size(), cursor); } while (got < 0 && errno == EINTR);
        if (got < 0) throw Error("pack_io", "读取本地加密包失败");
        if (got == 0) return traits_type::eof();
        cursor += got;
        setg(chunk.data(), chunk.data(), chunk.data() + got);
        return traits_type::to_int_type(*gptr());
    }
private:
    int fd;
    off_t cursor = 0;
    std::array<char, 65536> chunk;
};

class FdWriter : public std::streambuf {
public:
    explicit FdWriter(int fd) : fd(fd) {}
protected:
    std::streamsize xsputn(const char* data, std::streamsize length) override {
        std::streamsize done = 0;
        while (done < length) {
            const ssize_t n = write(fd, data + done, static_cast<size_t>(length - done));
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) throw Error("pack_io", "写入内存解密包失败");
            done += n;
        }
        return done;
    }
    int_type overflow(int_type ch) override {
        if (traits_type::eq_int_type(ch, traits_type::eof())) return traits_type::not_eof(ch);
        const char byte = traits_type::to_char_type(ch);
        xsputn(&byte, 1);
        return ch;
    }
private:
    int fd;
};

bool hasOpenPackMagic(int fd, const char* path) {
    if (fd < 0 || !isManagedPackPath(path)) return false;
    std::array<char, 16> header{};
    ssize_t got = 0;
    do { got = pread(fd, header.data(), header.size(), 0); } while (got < 0 && errno == EINTR);
    return got > 0 && resource::OpenPackCipher::matchesHeader({header.data(), static_cast<size_t>(got)});
}

int decodeToMemfd(int sourceFd, bool cloexec) {
    int memfd = -1;
    try {
        memfd = static_cast<int>(syscall(SYS_memfd_create, "itopen-pack", cloexec ? 1U : 0U));
        if (memfd < 0) throw Error("pack_io", "创建内存文件描述符失败");
        FdReader reader(sourceFd);
        FdWriter writer(memfd);
        std::istream input(&reader);
        input.exceptions(std::ios::badbit);
        std::ostream output(&writer);
        output.exceptions(std::ios::badbit | std::ios::failbit);
        localCipher->decryptStream(input, output);
        output.flush();
        if (lseek(memfd, 0, SEEK_SET) < 0) throw Error("pack_io", "重置内存文件偏移失败");
        return memfd;
    } catch (const std::exception& error) {
        if (memfd >= 0) close(memfd);
        __android_log_print(ANDROID_LOG_ERROR, "InfiniteOpen", "ITOPEN01 decode error: %s", error.what());
        errno = EIO;
        return -1;
    }
}

FILE* openPackFile(const char* path, const char* mode) {
    FILE* file = reinterpret_cast<FILE*(*)(const char*, const char*)>(origFopen)(path, mode);
    if (!file || mode[0] != 'r' || std::string_view(mode).find('+') != std::string_view::npos) return file;
    const int fd = fileno(file);
    if (!hasOpenPackMagic(fd, path)) return file;
    const int decoded = decodeToMemfd(fd, std::string_view(mode).find('e') != std::string_view::npos);
    fclose(file);
    if (decoded < 0) return nullptr;
    FILE* handle = fdopen(decoded, mode);
    if (!handle) close(decoded);
    return handle;
}

bool isReadOnlyOpen(int flags) {
    return (flags & O_ACCMODE) == O_RDONLY && !(flags & (O_DIRECTORY | O_PATH | O_CREAT | O_TRUNC | O_APPEND));
}

int interceptFd(int fd, const char* path, int flags) {
    if (!isReadOnlyOpen(flags) || !hasOpenPackMagic(fd, path)) return fd;
    const int decoded = decodeToMemfd(fd, (flags & O_CLOEXEC) != 0);
    close(fd);
    return decoded;
}

int openPackFd(const char* path, int flags, ...) {
    const bool hasMode = (flags & O_CREAT) != 0 || (flags & O_TMPFILE) == O_TMPFILE;
    mode_t mode = 0;
    if (hasMode) {
        va_list args;
        va_start(args, flags);
        mode = static_cast<mode_t>(va_arg(args, int));
        va_end(args);
    }
    const auto original = reinterpret_cast<int(*)(const char*, int, ...)>(origOpen);
    const int fd = hasMode ? original(path, flags, mode) : original(path, flags);
    return interceptFd(fd, path, flags);
}

int openPackFd2(const char* path, int flags) {
    const int fd = reinterpret_cast<int(*)(const char*, int)>(origOpen2)(path, flags);
    return interceptFd(fd, path, flags);
}

}

void ResourceRead::install(const Image& image, HookManager& hooks, auth::Session& session) {
    const auth::ResourceGrant grant = session.resources();
    localCipher = std::make_shared<resource::OpenPackCipher>(grant.key);
    const auto imports = image.imports();
    struct Entry { const char* name; void* fn; void** orig; };
    const Entry entries[] = {
        {"fopen", reinterpret_cast<void*>(openPackFile), &origFopen},
        {"open", reinterpret_cast<void*>(openPackFd), &origOpen},
        {"__open_2", reinterpret_cast<void*>(openPackFd2), &origOpen2},
    };
    size_t installed = 0;
    for (const Entry& entry : entries) {
        for (const auto& imported : imports) {
            if (imported.name != entry.name) continue;
            hooks.replaceImport(imported.slot, entry.fn, entry.orig);
            ++installed;
        }
    }
    if (!installed) throw Error("resource_import", "游戏缺少资源读取导入");
}

bool ResourceRead::readFile(const std::filesystem::path& filePath, auth::Session& session, std::string& output) {
    std::ifstream input(filePath, std::ios::binary);
    if (!input.is_open()) return false;
    std::array<char, 16> prefix{};
    input.read(prefix.data(), static_cast<std::streamsize>(prefix.size()));
    const std::streamsize got = input.gcount();
    input.clear();
    input.seekg(0, std::ios::beg);
    if (got > 0 && resource::OpenPackCipher::matchesHeader({prefix.data(), static_cast<size_t>(got)})) {
        const auth::ResourceGrant grant = session.resources();
        const resource::OpenPackCipher cipher(grant.key);
        std::ostringstream decoded(std::ios::binary);
        cipher.decryptStream(input, decoded);
        output = decoded.str();
        return true;
    }
    std::ostringstream raw(std::ios::binary);
    raw << input.rdbuf();
    if (input.bad()) return false;
    output = raw.str();
    return true;
}

}
