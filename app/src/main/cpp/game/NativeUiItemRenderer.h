#pragma once

#include "HookManager.h"
#include "Signatures.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace infinite::game {

// Renders real Minecraft ItemStack models (including 3D blocks and enchantment glint)
// inside the post-stock UI screen pass behind transparent Android overlay apertures.
class NativeUiItemRenderer {
public:
    struct Item;
    using Icon = std::shared_ptr<const Item>;
    static constexpr size_t shulkerSlots = 27;
    static constexpr size_t pagerChestSlots = 54;
    static constexpr size_t pagerPlayerSlots = 36;
    static constexpr size_t pagerTotalSlots = pagerChestSlots + pagerPlayerSlots;

    struct Rect {
        float x = 0, y = 0, width = 0, height = 0;
        bool operator==(const Rect&) const = default;
    };
    struct ShulkerGrid {
        float x = 0, y = 0, stepX = 0, stepY = 0, width = 0, height = 0, opacity = 1.f;
        bool operator==(const ShulkerGrid&) const = default;
    };
    using PagerSlots = std::array<Icon, pagerTotalSlots>;
    using PagerBounds = std::array<Rect, pagerTotalSlots>;
    using PagerMask = std::array<uint32_t, 3>;

    void install(Signatures& signatures, HookManager& hooks);
    bool ready() const { return installed.load(std::memory_order_acquire); }
    void collectOnTick();
    void setBackdropColor(uint32_t argb);

    // Game-thread capture helpers (borrow native ItemStack/CompoundTag only within the call).
    uint64_t captureShulker(const void* outerStack, const std::string& fingerprint,
        const std::vector<std::pair<int, int>>& slotListIndices);
    uint32_t presentShulker(uint64_t revision, const ShulkerGrid& grid);
    void hideShulker();

    Icon cloneStack(const void* stack) const;
    void updatePagerPage(uint64_t session, int page, const std::vector<Icon>& chestIcons,
        const std::vector<Icon>& backpackIcons);
    PagerMask presentPager(uint64_t session, int page, const PagerBounds& bounds);
    void hidePager();

    void invalidate();
    void drawScreen(void* view, void* ui);

private:
    struct Stock {
        void (*draw)(int, void*, void*, void*, int, float, float, float, float) = nullptr;
        void (*construct)(void*) = nullptr;
        void (*destroy)(void*) = nullptr;
        void (*load)(void*, const void*) = nullptr;
        void (*clone)(void*, const void*) = nullptr;
        const void* (*getList)(const void*, const char*, size_t) = nullptr;
        bool (*glint)(const void*) = nullptr;
        void (*fill)(void*, const float*, const float*, float) = nullptr;
    } stock;

    struct ShulkerBatch {
        uint64_t epoch = 0, revision = 0;
        std::string fingerprint;
        std::array<Icon, shulkerSlots> icons{};
    };
    struct PagerStore {
        uint64_t epoch = 0, session = 0;
        std::vector<std::array<Icon, pagerChestSlots>> pages;
        std::array<Icon, pagerPlayerSlots> backpack{};
    };
    struct PagerLayout {
        uint64_t epoch = 0, session = 0;
        int page = -1;
        PagerSlots icons{};
        PagerBounds bounds{};
        PagerMask mask{};
        std::atomic<bool> drawn{false};
    };

    Icon fromTag(const void* compoundTag) const;
    void drawIcon(void* ui, void* client, unsigned char* tint, const std::array<float, 4>& savedColor,
        float screenW, float screenH, const Icon& item, Rect rect, float alpha) const;
    void retireLater(std::shared_ptr<const void> owner);

    std::atomic<bool> installed{false};
    void* drawOriginal = nullptr;
    std::atomic<uint32_t> backdropArgb{0xFFE9EDF3U};
    std::atomic<uint64_t> epoch{1};

    std::mutex shulkerMutex;
    std::shared_ptr<ShulkerBatch> shulkerBatch;
    ShulkerGrid shulkerGrid{};
    uint64_t shulkerSerial = 0;
    std::atomic<uint64_t> shulkerVisible{0};
    uint64_t shulkerDrawnRevision = 0;
    uint32_t shulkerDrawnMask = 0;

    std::mutex pagerMutex;
    PagerStore pagerStore;
    std::shared_ptr<PagerLayout> pagerLayout;
    std::atomic<uint64_t> pagerVisibleEpoch{0};

    std::mutex retireMutex;
    std::vector<std::shared_ptr<const void>> retired;
};

}
