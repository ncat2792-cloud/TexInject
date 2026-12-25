#include "Image.h"
#include "core/Json.h"
#include <cstring>
#include <elf.h>
#include <link.h>

namespace infinite::game {
namespace {

int findMinecraft(dl_phdr_info* info, size_t, void* value) {
    std::string_view name(info->dlpi_name);
    name = name.substr(name.find_last_of('/') + 1);
    if (name != "libminecraftpe.so" && name != "libminecraftpe.so (deleted)") return 0;
    auto& image = *static_cast<Image*>(value);
    image.base = info->dlpi_addr;
    for (size_t i = 0; i < info->dlpi_phnum; ++i) {
        const auto& header = info->dlpi_phdr[i];
        if (header.p_type == PT_LOAD) image.segments.push_back({image.base + header.p_vaddr, header.p_memsz, header.p_flags});
        if (header.p_type == PT_DYNAMIC) {
            image.dynamic = image.base + header.p_vaddr;
            image.dynamicBytes = header.p_memsz;
        }
    }
    return 1;
}

int64_t signedBits(uint64_t value, unsigned bits) {
    const auto sign = uint64_t{1} << (bits - 1);
    return static_cast<int64_t>((value ^ sign) - sign);
}

}

Image Image::minecraft() {
    Image result;
    dl_iterate_phdr(findMinecraft, &result);
    if (result.segments.empty()) throw Error("game_unloaded", "游戏正常加载器尚未映射 libminecraftpe.so");
    return result;
}

bool Image::contains(uintptr_t address, size_t bytes, uint32_t flags) const {
    for (const auto& segment : segments) {
        if ((segment.flags & flags) == flags && address >= segment.begin &&
            address - segment.begin <= segment.size && bytes <= segment.size - (address - segment.begin)) return true;
    }
    return false;
}

uint32_t Image::instruction(uintptr_t address) const {
    if (!contains(address, 4, PF_R | PF_X)) throw Error("game_signature", "指令超出游戏可执行映射");
    uint32_t result;
    std::memcpy(&result, reinterpret_cast<const void*>(address), sizeof(result));
    return result;
}

uintptr_t Image::pointer(uintptr_t address) const {
    if (!contains(address, 8)) throw Error("game_signature", "指针槽超出游戏映射");
    uintptr_t result;
    std::memcpy(&result, reinterpret_cast<const void*>(address), sizeof(result));
    return result;
}

uintptr_t Image::branch(uintptr_t address, bool link) const {
    auto word = instruction(address);
    if ((word & 0xfc000000U) != (link ? 0x94000000U : 0x14000000U))
        throw Error("game_signature", link ? "预期的 BL 调用已变化" : "预期的 B 尾跳转已变化");
    return address + signedBits(word & 0x03ffffffU, 26) * 4;
}

uintptr_t Image::pageAddress(uintptr_t page, uintptr_t consumer) const {
    const auto first = instruction(page);
    const auto second = instruction(consumer);
    if ((first & 0x9f000000U) != 0x90000000U || (first & 31U) != ((second >> 5) & 31U))
        throw Error("game_signature", "预期的 ADRP 地址关系已变化");
    const auto immediate = ((first >> 29) & 3U) | (((first >> 5) & 0x7ffffU) << 2);
    auto target = (page & ~uintptr_t{4095}) + signedBits(immediate, 21) * 4096;
    if ((second & 0xffc00000U) == 0x91000000U) return target + ((second >> 10) & 0xfffU);
    const uint32_t opcode = second & 0xffc00000U;
    if (opcode == 0xb9400000U) return target + ((second >> 10) & 0xfffU) * 4;
    if (opcode == 0xf9400000U || opcode == 0xfd400000U) return target + ((second >> 10) & 0xfffU) * 8;
    throw Error("game_signature", "预期的地址消费者已变化");
}

std::vector<Import> Image::imports() const {
    uintptr_t symbols = 0, strings = 0, jump = 0, rela = 0, rel = 0;
    size_t stringBytes = 0, jumpBytes = 0, relaBytes = 0, relBytes = 0;
    bool jumpRela = true;
    auto relocated = [&](uintptr_t address) { return contains(address, 1) ? address : base + address; };
    const auto* entries = reinterpret_cast<const Elf64_Dyn*>(dynamic);
    for (size_t i = 0; i < dynamicBytes / sizeof(Elf64_Dyn) && entries[i].d_tag != DT_NULL; ++i) {
        const auto& entry = entries[i];
        switch (entry.d_tag) {
            case DT_SYMTAB: symbols = relocated(entry.d_un.d_ptr); break;
            case DT_STRTAB: strings = relocated(entry.d_un.d_ptr); break;
            case DT_STRSZ: stringBytes = entry.d_un.d_val; break;
            case DT_JMPREL: jump = relocated(entry.d_un.d_ptr); break;
            case DT_PLTRELSZ: jumpBytes = entry.d_un.d_val; break;
            case DT_PLTREL: jumpRela = entry.d_un.d_val == DT_RELA; break;
            case DT_RELA: rela = relocated(entry.d_un.d_ptr); break;
            case DT_RELASZ: relaBytes = entry.d_un.d_val; break;
            case DT_REL: rel = relocated(entry.d_un.d_ptr); break;
            case DT_RELSZ: relBytes = entry.d_un.d_val; break;
        }
    }
    if (!symbols || !strings || !contains(strings, stringBytes)) throw Error("game_imports", "游戏 ELF 导入表不可读");
    std::vector<Import> result;
    auto append = [&](uintptr_t table, size_t bytes, size_t stride) {
        if (!bytes) return;
        if (!contains(table, bytes) || bytes % stride) throw Error("game_imports", "游戏 ELF 重定位表不可读");
        for (size_t i = 0; i < bytes; i += stride) {
            Elf64_Rel entry;
            std::memcpy(&entry, reinterpret_cast<const void*>(table + i), sizeof(entry));
            auto type = ELF64_R_TYPE(entry.r_info);
            if (type != R_AARCH64_JUMP_SLOT && type != R_AARCH64_GLOB_DAT) continue;
            const auto symbol = symbols + ELF64_R_SYM(entry.r_info) * sizeof(Elf64_Sym);
            if (!contains(symbol, sizeof(Elf64_Sym))) throw Error("game_imports", "游戏 ELF 符号不可读");
            Elf64_Sym value;
            std::memcpy(&value, reinterpret_cast<const void*>(symbol), sizeof(value));
            if (value.st_name >= stringBytes) throw Error("game_imports", "游戏 ELF 符号名超界");
            auto* name = reinterpret_cast<const char*>(strings + value.st_name);
            const auto* end = static_cast<const char*>(std::memchr(name, 0, stringBytes - value.st_name));
            const auto slot = base + entry.r_offset;
            if (!end || !contains(slot, sizeof(uintptr_t))) throw Error("game_imports", "游戏 ELF 导入槽不可读");
            result.push_back({std::string_view(name, end - name), reinterpret_cast<uintptr_t*>(slot)});
        }
    };
    append(jump, jumpBytes, jumpRela ? sizeof(Elf64_Rela) : sizeof(Elf64_Rel));
    append(rela, relaBytes, sizeof(Elf64_Rela));
    append(rel, relBytes, sizeof(Elf64_Rel));
    return result;
}

}
