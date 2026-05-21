#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <random>
#include <set>
#include <unordered_set>
#include <vector>

#include "core/fast_order_book.h"
#include "test_helpers.h"

TEST(FastOrderBookFastOnly, LevelSlotsResetAfterFillAndCancel) {
    auto book = std::make_unique<nm::FastOrderBook>(
        nm::FastBookConfig{.arena_bytes = 64ull << 20, .prefault = false});
    nm::test::TradeRecorder trades;

    book->submit({1, 100, 1, nm::Side::Sell, nm::OrderType::Limit}, trades);
    EXPECT_EQ(book->level_slots_used(nm::Side::Sell, 100), 1U);
    book->submit({2, 100, 1, nm::Side::Buy, nm::OrderType::Market}, trades);
    EXPECT_EQ(book->level_slots_used(nm::Side::Sell, 100), 0U);
    EXPECT_EQ(book->level_count(nm::Side::Sell), 0U);

    book->submit({3, 100, 1, nm::Side::Sell, nm::OrderType::Limit}, trades);
    EXPECT_EQ(book->level_slots_used(nm::Side::Sell, 100), 1U);
    ASSERT_TRUE(book->cancel(3));
    EXPECT_EQ(book->level_slots_used(nm::Side::Sell, 100), 0U);
}

TEST(FastOrderBookFastOnly, CancelledFrontOrdersAreSkippedInFifoOrder) {
    auto book = std::make_unique<nm::FastOrderBook>(
        nm::FastBookConfig{.arena_bytes = 64ull << 20, .prefault = false});
    nm::test::TradeRecorder trades;

    for (nm::OrderId id = 1; id <= 5; ++id) {
        book->submit({id, 100, 1, nm::Side::Sell, nm::OrderType::Limit}, trades);
    }
    ASSERT_TRUE(book->cancel(1));
    ASSERT_TRUE(book->cancel(2));
    ASSERT_TRUE(book->cancel(3));

    const auto result =
        book->submit({6, 100, 1, nm::Side::Buy, nm::OrderType::Market}, trades);

    EXPECT_EQ(result.filled, 1U);
    ASSERT_EQ(trades.trades.size(), 1U);
    EXPECT_EQ(trades.trades.front(), (nm::Trade{6, 4, 100, 1}));
}

TEST(FastOrderBookFastOnly, FullPriceLevelRejectsWithoutChangingBook) {
    auto book = std::make_unique<nm::FastOrderBook>(
        nm::FastBookConfig{.arena_bytes = 64ull << 20, .prefault = false});
    nm::test::TradeRecorder trades;

    for (nm::OrderId id = 1; id <= nm::LEVEL_CAPACITY; ++id) {
        const auto result =
            book->submit({id, 90, 1, nm::Side::Buy, nm::OrderType::Limit}, trades);
        ASSERT_EQ(result.reject, nm::RejectReason::None);
    }

    const auto rejected = book->submit(
        {nm::LEVEL_CAPACITY + 1, 90, 1, nm::Side::Buy, nm::OrderType::Limit},
        trades);
    EXPECT_EQ(rejected.filled, 0U);
    EXPECT_EQ(rejected.rested, 0U);
    EXPECT_EQ(rejected.reject, nm::RejectReason::LevelFull);
    EXPECT_EQ(book->order_count(), nm::LEVEL_CAPACITY);
    EXPECT_EQ(book->depth_at(nm::Side::Buy, 90), nm::LEVEL_CAPACITY);
    EXPECT_EQ(book->level_count(nm::Side::Buy), 1U);
}

TEST(FastOrderBookFastOnly, RandomAddsAndCancelsKeepActivePricesSorted) {
    auto book = std::make_unique<nm::FastOrderBook>(
        nm::FastBookConfig{.arena_bytes = 64ull << 20, .prefault = false});
    nm::test::TradeRecorder trades;
    std::mt19937_64 random(7);
    std::uniform_int_distribution<nm::Price> prices(9950, 10050);
    std::uniform_int_distribution<nm::Qty> quantities(1, 10);

    struct AddedOrder {
        nm::OrderId id;
        nm::Price price;
    };
    std::vector<AddedOrder> orders;
    orders.reserve(600);
    for (nm::OrderId id = 1; id <= 600; ++id) {
        const nm::Price price = prices(random);
        const auto result = book->submit(
            {id, price, quantities(random), nm::Side::Buy, nm::OrderType::Limit},
            trades);
        ASSERT_EQ(result.reject, nm::RejectReason::None);
        orders.push_back({id, price});
    }

    std::shuffle(orders.begin(), orders.end(), random);
    constexpr std::size_t CANCEL_COUNT = 300;
    std::unordered_set<nm::OrderId> cancelled;
    for (std::size_t i = 0; i < CANCEL_COUNT; ++i) {
        ASSERT_TRUE(book->cancel(orders[i].id));
        cancelled.insert(orders[i].id);
    }

    std::set<nm::Price, std::greater<>> expected_prices;
    for (const AddedOrder& order : orders) {
        if (!cancelled.contains(order.id)) {
            expected_prices.insert(order.price);
        }
    }
    const std::vector<nm::Price> expected(expected_prices.begin(),
                                          expected_prices.end());
    EXPECT_EQ(book->active_prices(nm::Side::Buy), expected);
    EXPECT_EQ(book->level_count(nm::Side::Buy), expected.size());
    EXPECT_EQ(book->order_count(), orders.size() - CANCEL_COUNT);
}
