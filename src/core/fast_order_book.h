#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

#include "core/price_level.h"
#include "core/types.h"
#include "memory/arena_allocator.h"

namespace nm {

struct FastBookConfig {
    std::size_t arena_bytes= 256ull << 20;
    bool prefault =false;
};

struct FastOrderBookTestAccess;

class FastOrderBook {
public:
    explicit FastOrderBook(FastBookConfig cfg = {});

    template <class Sink>
    SubmitResult submit(const OrderRequest& r, Sink&& on_trade);

    bool cancel(OrderId id);
    void clear();
    std::optional<Price> best_bid() const;
    std::optional<Price> best_ask() const;
    uint64_t depth_at(Side s, Price p) const;
    std::size_t order_count() const;
    std::size_t level_count(Side s) const;

    uint32_t level_slots_used(Side s, Price p) const;
    std::vector<Price> active_prices(Side s) const;

private:
    PriceLevel* get_or_create(Side side, Price price);
    void link(Side side, PriceLevel* level);
    void unlink(Side side, PriceLevel* level);

    friend struct FastOrderBookTestAccess;

    ArenaAllocator arena_;
    PriceLevel** bid_levels_ = nullptr;
    PriceLevel** ask_levels_ = nullptr;
    PriceLevel* best_bid_ = nullptr;
    PriceLevel* best_ask_ = nullptr;
    std::unordered_map<OrderId, Order*> order_index_;
    uint64_t next_seq_ = 0;
    std::size_t live_orders_ = 0;
    std::size_t bid_level_count_ = 0;
    std::size_t ask_level_count_ = 0;
};

template <class Sink>
SubmitResult FastOrderBook::submit(const OrderRequest& r, Sink&& on_trade) {
    if (r.qty == 0) {
        return {0, 0, RejectReason::ZeroQty};
    }
    if (r.price <= 0 || r.price >= MAX_PRICE_TICKS) {
        return {0, 0, RejectReason::InvalidPrice};
    }
    if (order_index_.contains(r.id)) {
        return {0, 0, RejectReason::DuplicateId};
    }

    Qty rem= r.qty;
    PriceLevel* lev = r.side == Side::Buy ? best_ask_ : best_bid_;
    while (rem > 0 && lev != nullptr &&
           (r.side == Side::Buy ? lev->price <= r.price
                                : lev->price >= r.price)) {
        std::uint32_t i = lev->orders.head();
        const std::uint32_t sz = lev->orders.size();
        while (rem > 0 && i < sz) {
            Order& ord = lev->orders[i];
            if (!ord.is_active) {
                ++i;
                continue;
            }

            const Qty f = std::min(rem, ord.qty);
            if (r.side == Side::Buy) {
                on_trade(Trade{r.id, ord.id, lev->price, f});
            } else {
                on_trade(Trade{ord.id, r.id, lev->price, f});
            }
            ord.qty -= f;
            rem -= f;
            lev->total_qty -= f;
            if (ord.qty == 0) {
                ord.is_active = false;
                --lev->active_count;
                --live_orders_;
                order_index_.erase(ord.id);
                ++i;
            }
        }

        while (i < sz && !lev->orders[i].is_active) {
            ++i;
        }
        lev->orders.set_head(i);

        PriceLevel* nxt = lev->next_active;
        if (lev->active_count == 0) {
            unlink(opposite(r.side), lev);
        }
        lev = nxt;
    }

    const Qty fin = r.qty - rem;
    if (r.type == OrderType::Limit && rem > 0) {
        PriceLevel* rest_lev = get_or_create(r.side, r.price);
        const Order ord{r.id, r.price, next_seq_++, rem, r.side, true};
        Order* pord = rest_lev->orders.push_back(ord);
        if (pord == nullptr) {
            return {fin, 0, RejectReason::LevelFull};
        }
        ++rest_lev->active_count;
        rest_lev->total_qty += rem;
        if (!rest_lev->linked) {
            link(r.side, rest_lev);
        }
        order_index_.emplace(r.id, pord);
        ++live_orders_;
        return {fin, rem, RejectReason::None};
    }

    return {fin, 0, RejectReason::None};
}

}  // namespace nm
