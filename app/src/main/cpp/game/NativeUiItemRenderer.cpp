#include "NativeUiItemRenderer.h"
#include "EngineTypes.h"
#include "generated/Layout.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace infinite::game {

struct NativeUiItemRenderer::Item {
    // FlyingItemRenderer expects an ItemStack at +0 and the glint/foil flag at +0x124.
    alignas(16) mutable std::array<unsigned char, 0x128> data{};
    void (*destroyFn)(void*) = nullptr;

    Item(void (*construct)(void*), void (*destroy)(void*)) : destroyFn(destroy) {
        construct(data.data());
    }
    Item(void (*clone)(void*, const void*), void (*destroy)(void*), const void* source) : destroyFn(destroy) {
        clone(data.data(), source);
    }
    Item(const Item&) = delete;
    Item& operator=(const Item&) = delete;
    ~Item() {
        if (destroyFn) destroyFn(data.data());
    }
};

namespace {

NativeUiItemRenderer* rendererInstance = nullptr;

void drawScreenHook(void* view, void* ui) {
    rendererInstance->drawScreen(view, ui);
}

bool validGrid(const NativeUiItemRenderer::ShulkerGrid& g) {
    return g.width > 0.f && g.height > 0.f && g.stepX > 0.f && g.stepY > 0.f &&
        g.opacity > 0.f && g.opacity <= 1.f &&
        std::isfinite(g.x) && std::isfinite(g.y) &&
        std::isfinite(g.stepX) && std::isfinite(g.stepY) &&
        std::isfinite(g.width) && std::isfinite(g.height);
}

bool validRect(const NativeUiItemRenderer::Rect& r) {
    return r.width > 0.f && r.height > 0.f &&
        std::isfinite(r.x) && std::isfinite(r.y) &&
        std::isfinite(r.width) && std::isfinite(r.height);
}

}

void NativeUiItemRenderer::install(Signatures& signatures, HookManager& hooks) {
    if (ready()) return;
    const uintptr_t screenDraw = signatures.resolve("ShulkerIcon_screenDraw");
    stock.draw = reinterpret_cast<decltype(stock.draw)>(signatures.resolve("ShulkerIcon_drawItem"));
    stock.construct = reinterpret_cast<decltype(stock.construct)>(signatures.resolve("ShulkerIcon_constructItem"));
    stock.destroy = reinterpret_cast<decltype(stock.destroy)>(signatures.resolve("ShulkerIcon_destroyItem"));
    stock.load = reinterpret_cast<decltype(stock.load)>(signatures.resolve("ShulkerIcon_loadItem"));
    stock.getList = reinterpret_cast<decltype(stock.getList)>(signatures.resolve("ShulkerIcon_getList"));
    stock.fill = reinterpret_cast<decltype(stock.fill)>(signatures.resolve("ShulkerIcon_fillRect"));
    stock.glint = reinterpret_cast<decltype(stock.glint)>(signatures.resolve("ItemStack_hasGlint"));
    stock.clone = reinterpret_cast<decltype(stock.clone)>(signatures.resolve("NavigationFood_stackClone"));
    rendererInstance = this;
    hooks.install(screenDraw, reinterpret_cast<void*>(drawScreenHook), &drawOriginal);
    installed.store(true, std::memory_order_release);
}

void NativeUiItemRenderer::retireLater(std::shared_ptr<const void> owner) {
    if (!owner) return;
    std::lock_guard lock(retireMutex);
    retired.push_back(std::move(owner));
}

void NativeUiItemRenderer::collectOnTick() {
    std::vector<std::shared_ptr<const void>> garbage;
    {
        std::lock_guard lock(retireMutex);
        garbage.swap(retired);
    }
    garbage.clear();
}

void NativeUiItemRenderer::setBackdropColor(uint32_t argb) {
    backdropArgb.store(argb, std::memory_order_release);
}

NativeUiItemRenderer::Icon NativeUiItemRenderer::fromTag(const void* compoundTag) const {
    if (!ready() || !compoundTag) return {};
    auto item = std::make_shared<Item>(stock.construct, stock.destroy);
    stock.load(item->data.data(), compoundTag);
    const void* weak = field<const void*>(item->data.data(), 8);
    if (!weak || !field<const void*>(weak, 0)) return {};
    item->data[0x124] = stock.glint(item->data.data()) ? 1U : 0U;
    return item;
}

