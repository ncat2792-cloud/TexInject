#include "ResourceStore.h"
#include "Archive.h"
#include "PackLibrary.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <fcntl.h>
#include <fstream>
#include <iterator>
#include <sys/file.h>
#include <thread>
#include <unistd.h>

namespace infinite::resource {
namespace {

std::string mainManifest() {
    return std::string(R"JSON({
  "format_version": 2,
  "header": {
    "name": "Infinitecz Custom Resources",
    "description": "Native directory resource source",
    "uuid": ")JSON") + mainPackUuid + R"JSON(",
    "version": [1,0,0],
    "min_engine_version": [1,18,0]
  },
  "modules": [{"type":"resources","uuid":")JSON" + mainPackModuleUuid + R"JSON(","version":[1,0,0]}]
})JSON";
}

class UpdateLock {
public:
    explicit UpdateLock(const std::filesystem::path& path) : descriptor(open(path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600)) {
        if (descriptor < 0) throw Error("resource_io", "无法打开资源更新锁");
        if (flock(descriptor, LOCK_EX | LOCK_NB) != 0) {
            close(descriptor);
            throw Error("resource_busy", "另一进程正在更新资源");
        }
    }
    ~UpdateLock() { close(descriptor); }
    UpdateLock(const UpdateLock&) = delete;
    UpdateLock& operator=(const UpdateLock&) = delete;
private:
    int descriptor;
};

void directory(const std::filesystem::path& path) {
    const auto status = std::filesystem::symlink_status(path);
    if (std::filesystem::exists(status) && !std::filesystem::is_directory(status)) throw Error("resource_path", "资源路径必须是实际目录 " + path.string());
    std::filesystem::create_directories(path);
}

std::string readText(const std::filesystem::path& path) {
    if (!std::filesystem::exists(path)) return {};
    std::ifstream input(path, std::ios::binary);
    input.exceptions(std::ios::badbit);
    if (!input) throw Error("resource_io", "无法读取资源版本");
    return {std::istreambuf_iterator<char>(input), {}};
}

void writeText(const std::filesystem::path& path, const std::string& text) {
    auto temporary = path;
    temporary += ".tmp";
    std::ofstream output;
    output.exceptions(std::ios::badbit | std::ios::failbit);
    output.open(temporary, std::ios::binary | std::ios::trunc);
    output.write(text.data(), text.size());
    output.close();
    std::filesystem::rename(temporary, path);
}

void copyMissing(const std::filesystem::path& source, const std::filesystem::path& destination,
    const std::function<void()>& checkpoint) {
    for (const auto& entry : std::filesystem::recursive_directory_iterator(source)) {
        checkpoint();
        auto status = entry.symlink_status();
        auto target = destination / entry.path().lexically_relative(source);
        if (std::filesystem::is_directory(status)) directory(target);
        else {
            if (!std::filesystem::is_regular_file(status)) throw Error("resource_path", "资源源包含符号链接或特殊文件");
            if (!std::filesystem::exists(target)) std::filesystem::copy_file(entry.path(), target);
        }
    }
}

bool populated(const std::filesystem::path& active) {
    if (!std::filesystem::is_directory(active)) return false;
    return std::any_of(std::filesystem::directory_iterator(active), std::filesystem::directory_iterator(), [](const auto& entry) {
        const auto name = entry.path().filename().string();
        return name != "manifest.json" && name != "pack_manifest.json" && !name.starts_with('.');
    });
}

}

ResourceStore::ResourceStore(std::filesystem::path data, std::filesystem::path cache, std::filesystem::path archiveDirectory)
    : data(std::move(data)), cache(std::move(cache)), active(this->data / "infinitecz_resources/active"),
      work(this->data / ".infinitecz-pack-update"), archiveDirectory(std::move(archiveDirectory)), state(object()) {
    setString(state.get(), "phase", "idle");
    setString(state.get(), "activePath", active.string());
}

Json ResourceStore::status() const {
    std::lock_guard lock(stateMutex);
    return Json(cJSON_Duplicate(state.get(), true), cJSON_Delete);
}

