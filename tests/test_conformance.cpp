#include <gtest/gtest.h>

#include <memory>
#include <type_traits>

#include "core/baseline_order_book.h"
#include "core/fast_order_book.h"
#include "test_helpers.h"

using Engines = ::testing::Types<nm::BaselineOrderBook, nm::FastOrderBook>;

template <class B>
std::unique_ptr<B> make_book() {
    if constexpr (std::is_same_v<B, nm::FastOrderBook>) {
        return std::make_unique<B>(
            nm::FastBookConfig{.arena_bytes = 64ull << 20, .prefault = false});
    } else {
        return std::make_unique<B>();
    }
}

template <class Book>
class OrderBookConformance : public ::testing::Test {
protected:
    using BookType = Book;

    std::unique_ptr<BookType> book = make_book<BookType>();
    nm::test::TradeRecorder trades;

    nm::SubmitResult limit(nm::OrderId id, nm::Side side, nm::Price price, nm::Qty qty) {
        return book->submit(
            nm::OrderRequest{id, price, qty, side, nm::OrderType::Limit}, trades);
    }

    nm::SubmitResult market(nm::OrderId id, nm::Side side, nm::Price cap, nm::Qty qty) {
        return book->submit(
            nm::OrderRequest{id, cap, qty, side, nm::OrderType::Market}, trades);
    }
};

TYPED_TEST_SUITE(OrderBookConformance, Engines);

TYPED_TEST(OrderBookConformance, EmptyBookHasNoQuotesOrOrders) {
    EXPECT_FALSE(this->book->best_bid().has_value());
    EXPECT_FALSE(this->book->best_ask().has_value());
    EXPECT_EQ(this->book->order_count(), 0U);
    EXPECT_EQ(this->book->level_count(nm::Side::Buy), 0U);
    EXPECT_EQ(this->book->level_count(nm::Side::Sell), 0U);
}

TYPED_TEST(OrderBookConformance, AddingOrdersSetsBestQuotes) {
    this->limit(1, nm::Side::Buy, 99, 2);
    this->limit(2, nm::Side::Sell, 101, 3);

    EXPECT_EQ(this->book->best_bid(), 99);
    EXPECT_EQ(this->book->best_ask(), 101);
}

TYPED_TEST(OrderBookConformance, BestQuotesUseBestPrices) {
    this->limit(1, nm::Side::Buy, 99, 1);
    this->limit(2, nm::Side::Buy, 103, 1);
    this->limit(3, nm::Side::Buy, 101, 1);
    this->limit(4, nm::Side::Sell, 110, 1);
    this->limit(5, nm::Side::Sell, 105, 1);
    this->limit(6, nm::Side::Sell, 108, 1);

    EXPECT_EQ(this->book->best_bid(), 103);
    EXPECT_EQ(this->book->best_ask(), 105);
}

TYPED_TEST(OrderBookConformance, NonCrossingLimitsRestAndDepthSums) {
    const auto first = this->limit(1, nm::Side::Buy, 100, 3);
    const auto second = this->limit(2, nm::Side::Buy, 100, 4);
    this->limit(3, nm::Side::Sell, 110, 2);

    EXPECT_EQ(first.filled, 0U);
    EXPECT_EQ(second.filled, 0U);
    EXPECT_TRUE(this->trades.trades.empty());
    EXPECT_EQ(this->book->depth_at(nm::Side::Buy, 100), 7U);
}

TYPED_TEST(OrderBookConformance, CrossingBuyTradesAtRestingAskPrice) {
    this->limit(1, nm::Side::Sell, 100, 2);
    const auto result = this->limit(2, nm::Side::Buy, 105, 2);

    ASSERT_EQ(result.filled, 2U);
    ASSERT_EQ(this->trades.trades.size(), 1U);
    EXPECT_EQ(this->trades.trades.front(), (nm::Trade{2, 1, 100, 2}));
}

TYPED_TEST(OrderBookConformance, SameLevelOrdersFillInFifoOrder) {
    this->limit(1, nm::Side::Sell, 100, 2);
    this->limit(2, nm::Side::Sell, 100, 2);
    this->limit(3, nm::Side::Buy, 100, 2);

    ASSERT_EQ(this->trades.trades.size(), 1U);
    EXPECT_EQ(this->trades.trades.front().sell_id, 1U);
    EXPECT_EQ(this->book->depth_at(nm::Side::Sell, 100), 2U);
}