NativeUiItemRenderer::Icon NativeUiItemRenderer::cloneStack(const void* stack) const {
    if (!ready() || !stack) return {};
    const void* weak = field<const void*>(stack, 8);
    if (!weak || !field<const void*>(weak, 0)) return {};
    auto item = std::make_shared<Item>(stock.clone, stock.destroy, stack);
    const void* clonedWeak = field<const void*>(item->data.data(), 8);
    if (!clonedWeak || !field<const void*>(clonedWeak, 0)) return {};
    item->data[0x124] = stock.glint(item->data.data()) ? 1U : 0U;
    return item;
}

uint64_t NativeUiItemRenderer::captureShulker(const void* outerStack, const std::string& fingerprint,
    const std::vector<std::pair<int, int>>& slotListIndices) {
    if (!ready() || !outerStack || slotListIndices.empty() || slotListIndices.size() > shulkerSlots) return 0;
    const uint64_t currentEpoch = epoch.load(std::memory_order_acquire);
    {
        std::lock_guard lock(shulkerMutex);
        if (shulkerBatch && shulkerBatch->epoch == currentEpoch && shulkerBatch->fingerprint == fingerprint)
            return shulkerBatch->revision;
    }
    const void* tag = field<const void*>(outerStack, abi::InventoryInspection_stackTag);
    const void* list = tag ? stock.getList(tag, "Items", 5) : nullptr;
    if (!list) return 0;
    const auto* first = field<const void* const*>(list, 8);
    const auto* end = field<const void* const*>(list, 16);
    if (!first || end < first) return 0;
    const size_t listSize = static_cast<size_t>(end - first);

    auto next = std::make_shared<ShulkerBatch>();
    next->epoch = currentEpoch;
    next->fingerprint = fingerprint;
    bool any = false;
    for (const auto& [slot, listIndex] : slotListIndices) {
        if (slot < 0 || static_cast<size_t>(slot) >= shulkerSlots ||
            listIndex < 0 || static_cast<size_t>(listIndex) >= listSize) continue;
        next->icons[static_cast<size_t>(slot)] = fromTag(first[listIndex]);
        any = any || static_cast<bool>(next->icons[static_cast<size_t>(slot)]);
    }
    if (!any) return 0;

    std::shared_ptr<ShulkerBatch> previous;
    {
        std::lock_guard lock(shulkerMutex);
        if (currentEpoch != epoch.load(std::memory_order_acquire)) return 0;
        next->revision = ++shulkerSerial;
        previous.swap(shulkerBatch);
        shulkerBatch = next;
    }
    retireLater(std::move(previous));
    return next->revision;
}

uint32_t NativeUiItemRenderer::presentShulker(uint64_t revision, const ShulkerGrid& grid) {
    std::lock_guard lock(shulkerMutex);
    if (!revision || !shulkerBatch || shulkerBatch->revision != revision ||
        shulkerBatch->epoch != epoch.load(std::memory_order_acquire) || !validGrid(grid)) {
        shulkerVisible.store(0, std::memory_order_release);
        shulkerDrawnRevision = 0;
        shulkerDrawnMask = 0;
        return 0;
    }
    if (!(shulkerGrid == grid)) {
        shulkerDrawnRevision = 0;
        shulkerDrawnMask = 0;
    }
    shulkerGrid = grid;
    shulkerVisible.store(revision, std::memory_order_release);
    return shulkerDrawnRevision == revision ? shulkerDrawnMask : 0U;
}

void NativeUiItemRenderer::hideShulker() {
    std::lock_guard lock(shulkerMutex);
    shulkerVisible.store(0, std::memory_order_release);
    shulkerDrawnRevision = 0;
    shulkerDrawnMask = 0;
}