void ResourceStore::update(const std::string& phase, int64_t current, int64_t total) {
    std::lock_guard lock(stateMutex);
    cJSON_DeleteItemFromObjectCaseSensitive(state.get(), "phase");
    setString(state.get(), "phase", phase);
    cJSON_DeleteItemFromObjectCaseSensitive(state.get(), "current");
    cJSON_AddNumberToObject(state.get(), "current", current);
    cJSON_DeleteItemFromObjectCaseSensitive(state.get(), "total");
    cJSON_AddNumberToObject(state.get(), "total", total);
}

void ResourceStore::checkpoint() const {
    if (activeCancellation->load()) throw Error("resource_cancelled", "资源操作已取消");
}

Json ResourceStore::beginOperation() {
    std::lock_guard lock(stateMutex);
    auto result = object();
    const auto ticket = std::to_string(++nextTicket);
    tasks.emplace(ticket, std::make_shared<std::atomic<bool>>(false));
    setString(result.get(), "ticket", ticket);
    return result;
}

void ResourceStore::cancel(const std::string& ticket) {
    std::lock_guard lock(stateMutex);
    const auto task = tasks.find(ticket);
    if (task == tasks.end()) return;
    task->second->store(true);
    tasks.erase(task);
}

void ResourceStore::recover() {
    directory(cache);
    directory(active.parent_path());
    auto previous = work / "previous";
    if (std::filesystem::exists(std::filesystem::symlink_status(previous))) {
        directory(previous);
        if (!std::filesystem::exists(std::filesystem::symlink_status(active))) std::filesystem::rename(previous, active);
        else { directory(active); std::filesystem::remove_all(previous); }
    }
    std::filesystem::remove_all(work / "incoming");
    directory(active);
    auto migration = active.parent_path() / ".native-source-migration-complete";
    if (!std::filesystem::exists(migration)) {
        auto legacyRoot = data / "netease_client_packs";
        auto legacy = legacyRoot / "pack_eea6797995f72d296d5c6f280b77921c";
        if (std::filesystem::exists(std::filesystem::symlink_status(legacyRoot))) directory(legacyRoot);
        if (std::filesystem::exists(std::filesystem::symlink_status(legacy))) {
            directory(legacy);
            copyMissing(legacy, active, [&] { checkpoint(); });
            directory(data / "infinitecz_resource_backups");
            auto retirement = data / "infinitecz_resource_backups" / ("legacy-" + crypto::hex(crypto::random(8)));
            directory(retirement);
            std::filesystem::rename(legacy, retirement / legacy.filename());
        }
        writeText(migration, "");
    }
    writeText(active / "manifest.json", mainManifest());
    // If publication completed before the old cache version was updated, finish it here.
    auto version = readText(active / ".main-pack-version");
    if (!version.empty()) writeText(cache / "version666.txt", version);
}

void ResourceStore::updateDiskStatus() {
    const auto archive = cache / "1.zip.encrypted";
    const bool cached = std::filesystem::is_regular_file(archive);
    const auto size = cached ? std::filesystem::file_size(archive) : 0;
    auto version = readText(cache / "version666.txt");
    const auto ready = populated(active);
    std::lock_guard lock(stateMutex);
    for (const char* field : {"activeReady", "cacheExists", "cacheSizeBytes", "localVersion"}) cJSON_DeleteItemFromObjectCaseSensitive(state.get(), field);
    cJSON_AddBoolToObject(state.get(), "activeReady", ready);
    cJSON_AddBoolToObject(state.get(), "cacheExists", size > 0);
    cJSON_AddNumberToObject(state.get(), "cacheSizeBytes", size);
    setString(state.get(), "localVersion", version);
}

Json ResourceStore::execute(const std::string& ticket, const std::function<void()>& authorize,
    const std::function<void()>& task) {
    std::unique_lock operationLock(operation, std::try_to_lock);
    if (!operationLock.owns_lock()) {
        cancel(ticket);
        throw Error("resource_busy", "资源操作正在进行");
    }
    {
        std::lock_guard lock(stateMutex);
        if (ticket.empty()) activeCancellation = std::make_shared<std::atomic<bool>>(false);
        else {
            auto pending = tasks.find(ticket);
            if (pending == tasks.end()) throw Error("resource_cancelled", "资源操作已取消");
            activeCancellation = pending->second;
        }
        cJSON_DeleteItemFromObjectCaseSensitive(state.get(), "error");
        cJSON_DeleteItemFromObjectCaseSensitive(state.get(), "conflictFileNames");
    }
    const auto recordFailure = [&](const char* message) {
        update(activeCancellation->load() ? "cancelled" : "error");
        std::lock_guard lock(stateMutex);
        tasks.erase(ticket);
        setString(state.get(), "error", message);
    };
    try {
        checkpoint();
        authorize();
        update("preparing");
        directory(work);
        UpdateLock fileLock(work / "update.lock");
        recover();
        task();
        updateDiskStatus();
        update("ready");
    } catch (const Error& error) {
        recordFailure(error.what());
        throw;
    } catch (const std::filesystem::filesystem_error& error) {
        recordFailure(error.what());
        throw;
    } catch (const std::ios_base::failure& error) {
        recordFailure(error.what());
        throw;
    }
    {
        std::lock_guard lock(stateMutex);
        tasks.erase(ticket);
    }
    return status();
}

