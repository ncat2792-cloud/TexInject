#include "PixelArt.h"
#include "core/Json.h"

namespace infinite::building {
namespace {
constexpr int64_t maximumSide = 512;
constexpr size_t argbBytes = 4;
}

Json pixelArtLimits() {
    Json result = object();
    cJSON_AddNumberToObject(result.get(), "maximumSide", maximumSide);
    cJSON_AddNumberToObject(result.get(), "argbBytes", argbBytes);
    return result;
}

Json pixelArtCommand(bool exporting, const cJSON& args, std::span<const uint8_t> input, std::string& output) {
    const int64_t width = integerField(&args, "width");
    const int64_t height = integerField(&args, "height");
    if (width < 1 || width > maximumSide || height < 1 || height > maximumSide)
        throw Error("invalid_argument", "像素画尺寸超出范围");
    const size_t pixelCount = static_cast<size_t>(width * height);
    const size_t expected = exporting ? pixelCount : pixelCount * argbBytes;
    if (input.size() != expected) throw Error("invalid_argument", "像素画数据长度与尺寸不符");
    Json result = object();
    if (exporting) {
        int rotateX = 0, rotateY = 0;
        if (cJSON_HasObjectItem(&args, "rotateX")) {
            const int64_t angle = integerField(&args, "rotateX");
            if (angle != 0 && angle != 90 && angle != 180 && angle != 270)
                throw Error("invalid_argument", "rotateX 仅支持 0/90/180/270");
            rotateX = static_cast<int>(angle);
        }
        if (cJSON_HasObjectItem(&args, "rotateY")) {
            const int64_t angle = integerField(&args, "rotateY");
            if (angle != 0 && angle != 90 && angle != 180 && angle != 270)
                throw Error("invalid_argument", "rotateY 仅支持 0/90/180/270");
            rotateY = static_cast<int>(angle);
        }
        output = encodePixelArtBuilding(input, static_cast<size_t>(width), static_cast<size_t>(height), rotateX, rotateY);
        return result;
    }
    const PixelArtPreview preview = previewPixelArt(input, static_cast<size_t>(width));
    output.assign(reinterpret_cast<const char*>(preview.indices.data()), preview.indices.size());
    cJSON* materials = cJSON_AddArrayToObject(result.get(), "materials");
    for (const PixelArtMaterial& entry : preview.materials) {
        cJSON* material = cJSON_CreateObject();
        cJSON_AddItemToArray(materials, material);
        cJSON_AddNumberToObject(material, "index", entry.index);
        cJSON_AddNumberToObject(material, "argb", entry.argb);
        setString(material, "name", std::string(entry.name));
        cJSON_AddNumberToObject(material, "data", entry.data);
        cJSON_AddNumberToObject(material, "count", entry.count);
    }
    return result;
}

}