void NativeUiItemRenderer::updatePagerPage(uint64_t session, int page,
    const std::vector<Icon>& chestIcons, const std::vector<Icon>& backpackIcons) {
    if (!ready() || session == 0 || page < 0) return;
    std::lock_guard lock(pagerMutex);
    const uint64_t currentEpoch = epoch.load(std::memory_order_acquire);
    if (pagerStore.epoch != currentEpoch || pagerStore.session != session) {
        pagerStore.epoch = currentEpoch;
        pagerStore.session = session;
        pagerStore.pages.clear();
        pagerStore.backpack.fill({});
    }
    if (static_cast<size_t>(page) >= pagerStore.pages.size())
        pagerStore.pages.resize(static_cast<size_t>(page) + 1);
    pagerStore.pages[static_cast<size_t>(page)].fill({});
    const size_t chestCount = std::min(chestIcons.size(), pagerChestSlots);
    for (size_t i = 0; i < chestCount; ++i) pagerStore.pages[static_cast<size_t>(page)][i] = chestIcons[i];
    pagerStore.backpack.fill({});
    const size_t playerCount = std::min(backpackIcons.size(), pagerPlayerSlots);
    for (size_t i = 0; i < playerCount; ++i) pagerStore.backpack[i] = backpackIcons[i];
}

NativeUiItemRenderer::PagerMask NativeUiItemRenderer::presentPager(uint64_t session, int page,
    const PagerBounds& bounds) {
    if (!ready() || session == 0 || page < 0) {
        hidePager();
        return {};
    }
    std::shared_ptr<PagerLayout> retiredLayout;
    PagerMask result{};
    {
        std::lock_guard lock(pagerMutex);
        const uint64_t currentEpoch = epoch.load(std::memory_order_acquire);
        if (pagerStore.epoch != currentEpoch || pagerStore.session != session ||
            static_cast<size_t>(page) >= pagerStore.pages.size()) {
            pagerVisibleEpoch.store(0, std::memory_order_release);
            return {};
        }
        PagerSlots slots{};
        for (size_t i = 0; i < pagerChestSlots; ++i) slots[i] = pagerStore.pages[static_cast<size_t>(page)][i];
        for (size_t i = 0; i < pagerPlayerSlots; ++i) slots[pagerChestSlots + i] = pagerStore.backpack[i];

        const std::shared_ptr<PagerLayout> current = std::atomic_load(&pagerLayout);
        if (current && current->epoch == currentEpoch && current->session == session &&
            current->page == page && current->icons == slots && current->bounds == bounds) {
            pagerVisibleEpoch.store(currentEpoch, std::memory_order_release);
            return current->drawn.load(std::memory_order_acquire) ? current->mask : PagerMask{};
        }
        auto next = std::make_shared<PagerLayout>();
        next->epoch = currentEpoch;
        next->session = session;
        next->page = page;
        next->icons = std::move(slots);
        next->bounds = bounds;
        for (size_t i = 0; i < pagerTotalSlots; ++i) {
            if (next->icons[i] && validRect(next->bounds[i]))
                next->mask[i / 32] |= uint32_t{1} << (i % 32);
        }
        retiredLayout = std::atomic_exchange(&pagerLayout, std::move(next));
        pagerVisibleEpoch.store(currentEpoch, std::memory_order_release);
    }
    retireLater(std::move(retiredLayout));
    return result;
}

void NativeUiItemRenderer::hidePager() {
    std::shared_ptr<PagerLayout> retiredLayout;
    {
        std::lock_guard lock(pagerMutex);
        pagerVisibleEpoch.store(0, std::memory_order_release);
        retiredLayout = std::atomic_exchange(&pagerLayout, std::shared_ptr<PagerLayout>{});
    }
    retireLater(std::move(retiredLayout));
}

void NativeUiItemRenderer::invalidate() {
    epoch.fetch_add(1, std::memory_order_acq_rel);
    shulkerVisible.store(0, std::memory_order_release);
    pagerVisibleEpoch.store(0, std::memory_order_release);
    std::shared_ptr<ShulkerBatch> oldShulker;
    std::shared_ptr<PagerLayout> oldPager;
    {
        std::lock_guard lock(shulkerMutex);
        oldShulker.swap(shulkerBatch);
        shulkerDrawnRevision = 0;
        shulkerDrawnMask = 0;
    }
    {
        std::lock_guard lock(pagerMutex);
        pagerStore.pages.clear();
        pagerStore.backpack.fill({});
        pagerStore.session = 0;
        oldPager = std::atomic_exchange(&pagerLayout, std::shared_ptr<PagerLayout>{});
    }
    retireLater(std::move(oldShulker));
    retireLater(std::move(oldPager));
}

