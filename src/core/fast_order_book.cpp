#include "core/fast_order_book.h"

#include <algorithm>
#include <cassert>

namespace nm {

FastOrderBook::FastOrderBook(FastBookConfig cfg)
    : arena_(cfg.arena_bytes, cfg.prefault) {
    bid_levels_ = arena_.allocate_array<PriceLevel*>(MAX_PRICE_TICKS);
    ask_levels_ = arena_.allocate_array<PriceLevel*>(MAX_PRICE_TICKS);
    std::fill_n(bid_levels_, MAX_PRICE_TICKS, nullptr);
    std::fill_n(ask_levels_, MAX_PRICE_TICKS, nullptr);
    order_index_.reserve(1 << 16);
}

PriceLevel* FastOrderBook::get_or_create(Side side, Price price) {
    assert(price > 0 && price < MAX_PRICE_TICKS);
    PriceLevel** levs=
        side == Side::Buy ? bid_levels_ : ask_levels_;
    PriceLevel*& lev = levs[price];
    if (lev == nullptr) {
        PriceLevel* x = arena_.create<PriceLevel>();
        x->price = price;
        x->orders.init(arena_, LEVEL_CAPACITY);
        lev = x;
    }
    return lev;
}

void FastOrderBook::link(Side side, PriceLevel* level) {
    if (level->linked) {
        return;
    }

    PriceLevel*& head = side == Side::Buy ? best_bid_ : best_ask_;
    std::size_t& cnt=
        side == Side::Buy ? bid_level_count_ : ask_level_count_;
    const bool better =
        head != nullptr &&
        (side == Side::Buy ? level->price > head->price
                           : level->price < head->price);

    if (head == nullptr || better) {
        level->next_active = head;
        if (head != nullptr) {
            head->prev_active = level;
        }
        head = level;
    } else {
        PriceLevel* near = nullptr;
        if (side == Side::Sell) {
            for (Price p = level->price - 1;
                 p >= head->price; --p) {
                PriceLevel* cand = ask_levels_[p];
                if (cand != nullptr && cand->linked) {
                    near = cand;
                    break;
                }
            }
        } else {
            for (Price p = level->price + 1;
                 p <= head->price; ++p) {
                PriceLevel* cand = bid_levels_[p];
                if (cand != nullptr && cand->linked) {
                    near = cand;
                    break;
                }
            }
        }

        assert(near != nullptr);
        level->prev_active = near;
        level->next_active = near->next_active;
        if (near->next_active != nullptr) {
            near->next_active->prev_active = level;
        }
        near->next_active = level;
    }

    level->linked = true;
    ++cnt;
}

void FastOrderBook::unlink(Side side, PriceLevel* level) {
    assert(level->linked);
    assert(level->active_count == 0);

    PriceLevel*& head = side == Side::Buy ? best_bid_ : best_ask_;
    std::size_t& count =
        side == Side::Buy ? bid_level_count_ : ask_level_count_;
    if (level->prev_active != nullptr) {
        level->prev_active->next_active = level->next_active;
    } else {
        head = level->next_active;
    }
    if (level->next_active != nullptr) {
        level->next_active->prev_active = level->prev_active;
    }

    level->next_active = nullptr;
    level->prev_active = nullptr;
    level->linked = false;
    level->orders.reset();
    --count;
}

bool FastOrderBook::cancel(OrderId id) {
    const auto it = order_index_.find(id);
    if (it == order_index_.end()) {
        return false;
    }

    Order* ord = it->second;
    PriceLevel** levs=
        ord->side == Side::Buy ? bid_levels_ : ask_levels_;
    PriceLevel* lev = levs[ord->price];
    ord->is_active = false;
    lev->total_qty -= ord->qty;
    --lev->active_count;
    --live_orders_;
    order_index_.erase(it);
    if (lev->active_count == 0) {
        unlink(ord->side, lev);
    }
    return true;
}

void FastOrderBook::clear() {
    arena_.reset();
    bid_levels_ = arena_.allocate_array<PriceLevel*>(MAX_PRICE_TICKS);
    ask_levels_ = arena_.allocate_array<PriceLevel*>(MAX_PRICE_TICKS);
    std::fill_n(bid_levels_, MAX_PRICE_TICKS, nullptr);
    std::fill_n(ask_levels_, MAX_PRICE_TICKS, nullptr);
    best_bid_ = nullptr;
    best_ask_ = nullptr;
    next_seq_ = 0;
    live_orders_ = 0;
    bid_level_count_ = 0;
    ask_level_count_ = 0;
    order_index_.clear();
}

std::optional<Price> FastOrderBook::best_bid() const {
    if (best_bid_ == nullptr) {
        return std::nullopt;
    }
    return best_bid_->price;
}

std::optional<Price> FastOrderBook::best_ask() const {
    if (best_ask_ == nullptr) {
        return std::nullopt;
    }
    return best_ask_->price;
}

uint64_t FastOrderBook::depth_at(Side side, Price price) const {
    if (price <= 0 || price >= MAX_PRICE_TICKS) {
        return 0;
    }
    const PriceLevel* lev =
        side == Side::Buy ? bid_levels_[price] : ask_levels_[price];
    return lev != nullptr && lev->linked ? lev->total_qty : 0;
}

std::size_t FastOrderBook::order_count() const {
    return live_orders_;
}

std::size_t FastOrderBook::level_count(Side side) const {
    return side == Side::Buy ? bid_level_count_ : ask_level_count_;
}

uint32_t FastOrderBook::level_slots_used(Side side, Price price) const {
    if (price <= 0 || price >= MAX_PRICE_TICKS) {
        return 0;
    }
    const PriceLevel* lev =
        side == Side::Buy ? bid_levels_[price] : ask_levels_[price];
    return lev == nullptr ? 0 : lev->orders.size();
}

std::vector<Price> FastOrderBook::active_prices(Side side) const {
    std::vector<Price> fin;
    const PriceLevel* lev =
        side == Side::Buy ? best_bid_ : best_ask_;
    while (lev != nullptr) {
        fin.push_back(lev->price);
        lev = lev->next_active;
    }
    return fin;
}

}  // namespace nm
