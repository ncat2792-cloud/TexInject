#include "NativeCommandBlock.h"
#include "NativeInventoryRequest.h"
#include "Signatures.h"
#include "core/Json.h"
#include <array>
#include <cassert>
#include <cstring>

namespace infinite::game {
namespace {

constexpr size_t packetBytes = 0xb8U;
constexpr size_t blockPosOffset = 0x2cU;
constexpr size_t modeOffset = 0x38U;
constexpr size_t redstoneModeOffset = 0x3aU;
constexpr size_t conditionalOffset = 0x3bU;
constexpr size_t minecartIdOffset = 0x40U;
constexpr size_t commandOffset = 0x48U;
constexpr size_t lastOutputOffset = 0x60U;
constexpr size_t nameOffset = 0x78U;
constexpr size_t filteredNameOffset = 0x90U;
constexpr size_t filteredPresentOffset = 0xa8U;
constexpr size_t tickDelayOffset = 0xb0U;
constexpr size_t outputTrackedOffset = 0xb4U;
constexpr size_t executeFirstOffset = 0xb5U;
constexpr size_t isBlockOffset = 0xb6U;
constexpr size_t maxCommandTextBytes = 1024U * 1024U;

constexpr uint32_t commandIdInstruction = 0x528009c0U; // mov w0, #0x4e (CommandBlockUpdatePacket)
constexpr uint32_t returnInstruction = 0xd65f03c0U;

using NativeCall = void(*)(void*);
using StringCtor = void(*)(void*, const char*, size_t);

template <typename T>
void writeField(uint8_t* packet, size_t offset, T value) {
    std::memcpy(packet + offset, &value, sizeof(value));
}

class CommandPacket {
public:
    explicit CommandPacket(const NativeCommandBlock::Targets& targets)
        : destroy(reinterpret_cast<NativeCall>(targets.dtor)) {
        reinterpret_cast<NativeCall>(targets.ctor)(bytes.data());
        uintptr_t actualTable = 0;
        std::memcpy(&actualTable, bytes.data(), sizeof(actualTable));
        if (actualTable != targets.table) {
            destroy = nullptr;
            throw Error("game_signature", "命令方块更新包构造虚表不匹配");
        }
    }
    ~CommandPacket() {
        if (destroy) destroy(bytes.data());
    }
    CommandPacket(const CommandPacket&) = delete;
    CommandPacket& operator=(const CommandPacket&) = delete;
    uint8_t* data() { return bytes.data(); }

private:
    NativeCall destroy = nullptr;
    alignas(16) std::array<uint8_t, packetBytes> bytes{};
};

} // namespace

NativeCommandBlock::Targets NativeCommandBlock::resolve(Signatures& signatures) {
    const Targets target{
        signatures.resolve("BuildingPacket_CommandTable"),
        signatures.resolve("BuildingPacket_CommandCtor"),
        0,
        signatures.resolve("BuildingRpc_payloadCtor")
    };
    const Image& image = signatures.image();
    const uintptr_t dtor = image.pointer(target.table + 0 * sizeof(uintptr_t));
    const uintptr_t idGetter = image.pointer(target.table + 2 * sizeof(uintptr_t));
    if (!image.contains(dtor, 4, 1) || !image.contains(idGetter, 8, 1))
        throw Error("game_signature", "命令方块更新包虚表项不在可执行段内");
    if (image.instruction(idGetter) != commandIdInstruction ||
        image.instruction(idGetter + sizeof(uint32_t)) != returnInstruction)
        throw Error("game_signature", "命令方块更新包类型 ID 已变化");
    return {target.table, target.ctor, dtor, target.stringCtor};
}

void NativeCommandBlock::install(Signatures& signatures) {
    if (ready()) return;
    targets = resolve(signatures);
    installed.store(true, std::memory_order_release);
}

bool NativeCommandBlock::send(const Record& record,
    const std::function<bool(const std::function<void()>&)>& submit) {
    assert(ready());
    if (!sender.hasSender() || record.mode > 2 || record.tickDelay < 0) return false;
    const std::array<const std::string*, 4> texts{
        &record.command, &record.lastOutput, &record.name, &record.filteredName};
    for (const std::string* text : texts) {
        if (text->size() > maxCommandTextBytes || text->find('\0') != std::string::npos) return false;
    }

    CommandPacket packet(targets);
    uint8_t* p = packet.data();
    writeField<int32_t>(p, blockPosOffset, record.position[0]);
    writeField<int32_t>(p, blockPosOffset + 4, record.position[1]);
    writeField<int32_t>(p, blockPosOffset + 8, record.position[2]);
    writeField<uint16_t>(p, modeOffset, record.mode);
    writeField<uint8_t>(p, redstoneModeOffset, static_cast<uint8_t>(record.needRedstone ? 1 : 0));
    writeField<uint8_t>(p, conditionalOffset, static_cast<uint8_t>(record.conditional ? 1 : 0));
    writeField<uint64_t>(p, minecartIdOffset, 0);

    const auto makeString = reinterpret_cast<StringCtor>(targets.stringCtor);
    makeString(p + commandOffset, record.command.data(), record.command.size());
    makeString(p + lastOutputOffset, record.lastOutput.data(), record.lastOutput.size());
    makeString(p + nameOffset, record.name.data(), record.name.size());
    if (!record.filteredName.empty()) {
        makeString(p + filteredNameOffset, record.filteredName.data(), record.filteredName.size());
        writeField<uint8_t>(p, filteredPresentOffset, 1);
    } else {
        writeField<uint8_t>(p, filteredPresentOffset, 0);
    }
    writeField<int32_t>(p, tickDelayOffset, record.tickDelay);
    writeField<uint8_t>(p, outputTrackedOffset, static_cast<uint8_t>(record.trackOutput ? 1 : 0));
    writeField<uint8_t>(p, executeFirstOffset, static_cast<uint8_t>(record.executeFirst ? 1 : 0));
    writeField<uint8_t>(p, isBlockOffset, 1);

    return submit([this, p] { sender.sendPacket(p); });
}

} // namespace infinite::game