Json ResourceStore::refresh(const std::string& ticket) {
    return execute(ticket, [] {}, [] {});
}

Json ResourceStore::installEncryptedArchive(auth::Session& session,
    const std::function<auth::ResourceGrant()>& authorize, uint32_t capability,
    const std::string& version, const ArchiveWriter& writer, const std::string& ticket) {
    auth::ResourceGrant grant{};
    return execute(ticket, [&] { grant = authorize(); }, [&] {
        const std::filesystem::path temporary = cache / "1.zip.encrypted.part";
        struct TempFileGuard {
            const std::filesystem::path& path;
            bool armed = true;
            ~TempFileGuard() {
                if (!armed) return;
                std::error_code ignored;
                std::filesystem::remove(path, ignored);
            }
        } tempGuard{temporary};
        writer(temporary,
            [&](const std::string& phase, int64_t current, int64_t total) { update(phase, current, total); },
            [&] { checkpoint(); });
        session.publishResources(grant.session, [&] {
            std::lock_guard lock(stateMutex);
            checkpoint();
            std::filesystem::rename(temporary, cache / "1.zip.encrypted");
            tempGuard.armed = false;
        }, capability);
        deploy(grant, session, true, version, capability);
    });
}

Json ResourceStore::applyCache(auth::Session& session, const std::string& ticket) {
    auth::ResourceGrant grant{};
    return execute(ticket, [&] { grant = session.resources(); }, [&] {
        deploy(grant, session, false, "");
    });
}

Json ResourceStore::conflicts(auth::Session& session, const std::string& ticket) {
    auth::ResourceGrant grant{};
    return execute(ticket, [&] { grant = session.resources(); }, [&] {
        const std::filesystem::path archive = cache / "1.zip.encrypted";
        std::vector<std::string> conflicts;
        if (std::filesystem::is_regular_file(archive)) {
            const std::filesystem::path decoded = cache / "resource-archive.zip";
            struct FileGuard {
                std::filesystem::path path;
                ~FileGuard() {
                    std::error_code ignored;
                    std::filesystem::remove(path, ignored);
                }
            } cleanup{decoded};
            update("decoding");
            decodeArchive(archive, decoded, grant.key, [&] { checkpoint(); });
            conflicts = archiveConflictNames(decoded);
        }
        std::lock_guard lock(stateMutex);
        auto* names = cJSON_AddArrayToObject(state.get(), "conflictFileNames");
        for (const auto& name : conflicts) cJSON_AddItemToArray(names, cJSON_CreateString(name.c_str()));
    });
}

Json ResourceStore::listArchives(bool library) const {
    if (archiveDirectory.empty()) throw Error("resource_directory", "外部材质目录不可用");
    auto result = object();
    auto* files = cJSON_AddArrayToObject(result.get(), "files");
    if (!std::filesystem::exists(archiveDirectory)) return result;
    for (const auto& entry : std::filesystem::directory_iterator(archiveDirectory)) {
        if (!std::filesystem::is_regular_file(entry.symlink_status())) continue;
        auto extension = entry.path().extension().string();
        std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) { return std::tolower(c); });
        if (extension != ".zip" && extension != (library ? ".mcpack" : ".encrypted")) continue;
        auto* file = cJSON_CreateObject();
        setString(file, "name", entry.path().filename().string());
        cJSON_AddNumberToObject(file, "sizeBytes", entry.file_size());
        cJSON_AddItemToArray(files, file);
    }
    return result;
}

