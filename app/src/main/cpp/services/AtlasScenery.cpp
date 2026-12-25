#include "Atlas.h"
#include <algorithm>
#include <bit>
#include <cmath>

namespace infinite::atlas {
namespace {
using namespace std::chrono_literals;
constexpr auto sampleInterval = 600ms;
constexpr auto fresh = 2200ms;
constexpr auto display = 5500ms;
constexpr auto quiet = 18s;
constexpr int radius = 4;
using Line = std::array<const char*, 3>;
constexpr Line CherryBlossoms{"粉色的枝梢沿坡错落。", "这一坡的樱树正开着。", "樱花把树影染得很淡。"};
constexpr Line Flowers{"草里露出一簇簇野花。", "几种花在草地上分开生长。", "坡脚的野花很显眼。"};
constexpr Line Forest{"枝叶连成了一片。", "树影铺到小路旁。", "远近都是树冠。"};
constexpr Line Birches{"白色树干在叶下分外清楚。", "桦树之间透着亮光。", "林中浅色枝干一排排立着。"};
constexpr Line DarkForest{"深色树冠遮住了大片林地。", "这里的老橡树挨得很紧。", "粗壮的林木把天光截成几块。"};
constexpr Line Spruces{"云杉沿坡高高站着。", "针叶的轮廓层层相接。", "冷色的树梢之间露出天光。"};
constexpr Line SnowyForest{"白雪压在针叶上。", "林中的积雪把树影衬得更深。", "树下的雪地一片清亮。"};
constexpr Line JungleTrees{"丛林的树梢高低错落。", "密密的枝叶盖着前路。", "藤蔓和高树占满了视野。"};
constexpr Line Bamboos{"竹竿在林隙里密密排开。", "竹林把阳光分成细条。", "又走到一片青竹边。"};
constexpr Line Swamp{"低洼的岸边潮湿。", "水从泥地之间绕过去。", "这一带的水面和湿地交错着。"};
constexpr Line Mangroves{"红树林的根伸进了水里。", "岸边那丛交错的树根很醒目。", "红树立在泥水之间。"};
constexpr Line Plains{"草地向远处平展。", "前面的原野开阔许多。", "这里的草坡很少被树影打断。"};
constexpr Line Desert{"沙地沿着坡面铺开。", "几株仙人掌立在浅色沙丘上。", "视野里尽是暖色沙地。"};
constexpr Line Badlands{"彩陶地层沿坡露了出来。", "从这里能看见几道赭色岩层。", "坡上明暗相间的陶土很清楚。"};
constexpr Line Snowfield{"白雪盖过了这片地面。", "雪原几乎没有遮挡。", "眼前是一片浅白的雪坡。"};
constexpr Line IceSpikes{"冰柱从雪地里探出来。", "浅蓝色的冰棱在雪中很显眼。", "前面的冰尖一根接一根。"};
constexpr Line StonyPeak{"上面的岩坡少见草木。", "高处的石脊露了出来。", "裸石沿着坡肩一路伸展。"};
constexpr Line River{"水沿着狭长的河槽拐弯。", "顺着岸线能看出水流转向。", "河道把两侧的陆地分开了。"};
constexpr Line Lake{"一片水面卧在陆地之间。", "岸线围着这片平静的水。", "从这边看，水面一直贴着山脚。"};
constexpr Line Sea{"开阔的水向外铺展开。", "视野的大半被水面占据。", "这一带的水面看不到近处对岸。"};
constexpr Line Reef{"浅水底能看到彩色的珊瑚。", "几簇珊瑚从水底冒出来。", "水下的珊瑚把近岸衬得明亮。"};
constexpr Line Dawn{"天边开始泛白。", "低处的晨光先照亮了地平线。", "太阳正从东方慢慢升上来。"};
constexpr Line Dusk{"日头低到天际了。", "夕光沿着地平线收拢。", "西边留着一天最后的亮色。"};
constexpr Line WaterDusk{"水面接住了低低的夕光。", "日落把近水映成暖色。", "暮色从水岸一路推过来。"};
constexpr Line Stars{"天色暗透了，夜空很清朗。", "仰头是一片没有雨云的夜空。", "陆地暗下去，夜空还清楚。"};
constexpr Line Rain{"这阵雨把远景压暗了。", "雨下起来，天色低了些。", "雨天里近处的轮廓更清晰。"};
constexpr Line Snowfall{"雪天又落下一层白。", "雪中的坡线渐渐模糊。", "寒气里满是纷纷的落雪。"};
constexpr Line Waterfall{"水从上层地面落了下来。", "几级石面之间垂着一段水。", "高低水面之间有一段落差。"};
constexpr Line Ridge{"从山脊能看出去很远。", "这一段坡地的高差格外清楚。", "转过山肩，远处又露出一层地形。"};
constexpr Line LushCave{"洞里长着苔藓和细根。", "地下这段岩壁多了些绿意。", "青苔沿洞里的石面伸开。"};
constexpr Line Dripstones{"石笋和滴水石占着通道一侧。", "洞中立着深浅不同的滴水石。", "这里的石尖从顶部垂下来。"};
constexpr Line CaveWater{"洞底积了一片水。", "地下水沿着石面延伸。", "水面在低处把洞道隔开了。"};
constexpr Line CrimsonForest{"绯红菌在暗红岩石间长着。", "前面的赤色菌丛很茂密。", "下界这段路是浓重的红色。"};
constexpr Line WarpedForest{"诡异菌从青色地表冒出来。", "青绿的菌丛在下界很醒目。", "这片菌林把岩地衬成青色。"};
constexpr Line BasaltDelta{"玄武岩在地表成片露出。", "灰黑的岩柱高低相叠。", "前面是一带玄武岩坡。"};
constexpr Line BlueFlame{"灵魂火在低处发着蓝光。", "蓝焰落在深色下界地面上。", "近处的灵魂火依稀可见。"};
constexpr Line LavaSea{"熔岩在下界低处展开。", "这片岩浆明亮又宽阔。", "从岸边看过去，尽是流动的熔岩。"};
constexpr Line EndIslands{"末地的陆块之间隔着虚空。", "浅色岛屿的边沿十分清楚。", "地图上的浮岛各自有一条边线。"};
constexpr Line ChorusPlants{"紫颂的枝梢在石地上分叉。", "这一带长着几丛紫颂。", "末地浅色地面上露出紫颂的影子。"};

struct Range {
    int32_t low = worldLimit, high = -worldLimit;
    void add(int32_t n) {
        low = std::min(low, n);
        high = std::max(high, n);
    }
    int32_t span() const { return high - low; }
};

struct Landscape {
    std::array<int, size_t(Terrain::Ice) + 1> materials{};
    std::array<int, 32> features{};
    Range elevation, waterX, waterY, waterZ;
    int total = 0;
    int count(Terrain material) const { return materials[size_t(material)]; }
    int count(Feature feature) const { return features[std::countr_zero(uint32_t(feature))]; }

