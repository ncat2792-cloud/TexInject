#include "BuildingRpc.h"
#include "core/Json.h"
#include "infinite_rust.h"

namespace infinite::net {
namespace {

std::string copyBytes(const IrBytes& value) {
    if (!value.ptr || value.len == 0) return {};
    return std::string(reinterpret_cast<const char*>(value.ptr), value.len);
}

}

std::string buildingCommand(int64_t player, std::string_view command, std::string_view uuid) {
    IrBytes encoded{};
    IrError err{};
    if (!ir_building_rpc_encode(player, reinterpret_cast<const uint8_t*>(command.data()), command.size(),
                                reinterpret_cast<const uint8_t*>(uuid.data()), uuid.size(), &encoded, &err))
        throw Error(err.code, err.message);
    struct Guard {
        IrBytes bytes;
        ~Guard() { ir_bytes_free(bytes); }
    } guard{encoded};
    return copyBytes(encoded);
}

std::optional<BuildingReply> readBuildingReply(std::string_view body) {
    struct Guard {
        IrBuildingReply raw{};
        ~Guard() { ir_building_reply_free(&raw); }
    } guard;
    IrError err{};
    if (!ir_building_rpc_parse_reply(reinterpret_cast<const uint8_t*>(body.data()), body.size(), &guard.raw, &err))
        throw Error(err.code, err.message);
    if (guard.raw.kind == IR_BUILDING_REPLY_NONE) return std::nullopt;
    BuildingReply reply;
    if (guard.raw.kind == IR_BUILDING_REPLY_EXECUTED) reply.kind = BuildingReply::Kind::Executed;
    else if (guard.raw.kind == IR_BUILDING_REPLY_OUTPUT) reply.kind = BuildingReply::Kind::Output;
    else reply.kind = BuildingReply::Kind::Unavailable;
    reply.success = guard.raw.success;
    reply.uuid = copyBytes(guard.raw.uuid);
    reply.reason = copyBytes(guard.raw.reason);
    return reply;
}

}
