#include "BlockStates.h"
#include "generated/Layout.h"

namespace infinite::game {
namespace {
struct Property {
    const char* name;
    const char* signature;
    uint64_t key, values;
    bool boolean;
};
constexpr std::array<Property, BlockStates::count> properties{{
    {"extinguished", "BlockState_ExtinguishedDescriptor", 98, 2, true},
    {"lit", "BlockState_LitDescriptor", 119, 2, true},
    {"candles", "BlockState_CandlesDescriptor", 120, 4, false},
    {"anchorCharge", "BlockState_AnchorChargeDescriptor", 113, 5, false},
    {"honeyLevel", "BlockState_HoneyLevelDescriptor", 104, 6, false},
    {"composterLevel", "BlockState_ComposterDescriptor", 99, 9, false},
    {"hanging", "BlockState_HangingDescriptor", 92, 2, true},
    {"dripstoneThickness", "BlockState_DripstoneThicknessDescriptor", 114, 5, false},
    {"liquidDepth", "BlockState_LiquidDepthDescriptor", 25, 16, false},
    {"endPortalEye", "BlockState_EndPortalEyeDescriptor", 16, 2, true},
    {"trialSpawnerState", "BlockState_TrialSpawnerStateDescriptor", 131, 6, false},
    {"vaultState", "BlockState_VaultStateDescriptor", 132, 4, false},
    {"poweredBit", "BlockState_PoweredDescriptor", 34, 2, true},
    {"torchFacing", "BlockState_TorchFacingDescriptor", 52, 6, false}
}};
}

bool BlockStates::boolean(size_t property) { return properties[property].boolean; }

void BlockStates::install(Signatures& signatures) {
    if (installed) return;
    const auto& image = signatures.image();
    const auto tree = signatures.resolve("BlockState_treeLayoutWitness");
    if (signatures.resolve("BlockState_extractBitsWitness") != tree + abi::BlockState_extractDelta)
        throw Error("game_signature", "方块状态树与位段读取的关系已变化");
    for (const auto& property : properties) {
        const auto address = signatures.resolve(property.signature);
        if (image.pointer(address + abi::BlockState_descriptorKey) != property.key ||
            image.pointer(address + abi::BlockState_descriptorValues) != property.values)
            throw Error("game_signature", std::string("方块状态描述符已变化 ") + property.name);
    }
    signatures.resolve("Torch_facingDirectionStateWitness");
    if (image.pointer(signatures.resolve("BlockState_TorchFacingDescriptorGot")) !=
        signatures.resolve("BlockState_TorchFacingDescriptor"))
        throw Error("game_signature", "火把方向与状态描述符的关系已变化");
    installed = true;
}

std::optional<int32_t> BlockStates::read(const void* block, size_t property) const {
    const auto* legacy = field<const void*>(block, abi::PlayerEnvironment_blockLegacy);
    const auto* node = field<const void*>(legacy, abi::BlockState_treeRoot);
    const auto& descriptor = properties[property];
    while (node) {
        const auto key = field<uint64_t>(node, abi::BlockState_nodeKey);
        if (key == descriptor.key) {
            const auto upper = field<uint32_t>(node, abi::BlockState_nodeUpper);
            const auto count = field<uint32_t>(node, abi::BlockState_nodeCount);
            if (!count || count > 16 || upper > 15 || count > upper + 1) return std::nullopt;
            const auto bits = field<uint16_t>(block, abi::PlayerEnvironment_blockData);
            const auto value = (bits >> (upper + 1 - count)) & ((1U << count) - 1);
            return value < descriptor.values ? std::optional<int32_t>(value) : std::nullopt;
        }
        node = field<const void*>(node, key > descriptor.key ? abi::BlockState_nodeLeft : abi::BlockState_nodeRight);
    }
    return std::nullopt;
}

}
