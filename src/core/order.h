#pragma once

#include "core/types.h"

namespace nm {

struct Order {
    OrderId id;
    Price price ;
    uint64_t seq;
    Qty qty ;
    Side side;
    bool is_active ;
};

static_assert(sizeof(Order)== 32);

}  // namespace nm