std::filesystem::path ResourceStore::archive(const std::string& name) const {
    if (archiveDirectory.empty()) throw Error("resource_directory", "外部材质目录不可用");
    if (name.empty() || name == "." || name == ".." || name.find_first_of("/\\") != std::string::npos) {
        throw Error("resource_path", "请选择材质目录中的文件");
    }
    const auto source = archiveDirectory / name;
    if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(source))) {
        throw Error("resource_path", "所选材质文件已不可用");
    }
    return source;
}

Json ResourceStore::loadArchive(auth::Session& session, const std::string& name, const std::string& ticket) {
    auth::ResourceGrant grant{};
    return execute(ticket, [&] { grant = session.resources(); }, [&] {
        const std::filesystem::path source = archive(name);
        const std::filesystem::path temporary = cache / "1.zip.encrypted.part";
        struct TempFileGuard {
            std::filesystem::path path;
            bool armed = true;
            ~TempFileGuard() {
                if (!armed) return;
                std::error_code ignored;
                std::filesystem::remove(path, ignored);
            }
        } tempGuard{temporary};
        std::ifstream input(source, std::ios::binary);
        input.exceptions(std::ios::badbit);
        if (!input) throw Error("resource_io", "无法打开所选材质文件");
        std::ofstream output;
        output.exceptions(std::ios::badbit | std::ios::failbit);
        output.open(temporary, std::ios::binary | std::ios::trunc);
        std::array<char, 128 * 1024> buffer{};
        int64_t current = 0;
        const uint64_t total = std::filesystem::file_size(source);
        while (input) {
            checkpoint();
            input.read(buffer.data(), buffer.size());
            const std::streamsize size = input.gcount();
            output.write(buffer.data(), size);
            current += size;
            update("copying", current, total);
        }
        output.close();
        session.publishResources(grant.session, [&] {
            std::lock_guard lock(stateMutex);
            checkpoint();
            std::filesystem::rename(temporary, cache / "1.zip.encrypted");
            tempGuard.armed = false;
        });
        deploy(grant, session, true, "");
    });
}

void ResourceStore::deploy(const auth::ResourceGrant& grant, auth::Session& session, bool replace,
    const std::string& version, uint32_t capability) {
    const std::filesystem::path incoming = work / "incoming";
    const std::filesystem::path previous = work / "previous";
    const std::filesystem::path decoded = cache / "resource-archive.zip";
    struct StagingGuard {
        std::filesystem::path incomingPath;
        std::filesystem::path decodedPath;
        bool armed = true;
        ~StagingGuard() {
            if (!armed) return;
            std::error_code ignored;
            std::filesystem::remove_all(incomingPath, ignored);
            std::filesystem::remove(decodedPath, ignored);
        }
    } staging{incoming, decoded};
    update("decoding");
    decodeArchive(cache / "1.zip.encrypted", decoded, grant.key, [&] { checkpoint(); });
    directory(incoming);
    if (!replace) copyMissing(active, incoming, [&] { checkpoint(); });
    update("extracting");
    const std::vector<std::string> conflicts = extractArchive(decoded, incoming, [&](size_t current, size_t total) {
        checkpoint();
        update("extracting", current, total);
    });
    writeText(incoming / "manifest.json", mainManifest());
    const std::string installedVersion = version.empty() ? readText(cache / "version666.txt") : version;
    if (!installedVersion.empty()) writeText(incoming / ".main-pack-version", installedVersion);
    else std::filesystem::remove(incoming / ".main-pack-version");
    session.publishResources(grant.session, [&] {
        std::lock_guard lock(stateMutex);
        checkpoint();
        std::filesystem::rename(active, previous);
        struct RollbackGuard {
            const std::filesystem::path& from;
            const std::filesystem::path& to;
            bool armed = true;
            ~RollbackGuard() {
                if (!armed) return;
                std::error_code ignored;
                std::filesystem::rename(from, to, ignored);
            }
        } rollback{previous, active};
        std::filesystem::rename(incoming, active);
        rollback.armed = false;
    }, capability);
    staging.armed = false;
    if (!version.empty()) writeText(cache / "version666.txt", version);
    std::filesystem::remove_all(previous);
    std::filesystem::remove(decoded);
    std::lock_guard lock(stateMutex);
    cJSON* names = cJSON_AddArrayToObject(state.get(), "conflictFileNames");
    for (const std::string& name : conflicts) cJSON_AddItemToArray(names, cJSON_CreateString(name.c_str()));
}

}
