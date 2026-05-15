#pragma once

#include <concepts>
#include <cstddef>
#include <optional>
#include "core/types.h"

namespace nm {
struct NullTradeSink {
    void operator()(const Trade&) const noexcept {}
};

template <class B>
concept OrderBookLike = requires(
    B b, const B cb, const OrderRequest& r, OrderId id, Side s, Price p,
    NullTradeSink sink) {
    { b.submit(r, sink) } -> std::same_as<SubmitResult>;
    { b.cancel(id) }-> std::same_as<bool>;
    { b.clear() } -> std::same_as<void>;
    { cb.best_bid() } -> std::same_as<std::optional<Price>>;
    { cb.best_ask() }-> std::same_as<std::optional<Price>>;
    { cb.depth_at(s, p) } -> std::same_as<uint64_t>;
    { cb.order_count() }-> std::same_as<std::size_t>;
    { cb.level_count(s) } -> std::same_as<std::size_t>;
};
}  // namespace nm
