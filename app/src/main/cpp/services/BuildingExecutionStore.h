#pragma once

#include "BuildingCommands.h"
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace infinite {

struct BuildingUndoRecord {
    std::string worldId;
    std::vector<std::string> commands;
};

class BuildingUndoStore {
public:
    explicit BuildingUndoStore(std::filesystem::path path) : path(std::move(path)) {}
    std::optional<BuildingUndoRecord> load() const;
    void save(const BuildingUndoRecord& record) const;
    void remove() const;
private:
    std::filesystem::path path;
};

class BuildingExecutionStore {
public:
    explicit BuildingExecutionStore(std::filesystem::path path) : path(std::move(path)) {}

    std::optional<BuildingCommands::Checkpoint> load() const;
    void save(const BuildingCommands::Checkpoint& checkpoint) const;
    void remove() const;

private:
    std::filesystem::path path;
};

}
