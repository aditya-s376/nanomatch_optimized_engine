#pragma once

#include <cstdint>

#include "core/order.h"
#include "memory/arena_array.h"

namespace nm {

struct alignas(64) PriceLevel {
    Price price= 0;
    uint32_t active_count =0;
    uint64_t total_qty= 0;
    PriceLevel* next_active =nullptr;
    PriceLevel* prev_active = nullptr;
    bool linked = false;
    ArenaArray<Order> orders;
};

}  // namespace nm
