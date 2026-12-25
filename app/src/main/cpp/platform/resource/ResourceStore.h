#pragma once

#include "core/Json.h"
#include "platform/auth/Session.h"
#include <atomic>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <string>

namespace infinite::resource {

class ResourceStore {
public:
    using ArchiveProgress = std::function<void(const std::string& phase, int64_t current, int64_t total)>;
    using ArchiveWriter = std::function<void(const std::filesystem::path& temporaryPart,
        const ArchiveProgress& progress, const std::function<void()>& checkpoint)>;

    ResourceStore(std::filesystem::path data, std::filesystem::path cache, std::filesystem::path archiveDirectory = {});
    Json status() const;
    Json beginOperation();
    Json refresh(const std::string& ticket = {});
    Json installEncryptedArchive(auth::Session& session, const std::function<auth::ResourceGrant()>& authorize,
        uint32_t capability, const std::string& version, const ArchiveWriter& writer,
        const std::string& ticket = {});
    Json applyCache(auth::Session& session, const std::string& ticket = {});
    Json conflicts(auth::Session& session, const std::string& ticket);
    Json listArchives(bool library = false) const;
    std::filesystem::path archive(const std::string& name) const;
    Json loadArchive(auth::Session& session, const std::string& name, const std::string& ticket = {});
    void cancel(const std::string& ticket);

private:
    Json execute(const std::string& ticket, const std::function<void()>& authorize,
        const std::function<void()>& work);
    void recover();
    void deploy(const auth::ResourceGrant& grant, auth::Session& session, bool replace,
        const std::string& version, uint32_t capability = 0);
    void checkpoint() const;
    void update(const std::string& phase, int64_t current = 0, int64_t total = -1);
    void updateDiskStatus();

    std::filesystem::path data;
    std::filesystem::path cache;
    std::filesystem::path active;
    std::filesystem::path work;
    std::filesystem::path archiveDirectory;
    std::mutex operation;
    mutable std::mutex stateMutex;
    Json state;
    uint64_t nextTicket = 0;
    std::map<std::string, std::shared_ptr<std::atomic<bool>>> tasks;
    std::shared_ptr<std::atomic<bool>> activeCancellation;
};

}
