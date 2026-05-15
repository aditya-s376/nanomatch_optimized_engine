#pragma once

#include <cstdint>

#include "core/types.h"

namespace nm {
struct TradeChecksum {
    uint64_t h = 0xcbf29ce484222325ULL;
    uint64_t trades = 0;
    uint64_t qty = 0;

    void mix(uint64_t x) noexcept { h= (h ^ x) * 0x100000001b3ULL; }

    void operator()(const Trade& x) noexcept {
        mix(x.buy_id);
        mix(x.sell_id);
        mix(static_cast<uint64_t>(x.price));
        mix(x.qty);
        ++trades;
        qty += x.qty;
    }
};
}  // namespace nm
