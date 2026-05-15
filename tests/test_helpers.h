#pragma once

#include <vector>

#include "core/types.h"

namespace nm::test {
struct TradeRecorder {
    std::vector<Trade> trades;

    void operator()(const Trade& trade) { trades.push_back(trade); }
};
}  // namespace nm::test