TYPED_TEST(OrderBookConformance, PartialFillLeavesRestingOrderCancellable) {
    this->limit(1, nm::Side::Sell, 100, 10);
    const auto result = this->market(2, nm::Side::Buy, 100, 4);

    EXPECT_EQ(result.filled, 4U);
    EXPECT_EQ(this->book->depth_at(nm::Side::Sell, 100), 6U);
    EXPECT_TRUE(this->book->cancel(1));
    EXPECT_EQ(this->book->depth_at(nm::Side::Sell, 100), 0U);
    EXPECT_EQ(this->book->order_count(), 0U);
}

TYPED_TEST(OrderBookConformance, PartialLimitAggressorRestsRemainder) {
    this->limit(1, nm::Side::Sell, 100, 3);
    const auto result = this->limit(2, nm::Side::Buy, 105, 7);

    EXPECT_EQ(result.filled, 3U);
    EXPECT_EQ(result.rested, 4U);
    EXPECT_EQ(this->book->depth_at(nm::Side::Buy, 105), 4U);
    EXPECT_EQ(this->book->best_bid(), 105);
    EXPECT_FALSE(this->book->best_ask().has_value());
}

TYPED_TEST(OrderBookConformance, MarketRemainderIsDiscarded) {
    this->limit(1, nm::Side::Buy, 90, 1);
    this->limit(2, nm::Side::Sell, 100, 2);
    const auto result = this->market(3, nm::Side::Buy, 100, 5);

    EXPECT_EQ(result.filled, 2U);
    EXPECT_EQ(result.rested, 0U);
    EXPECT_EQ(this->book->depth_at(nm::Side::Buy, 90), 1U);
    EXPECT_EQ(this->book->depth_at(nm::Side::Buy, 100), 0U);
    EXPECT_EQ(this->book->order_count(), 1U);
}

TYPED_TEST(OrderBookConformance, MarketOrderRespectsPriceCap) {
    this->limit(1, nm::Side::Sell, 100, 2);
    this->limit(2, nm::Side::Sell, 110, 3);
    const auto result = this->market(3, nm::Side::Buy, 105, 5);

    EXPECT_EQ(result.filled, 2U);
    ASSERT_EQ(this->trades.trades.size(), 1U);
    EXPECT_EQ(this->trades.trades.front().sell_id, 1U);
    EXPECT_EQ(this->book->depth_at(nm::Side::Sell, 110), 3U);
    EXPECT_EQ(this->book->depth_at(nm::Side::Sell, 100), 0U);
}

TYPED_TEST(OrderBookConformance, SweepsMultipleLevelsInPriceOrder) {
    this->limit(1, nm::Side::Sell, 103, 1);
    this->limit(2, nm::Side::Sell, 101, 1);
    this->limit(3, nm::Side::Sell, 102, 1);
    this->market(4, nm::Side::Buy, nm::MAX_PRICE_TICKS - 1, 3);

    ASSERT_EQ(this->trades.trades.size(), 3U);
    EXPECT_EQ(this->trades.trades[0].price, 101);
    EXPECT_EQ(this->trades.trades[1].price, 102);
    EXPECT_EQ(this->trades.trades[2].price, 103);

    this->book->clear();
    this->trades.trades.clear();
    this->limit(11, nm::Side::Buy, 101, 1);
    this->limit(13, nm::Side::Buy, 103, 1);
    this->limit(12, nm::Side::Buy, 102, 1);
    this->market(14, nm::Side::Sell, 1, 3);

    ASSERT_EQ(this->trades.trades.size(), 3U);
    EXPECT_EQ(this->trades.trades[0].price, 103);
    EXPECT_EQ(this->trades.trades[1].price, 102);
    EXPECT_EQ(this->trades.trades[2].price, 101);
}

TYPED_TEST(OrderBookConformance, CancelLiveOrderDropsDepthAndCount) {
    this->limit(1, nm::Side::Sell, 100, 4);

    EXPECT_TRUE(this->book->cancel(1));
    EXPECT_EQ(this->book->depth_at(nm::Side::Sell, 100), 0U);
    EXPECT_EQ(this->book->order_count(), 0U);
}

TYPED_TEST(OrderBookConformance, UnknownRepeatedAndFilledOrdersCannotBeCancelled) {
    EXPECT_FALSE(this->book->cancel(99));

    this->limit(1, nm::Side::Sell, 100, 1);
    EXPECT_TRUE(this->book->cancel(1));
    EXPECT_FALSE(this->book->cancel(1));

    this->limit(2, nm::Side::Sell, 100, 1);
    this->market(3, nm::Side::Buy, 100, 1);
    EXPECT_FALSE(this->book->cancel(2));
}

