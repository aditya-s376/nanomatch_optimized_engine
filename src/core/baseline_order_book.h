#pragma once

#include <algorithm>
#include <deque>
#include <functional>
#include <map>
#include <unordered_map>
#include <utility>

#include "core/book_concept.h"
#include "core/types.h"

namespace nm {
class BaselineOrderBook {
public:
    template <class Sink>
    SubmitResult submit(const OrderRequest& r, Sink&& on_trade) {
        SubmitResult result;
        if (r.qty== 0) {
            result.reject = RejectReason::ZeroQty;
            return result;
        }
        if (r.price <= 0 || r.price>= MAX_PRICE_TICKS) {
            result.reject = RejectReason::InvalidPrice;
            return result;
        }
        if (index_.contains(r.id)) {
            result.reject = RejectReason::DuplicateId;
            return result;
        }

        Qty rem= r.qty;
        if (r.side== Side::Buy) {
            match_levels(asks_, r, rem, on_trade,
                         [&r](Price price) { return price <= r.price; });
        } else {
            match_levels(bids_, r, rem, on_trade,
                         [&r](Price price) { return price >= r.price; });
        }

        result.filled= r.qty - rem;
        if (r.type == OrderType::Limit && rem> 0) {
            if (r.side == Side::Buy) {
                bids_[r.price].push_back({r.id, rem});
            } else {
                asks_[r.price].push_back({r.id, rem});
            }
            index_.emplace(r.id, std::pair{r.side, r.price});
            result.rested =rem;
        }
        return result;
    }

    bool cancel(OrderId id);
    void clear();
    std::optional<Price> best_bid() const;
    std::optional<Price> best_ask() const;
    uint64_t depth_at(Side side, Price price) const;
    std::size_t order_count() const;
    std::size_t level_count(Side side) const;

private:
    struct RestingOrder {
        OrderId id;
        Qty qty;
    };

    using BidLevels = std::map<Price, std::deque<RestingOrder>, std::greater<Price>>;
    using AskLevels = std::map<Price, std::deque<RestingOrder>>;

    template <class Levels, class Sink, class Crosses>
    void match_levels(Levels& levels, const OrderRequest& x, Qty& rem,
                      Sink& on_trade, Crosses crosses) {
        auto lev = levels.begin();
        while (lev != levels.end() && rem > 0 && crosses(lev->first)) {
            auto& orders = lev->second;
            while (!orders.empty() && rem > 0) {
                auto& resting = orders.front();
                const Qty fill= std::min(rem, resting.qty);
                const Trade tr = x.side == Side::Buy
                    ? Trade{x.id, resting.id, lev->first, fill}
                    : Trade{resting.id, x.id, lev->first, fill};
                on_trade(tr);

                rem -= fill;
                resting.qty-= fill;
                if (resting.qty == 0) {
                    index_.erase(resting.id);
                    orders.pop_front();
                }
            }

            if (orders.empty()) {
                lev = levels.erase(lev);
            } else {
                break;
            }
        }
    }

    BidLevels bids_;
    AskLevels asks_;
    std::unordered_map<OrderId, std::pair<Side, Price>> index_;
};

static_assert(OrderBookLike<BaselineOrderBook>);
}  // namespace nm