    void add(Point key, const Tile& tile) {
        ++total;
        ++materials[size_t(tile.material)];
        uint32_t flags = tile.flags;
        while (flags) {
            const unsigned index = std::countr_zero(flags);
            ++features[index];
            flags &= flags - 1;
        }
        elevation.add(tile.y);
        if (tile.material == Terrain::Water) {
            waterX.add(key.x);
            waterY.add(tile.y);
            waterZ.add(key.z);
        }
    }

    const Line* nether() const {
        if (count(SoulFire)) return &BlueFlame;
        if (count(Terrain::Lava) >= 4) return &LavaSea;
        if (count(Terrain::Crimson) + count(CrimsonGrowth) >= 3) return &CrimsonForest;
        if (count(Terrain::Warped) + count(WarpedGrowth) >= 3) return &WarpedForest;
        if (count(Terrain::Basalt) >= 3) return &BasaltDelta;
        return nullptr;
    }

    const Line* landscape(Sky sky, double y) const {
        const int water = count(Terrain::Water);
        const int snow = count(Terrain::Snow) + count(Terrain::Ice);
        const int trees = count(Tree);
        const int relief = elevation.span();
        if (sky == Sky::Snow && snow >= 3) return &Snowfall;
        if (sky == Sky::Rain && !count(Cactus) && count(Terrain::Sand) * 2 < total && count(Clay) * 2 < total)
            return &Rain;
        if (sky == Sky::Dawn) return &Dawn;
        if (sky == Sky::Dusk && water >= 3) return &WaterDusk;
        if (sky == Sky::Dusk) return &Dusk;
        if (sky == Sky::Stars) return &Stars;
        if (water >= 2 && count(Flowing) && waterY.span() >= 4) return &Waterfall;
        if (count(Coral) >= 2 && water >= 2) return &Reef;
        if (count(Cherry) >= 2) return &CherryBlossoms;
        if (count(Mangrove) >= 2 && water + count(Terrain::Wetland) >= 2) return &Mangroves;
        if (count(Bamboo) >= 3) return &Bamboos;
        if (count(Jungle) >= 3) return &JungleTrees;
        if (count(Birch) >= 3) return &Birches;
        if (count(DarkOak) >= 3) return &DarkForest;
        if (count(Spruce) >= 3 && snow >= 2) return &SnowyForest;
        if (count(Spruce) >= 3) return &Spruces;
        if (count(BlueIce) >= 3 && snow >= 3 && relief >= 5) return &IceSpikes;
        if (snow >= 6 && trees >= 4) return &SnowyForest;
        if (snow >= 6) return &Snowfield;
        if (count(Clay) >= 4) return &Badlands;
        if (count(Terrain::Sand) >= 6 && count(Cactus)) return &Desert;
        if (count(Terrain::Wetland) >= 3 && water >= 2) return &Swamp;
        if (count(Flower) >= 3) return &Flowers;
        if (water >= 5) {
            const int along = std::max(waterX.span(), waterZ.span());
            const int across = std::min(waterX.span(), waterZ.span());
            if (along >= 4 && across <= 2 && water * 2 < total) return &River;
            if (water >= 10 && water * 3 >= total * 2) return &Sea;
            if (total - water >= 3) return &Lake;
        }
        if (relief >= 22 && total >= 8) {
            if (count(Terrain::Rock) >= 5 && y >= elevation.high - 9) return &StonyPeak;
            if (y >= elevation.high - 12) return &Ridge;
        }
        if (trees >= 5) return &Forest;
        if (count(Terrain::Grass) >= 8 && trees <= 2 && relief <= 8) return &Plains;
        return nullptr;
    }