TYPED_TEST(OrderBookConformance, CancellingBestLevelAdvancesBestPrice) {
    this->limit(1, nm::Side::Sell, 100, 1);
    this->limit(2, nm::Side::Sell, 110, 2);

    EXPECT_TRUE(this->book->cancel(1));
    EXPECT_EQ(this->book->best_ask(), 110);
    EXPECT_EQ(this->book->level_count(nm::Side::Sell), 1U);
}

TYPED_TEST(OrderBookConformance, CancellingMiddleOrderPreservesFifo) {
    this->limit(1, nm::Side::Sell, 100, 1);
    this->limit(2, nm::Side::Sell, 100, 1);
    this->limit(3, nm::Side::Sell, 100, 1);
    EXPECT_TRUE(this->book->cancel(2));
    this->market(4, nm::Side::Buy, 100, 2);

    ASSERT_EQ(this->trades.trades.size(), 2U);
    EXPECT_EQ(this->trades.trades[0].sell_id, 1U);
    EXPECT_EQ(this->trades.trades[1].sell_id, 3U);
}

TYPED_TEST(OrderBookConformance, MatchingEmptiesLevelAndAllowsReadd) {
    this->limit(1, nm::Side::Sell, 100, 1);
    this->limit(2, nm::Side::Sell, 110, 1);
    this->market(3, nm::Side::Buy, 100, 1);

    EXPECT_EQ(this->book->best_ask(), 110);
    this->limit(4, nm::Side::Sell, 100, 1);
    EXPECT_EQ(this->book->best_ask(), 100);
    EXPECT_EQ(this->book->level_count(nm::Side::Sell), 2U);
}

TYPED_TEST(OrderBookConformance, SparseLevelsSweepInPriceOrder) {
    this->limit(1, nm::Side::Sell, 10000, 1);
    this->limit(2, nm::Side::Sell, 15000, 2);
    const auto result = this->market(3, nm::Side::Buy, 15000, 3);

    EXPECT_EQ(result.filled, 3U);
    ASSERT_EQ(this->trades.trades.size(), 2U);
    EXPECT_EQ(this->trades.trades[0].price, 10000);
    EXPECT_EQ(this->trades.trades[1].price, 15000);
}

TYPED_TEST(OrderBookConformance, RejectionsLeaveBookUnchanged) {
    this->limit(1, nm::Side::Buy, 99, 5);

    EXPECT_EQ(this->limit(2, nm::Side::Buy, 100, 0).reject, nm::RejectReason::ZeroQty);
    EXPECT_EQ(this->limit(3, nm::Side::Sell, 0, 1).reject, nm::RejectReason::InvalidPrice);
    EXPECT_EQ(this->limit(4, nm::Side::Sell, -1, 1).reject, nm::RejectReason::InvalidPrice);
    EXPECT_EQ(this->limit(5, nm::Side::Sell, nm::MAX_PRICE_TICKS, 1).reject,
              nm::RejectReason::InvalidPrice);
    EXPECT_EQ(this->limit(1, nm::Side::Sell, 110, 1).reject, nm::RejectReason::DuplicateId);

    EXPECT_TRUE(this->trades.trades.empty());
    EXPECT_EQ(this->book->best_bid(), 99);
    EXPECT_FALSE(this->book->best_ask().has_value());
    EXPECT_EQ(this->book->depth_at(nm::Side::Buy, 99), 5U);
    EXPECT_EQ(this->book->order_count(), 1U);
    EXPECT_EQ(this->book->level_count(nm::Side::Buy), 1U);
}

TYPED_TEST(OrderBookConformance, ClearEmptiesBookAndAllowsReuse) {
    this->limit(1, nm::Side::Buy, 90, 2);
    this->limit(2, nm::Side::Sell, 100, 3);
    this->book->clear();

    EXPECT_FALSE(this->book->best_bid().has_value());
    EXPECT_FALSE(this->book->best_ask().has_value());
    EXPECT_EQ(this->book->order_count(), 0U);
    EXPECT_EQ(this->book->level_count(nm::Side::Buy), 0U);
    EXPECT_EQ(this->book->level_count(nm::Side::Sell), 0U);

    this->limit(3, nm::Side::Sell, 100, 1);
    const auto result = this->limit(4, nm::Side::Buy, 100, 1);
    EXPECT_EQ(result.filled, 1U);
    ASSERT_EQ(this->trades.trades.size(), 1U);
    EXPECT_EQ(this->trades.trades.front().price, 100);
}