void NativeUiItemRenderer::drawIcon(void* ui, void* client, unsigned char* tint,
    const std::array<float, 4>& savedColor, float screenW, float screenH,
    const Icon& item, Rect rect, float alpha) const {
    const float x = rect.x * screenW;
    const float y = rect.y * screenH;
    const float w = rect.width * screenW;
    const float h = rect.height * screenH;
    const float bounds[4] = {std::floor(x) - 2.f, std::ceil(x + w) + 2.f, std::floor(y) - 2.f, std::ceil(y + h) + 2.f};
    const uint32_t argb = backdropArgb.load(std::memory_order_acquire);
    const float tile[4] = {
        static_cast<float>((argb >> 16) & 0xFFU) / 255.f,
        static_cast<float>((argb >> 8) & 0xFFU) / 255.f,
        static_cast<float>(argb & 0xFFU) / 255.f,
        static_cast<float>((argb >> 24) & 0xFFU) / 255.f,
    };
    const auto restoreColor = [&] {
        std::memcpy(tint, savedColor.data(), sizeof(savedColor));
        tint[0x10] = 1;
    };
    stock.fill(ui, bounds, tile, alpha);
    restoreColor();
    stock.draw(99, ui, client, item->data.data(), 99, x, y, alpha, std::min(w, h) / 16.f);
    restoreColor();
}

void NativeUiItemRenderer::drawScreen(void* view, void* ui) {
    reinterpret_cast<void(*)(void*, void*)>(__atomic_load_n(&drawOriginal, __ATOMIC_ACQUIRE))(view, ui);
    const uint64_t currentEpoch = epoch.load(std::memory_order_acquire);
    const uint64_t shulkerRev = shulkerVisible.load(std::memory_order_acquire);
    const bool showPager = pagerVisibleEpoch.load(std::memory_order_acquire) == currentEpoch;
    if (!shulkerRev && !showPager) return;

    const float screenW = field<float>(view, 0x10);
    const float screenH = field<float>(view, 0x14);
    const void* screen = field<const void*>(ui, 0x10);
    const void* tess = field<const void*>(screen, 0xd0);
    if (!(screenW > 0.f && screenH > 0.f) || field<uint8_t>(tess, 0x288) || field<uint8_t>(tess, 0x24d)) return;

    auto* tint = field<unsigned char*>(screen, 0x38);
    const auto savedColor = field<std::array<float, 4>>(tint, 0);
    void* client = field<void*>(ui, 8);

    if (shulkerRev) {
        std::shared_ptr<ShulkerBatch> current;
        ShulkerGrid grid{};
        {
            std::unique_lock lock(shulkerMutex, std::try_to_lock);
            if (lock && shulkerBatch && shulkerBatch->revision == shulkerRev && shulkerBatch->epoch == currentEpoch) {
                current = shulkerBatch;
                grid = shulkerGrid;
            }
        }
        if (current) {
            uint32_t submitted = 0;
            for (size_t slot = 0; slot < shulkerSlots; ++slot) {
                if (!current->icons[slot]) continue;
                const Rect r{
                    grid.x + static_cast<float>(slot % 9) * grid.stepX,
                    grid.y + static_cast<float>(slot / 9) * grid.stepY,
                    grid.width, grid.height
                };
                drawIcon(ui, client, tint, savedColor, screenW, screenH, current->icons[slot], r, grid.opacity);
                submitted |= uint32_t{1} << slot;
            }
            std::unique_lock lock(shulkerMutex, std::try_to_lock);
            if (lock && shulkerBatch == current && shulkerGrid == grid &&
                shulkerVisible.load(std::memory_order_acquire) == shulkerRev) {
                shulkerDrawnRevision = shulkerRev;
                shulkerDrawnMask = submitted;
            }
        }
    }

    if (showPager) {
        const std::shared_ptr<PagerLayout> layout = std::atomic_load(&pagerLayout);
        if (layout && layout->epoch == currentEpoch) {
            for (size_t i = 0; i < pagerTotalSlots; ++i) {
                if ((layout->mask[i / 32] & (uint32_t{1} << (i % 32))) && layout->icons[i])
                    drawIcon(ui, client, tint, savedColor, screenW, screenH, layout->icons[i], layout->bounds[i], 1.f);
            }
            layout->drawn.store(true, std::memory_order_release);
        }
    }
}

}
