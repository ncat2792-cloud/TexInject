#include "ProjectionPrinter.h"
#include <algorithm>
#include <cmath>

namespace infinite {
namespace {

bool contains(std::string_view text, std::string_view sub) {
    return text.find(sub) != std::string_view::npos;
}

} // namespace

bool ProjectionPrinter::isPlaceable(std::string_view canonicalName) {
    if (canonicalName.empty()) return false;
    constexpr std::array<std::string_view, 21> kUnplaceable{
        "air", "cave_air", "void_air", "structure_void", "light_block",
        "water", "flowing_water", "lava", "flowing_lava", "fire", "soul_fire",
        "bedrock", "barrier", "command_block", "chain_command_block", "repeating_command_block",
        "structure_block", "jigsaw", "portal", "end_portal", "end_gateway"
    };
    if (std::ranges::find(kUnplaceable, canonicalName) != kUnplaceable.end()) return false;
    return !contains(canonicalName, "spawner") && !contains(canonicalName, "piston_arm") &&
        !contains(canonicalName, "moving_block") && !contains(canonicalName, "bubble_column");
}

bool ProjectionPrinter::isUnsafeSupport(std::string_view canonicalName) {
    if (canonicalName.empty()) return true;
    constexpr std::array<std::string_view, 40> kUnsafe{
        "air", "cave_air", "void_air", "structure_void", "light_block",
        "water", "flowing_water", "lava", "flowing_lava", "fire", "soul_fire",
        "short_grass", "tallgrass", "tall_grass", "fern", "large_fern", "deadbush", "dead_bush",
        "snow_layer", "vine", "seagrass", "kelp", "chest", "trapped_chest", "ender_chest",
        "barrel", "furnace", "blast_furnace", "smoker", "crafting_table", "enchanting_table",
        "brewing_stand", "hopper", "dispenser", "dropper", "beacon", "lectern", "loom",
        "cartography_table", "grindstone"
    };
    if (std::ranges::find(kUnsafe, canonicalName) != kUnsafe.end()) return true;
    return contains(canonicalName, "shulker_box") || contains(canonicalName, "anvil") ||
        contains(canonicalName, "smithing_table") || contains(canonicalName, "stonecutter") ||
        contains(canonicalName, "door") || contains(canonicalName, "trapdoor") ||
        contains(canonicalName, "fence_gate") || contains(canonicalName, "button") ||
        contains(canonicalName, "lever") || contains(canonicalName, "repeater") ||
        contains(canonicalName, "comparator") || contains(canonicalName, "sign") ||
        contains(canonicalName, "bed") || contains(canonicalName, "bell") ||
        contains(canonicalName, "jukebox") || contains(canonicalName, "note_block") ||
        contains(canonicalName, "flower") || contains(canonicalName, "sapling") ||
        contains(canonicalName, "torch") || contains(canonicalName, "rail");
}

bool ProjectionPrinter::intersectsPlayerAabb(const std::array<int32_t, 3>& blockPos,
    const std::array<double, 3>& playerFeet) {
    constexpr double halfWidth = 0.31;
    constexpr double playerHeight = 1.82;
    const double minX = playerFeet[0] - halfWidth;
    const double maxX = playerFeet[0] + halfWidth;
    const double minY = playerFeet[1];
    const double maxY = playerFeet[1] + playerHeight;
    const double minZ = playerFeet[2] - halfWidth;
    const double maxZ = playerFeet[2] + halfWidth;

    const double bx0 = static_cast<double>(blockPos[0]);
    const double by0 = static_cast<double>(blockPos[1]);
    const double bz0 = static_cast<double>(blockPos[2]);
    return (bx0 < maxX && bx0 + 1.0 > minX) &&
           (by0 < maxY && by0 + 1.0 > minY) &&
           (bz0 < maxZ && bz0 + 1.0 > minZ);
}

std::optional<ProjectionPrinter::SupportPlacement> ProjectionPrinter::chooseSupport(
    const std::array<int32_t, 3>& target,
    const std::array<double, 3>& eyePos,
    const std::function<bool(const std::array<int32_t, 3>&)>& validSupport) {
    struct Candidate {
        std::array<int32_t, 3> delta;
        uint8_t face;
        std::array<float, 3> click;
    };
    // Prefer placing onto the top of a lower block first, then horizontal neighbors, then ceiling.
    constexpr std::array<Candidate, 6> kCandidates{{
        {{0, -1, 0}, 1, {0.5f, 1.0f, 0.5f}},
        {{-1, 0, 0}, 5, {1.0f, 0.5f, 0.5f}},
        {{1, 0, 0}, 4, {0.0f, 0.5f, 0.5f}},
        {{0, 0, -1}, 3, {0.5f, 0.5f, 1.0f}},
        {{0, 0, 1}, 2, {0.5f, 0.5f, 0.0f}},
        {{0, 1, 0}, 0, {0.5f, 0.0f, 0.5f}},
    }};

    const double maxReachSq = maximumReach * maximumReach;
    for (const Candidate& cand : kCandidates) {
        const std::array<int32_t, 3> support{
            target[0] + cand.delta[0],
            target[1] + cand.delta[1],
            target[2] + cand.delta[2]
        };
        const double cx = static_cast<double>(support[0]) + cand.click[0] - eyePos[0];
        const double cy = static_cast<double>(support[1]) + cand.click[1] - eyePos[1];
        const double cz = static_cast<double>(support[2]) + cand.click[2] - eyePos[2];
        if (cx * cx + cy * cy + cz * cz > maxReachSq) continue;
        if (!validSupport(support)) continue;
        return SupportPlacement{support, cand.face, cand.click};
    }
    return std::nullopt;
}

const char* ProjectionPrinter::stateName(State state) {
    switch (state) {
    case State::Off: return "off";
    case State::Idle: return "idle";
    case State::Running: return "running";
    case State::WaitingMaterial: return "waiting_material";
    case State::WaitingSupport: return "waiting_support";
    case State::Complete: return "complete";
    case State::Error: return "error";
    }
    return "off";
}

std::chrono::milliseconds ProjectionPrinter::stepInterval(int rate) {
    const int clamped = std::clamp(rate, minimumRate, maximumRate);
    return std::chrono::milliseconds(std::max(50, 1000 / clamped));
}

}