    const Line* classify(const Survey& sample) const {
        if (total < 4) return nullptr;
        if (sample.dimension == 1) return nether();
        if (sample.dimension == 2) {
            if (count(Chorus) >= 2) return &ChorusPlants;
            if (count(Terrain::EndStone) >= 2 && count(Terrain::Void) >= 2) return &EndIslands;
            return nullptr;
        }
        if (sample.layer == surface) return landscape(sample.sky, sample.y);
        if (count(Moss) >= 2) return &LushCave;
        if (count(Dripstone) >= 2) return &Dripstones;
        if (count(Terrain::Water) >= 3) return &CaveWater;
        return nullptr;
    }
};
}

void Scenery::observe(const Survey& sample, Time now) {
    const int32_t x = static_cast<int32_t>(std::floor(sample.x / cellWidth));
    const int32_t z = static_cast<int32_t>(std::floor(sample.z / cellWidth));
    const auto close = [x, z](Point key) {
        return std::abs(key.x - x) <= radius && std::abs(key.z - z) <= radius;
    };
    for (const Observation& obs : sample.cells) {
        if (close(obs.cell)) nearby[obs.cell] = {obs.tile, now};
    }
    if (now < evaluateAt) return;
    evaluateAt = now + sampleInterval;
    Landscape area;
    for (auto it = nearby.begin(); it != nearby.end();) {
        const Recent& entry = it->second;
        if (now - entry.seen > fresh || !close(it->first)) {
            it = nearby.erase(it);
            continue;
        }
        area.add(it->first, entry.tile);
        ++it;
    }
    const Line* scene = area.classify(sample);
    if (candidate != scene) {
        candidate = scene;
        return;
    }
    if (!scene || scene == previous || now < quietUntil) return;
    size_t& variant = variants[scene];
    text = scene->at(variant);
    variant = (variant + 1) % scene->size();
    previous = scene;
    showingUntil = now + display;
    quietUntil = now + quiet;
}

const char* Scenery::line(Time now) const {
    if (now >= showingUntil) return "";
    return text;
}

}
