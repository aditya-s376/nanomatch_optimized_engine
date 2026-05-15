#include "core/baseline_order_book.h"

#include <cassert>

namespace nm {
bool BaselineOrderBook::cancel(OrderId id) {
    const auto it = index_.find(id);
    if (it == index_.end()) {
        return false;
    }

    const auto [side, price] = it->second;
    const auto del_order = [id, price](auto& levels) {
        auto lev = levels.find(price);
        assert(lev != levels.end());
        const auto it2 = std::find_if(lev->second.begin(), lev->second.end(),
                                        [id](const RestingOrder& x) { return x.id == id; });
        assert(it2 != lev->second.end());
        lev->second.erase(it2);
        if (lev->second.empty()) {
            levels.erase(lev);
        }
    };

    if (side == Side::Buy) {
        del_order(bids_);
    } else {
        del_order(asks_);
    }
    index_.erase(it);
    return true;
}

void BaselineOrderBook::clear() {
    bids_.clear();
    asks_.clear();
    index_.clear();
}

std::optional<Price> BaselineOrderBook::best_bid() const {
    if (bids_.empty()) {
        return std::nullopt;
    }
    return bids_.begin()->first;
}

std::optional<Price> BaselineOrderBook::best_ask() const {
    if (asks_.empty()) {
        return std::nullopt;
    }
    return asks_.begin()->first;
}

uint64_t BaselineOrderBook::depth_at(Side side, Price price) const {
    const auto get_depth = [price](const auto& levels) {
        const auto lev = levels.find(price);
        if (lev == levels.end()) {
            return uint64_t{0};
        }

        uint64_t sum= 0;
        for (const auto& x : lev->second) {
            sum += x.qty;
        }
        return sum;
    };

    return side == Side::Buy ? get_depth(bids_) : get_depth(asks_);
}

std::size_t BaselineOrderBook::order_count() const {
    return index_.size();
}

std::size_t BaselineOrderBook::level_count(Side side) const {
    return side == Side::Buy ? bids_.size() : asks_.size();
}
}  // namespace nm
