#include "ItemStackResponse.h"
#include "InventoryWire.h"
#include "infinite_rust.h"
#include <cassert>

namespace infinite::net {

std::optional<ItemStackResponse> readItemStackResponse(std::string_view body, int32_t request,
    const std::array<StackAddress, 2>& addresses) {
    assert(request != 0 && addresses[0] != addresses[1]);
    const IrStackAddress addr0{static_cast<uint8_t>(addresses[0].container), addresses[0].slot};
    const IrStackAddress addr1{static_cast<uint8_t>(addresses[1].container), addresses[1].slot};
    IrItemStackResponse raw{};
    IrError err{};
    if (!ir_item_stack_response_parse(reinterpret_cast<const uint8_t*>(body.data()), body.size(),
                                      request, addr0, addr1, &raw, &err))
        throw Error(err.code, err.message);
    if (raw.status == IR_STACK_NONE) return std::nullopt;
    ItemStackResponse result{};
    if (raw.status == IR_STACK_ACCEPTED) result.status = ItemStackResponse::Status::Accepted;
    else if (raw.status == IR_STACK_REJECTED) result.status = ItemStackResponse::Status::Rejected;
    else result.status = ItemStackResponse::Status::Uncertain;
    result.stacks[0] = {raw.stacks[0].id, raw.stacks[0].count};
    result.stacks[1] = {raw.stacks[1].id, raw.stacks[1].count};
    return result;
}

}
