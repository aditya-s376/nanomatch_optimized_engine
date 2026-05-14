#pragma once

#include <cstdint>

namespace nm {
using OrderId = uint64_t;
using Price= int64_t;
using Qty = uint32_t;

inline constexpr Price MAX_PRICE_TICKS= 200'000;
inline constexpr uint32_t LEVEL_CAPACITY = 4096;

enum class Side :uint8_t { Buy,Sell };
enum class OrderType : uint8_t {Limit, Market};

struct OrderRequest {
    OrderId id;
    Price price;
    Qty qty;
    Side side;
    OrderType type;
};

struct Trade {
    OrderId buy_id;
    OrderId sell_id;
    Price price;
    Qty qty;

    friend constexpr bool operator==(const Trade&, const Trade&) = default;
};

enum class RejectReason : uint8_t {
    None,
    InvalidPrice,
    ZeroQty,
    DuplicateId,
    LevelFull
};

struct SubmitResult {
    Qty filled= 0;
    Qty rested =0;
    RejectReason reject= RejectReason::None;
};

enum class EventType : uint8_t {Add, Market, Cancel, End};

struct OrderEvent {
    OrderId id;
    Price price;
    Qty qty;
    Side side;
    EventType type;
};

constexpr Side opposite(Side x) noexcept {
    return x == Side::Buy ? Side::Sell :Side::Buy;
}
}
