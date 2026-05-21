#include <gtest/gtest.h>

#include <memory>
#include <vector>

#include "core/fast_order_book.h"
#include "test_helpers.h"

namespace nm {

struct FastOrderBookTestAccess {
    static PriceLevel* insert_order(FastOrderBook& book, Side side, Price price,
                                    OrderId id) {
        PriceLevel* level = book.get_or_create(side, price);
        const Order order{id, price, id, 1, side, true};
        if (level->orders.push_back(order) == nullptr) {
            return nullptr;
        }
        ++level->active_count;
        ++level->total_qty;
        book.link(side, level);
        return level;
    }

    static void unlink_empty_level(FastOrderBook& book, Side side,
                                   PriceLevel* level) {
        level->active_count = 0;
        level->total_qty = 0;
        book.unlink(side, level);
    }

    static PriceLevel* get_or_create(FastOrderBook& book, Side side,
                                     Price price) {
        return book.get_or_create(side, price);
    }

    static bool tombstone_order(FastOrderBook& book, OrderId id) {
        const auto indexed = book.order_index_.find(id);
        if (indexed == book.order_index_.end()) {
            return false;
        }

        Order* order = indexed->second;
        PriceLevel** side_levels =
            order->side == Side::Buy ? book.bid_levels_ : book.ask_levels_;
        PriceLevel* level = side_levels[order->price];
        order->is_active = false;
        --level->active_count;
        level->total_qty -= order->qty;
        --book.live_orders_;
        book.order_index_.erase(indexed);
        return true;
    }

    static std::uint32_t head(const FastOrderBook& book, Side side,
                              Price price) {
        PriceLevel** side_levels =
            side == Side::Buy ? book.bid_levels_ : book.ask_levels_;
        return side_levels[price]->orders.head();
    }
};

}  // namespace nm

TEST(FastOrderBook, ActivePricesStaySortedForBothSides) {
    nm::FastBookConfig config{16U << 20, false};
    auto book = std::make_unique<nm::FastOrderBook>(config);
    const std::vector<nm::Price> insertion_order{
        177, 1, 99, nm::MAX_PRICE_TICKS - 1, 23};

    nm::OrderId id = 1;
    for (const nm::Side side : {nm::Side::Sell, nm::Side::Buy}) {
        for (const nm::Price price : insertion_order) {
            ASSERT_NE(nm::FastOrderBookTestAccess::insert_order(
                          *book, side, price, id++),
                      nullptr);
        }
    }

    EXPECT_EQ(book->active_prices(nm::Side::Sell),
              (std::vector<nm::Price>{1, 23, 99, 177,
                                      nm::MAX_PRICE_TICKS - 1}));
    EXPECT_EQ(book->active_prices(nm::Side::Buy),
              (std::vector<nm::Price>{nm::MAX_PRICE_TICKS - 1, 177, 99, 23, 1}));
}

TEST(FastOrderBook, EmptyLevelUnlinksAndIsReused) {
    nm::FastBookConfig config{8U << 20, false};
    auto book = std::make_unique<nm::FastOrderBook>(config);
    auto* level = nm::FastOrderBookTestAccess::insert_order(
        *book, nm::Side::Sell, 50, 1);
    ASSERT_NE(level, nullptr);
    EXPECT_EQ(book->level_slots_used(nm::Side::Sell, 50), 1U);

    nm::FastOrderBookTestAccess::unlink_empty_level(*book, nm::Side::Sell,
                                                     level);

    EXPECT_TRUE(book->active_prices(nm::Side::Sell).empty());
    EXPECT_EQ(book->level_slots_used(nm::Side::Sell, 50), 0U);
    EXPECT_EQ(nm::FastOrderBookTestAccess::get_or_create(
                  *book, nm::Side::Sell, 50),
              level);
}

TEST(FastOrderBook, CrossingBuyMatchesAtAskPriceInFifoOrder) {
    nm::FastBookConfig config{8U << 20, false};
    auto book = std::make_unique<nm::FastOrderBook>(config);
    nm::test::TradeRecorder trades;

    book->submit({1, 100, 2, nm::Side::Sell, nm::OrderType::Limit}, trades);
    book->submit({2, 100, 3, nm::Side::Sell, nm::OrderType::Limit}, trades);
    book->submit({3, 101, 2, nm::Side::Sell, nm::OrderType::Limit}, trades);
    const auto result =
        book->submit({4, 100, 4, nm::Side::Buy, nm::OrderType::Limit}, trades);

    EXPECT_EQ(result.filled, 4U);
    EXPECT_EQ(result.rested, 0U);
    EXPECT_EQ(result.reject, nm::RejectReason::None);
    EXPECT_EQ(trades.trades,
              (std::vector<nm::Trade>{{4, 1, 100, 2}, {4, 2, 100, 2}}));
    EXPECT_EQ(book->level_slots_used(nm::Side::Sell, 100), 2U);
}

TEST(FastOrderBook, CrossingSellMatchesHighestBidFirst) {
    nm::FastBookConfig config{8U << 20, false};
    auto book = std::make_unique<nm::FastOrderBook>(config);
    nm::test::TradeRecorder trades;

    book->submit({10, 101, 1, nm::Side::Buy, nm::OrderType::Limit}, trades);
    book->submit({11, 100, 3, nm::Side::Buy, nm::OrderType::Limit}, trades);
    const auto result =
        book->submit({12, 100, 3, nm::Side::Sell, nm::OrderType::Market}, trades);

    EXPECT_EQ(result.filled, 3U);
    EXPECT_EQ(result.rested, 0U);
    EXPECT_EQ(trades.trades,
              (std::vector<nm::Trade>{{10, 12, 101, 1}, {11, 12, 100, 2}}));
}

TEST(FastOrderBook, LimitRemainderRestsAfterMatching) {
    nm::FastBookConfig config{8U << 20, false};
    auto book = std::make_unique<nm::FastOrderBook>(config);
    nm::test::TradeRecorder trades;

    book->submit({1, 100, 2, nm::Side::Sell, nm::OrderType::Limit}, trades);
    const auto result =
        book->submit({2, 100, 5, nm::Side::Buy, nm::OrderType::Limit}, trades);

    EXPECT_EQ(result.filled, 2U);
    EXPECT_EQ(result.rested, 3U);
    EXPECT_EQ(book->active_prices(nm::Side::Sell), std::vector<nm::Price>{});
    EXPECT_EQ(book->active_prices(nm::Side::Buy),
              (std::vector<nm::Price>{100}));
    EXPECT_EQ(book->level_slots_used(nm::Side::Buy, 100), 1U);
}

TEST(FastOrderBook, MarketRemainderIsDiscardedAtPriceCap) {
    nm::FastBookConfig config{8U << 20, false};
    auto book = std::make_unique<nm::FastOrderBook>(config);
    nm::test::TradeRecorder trades;

    book->submit({1, 100, 2, nm::Side::Sell, nm::OrderType::Limit}, trades);
    book->submit({2, 101, 4, nm::Side::Sell, nm::OrderType::Limit}, trades);
    const auto result =
        book->submit({3, 100, 5, nm::Side::Buy, nm::OrderType::Market}, trades);

    EXPECT_EQ(result.filled, 2U);
    EXPECT_EQ(result.rested, 0U);
    EXPECT_EQ(book->active_prices(nm::Side::Sell),
              (std::vector<nm::Price>{101}));
    EXPECT_TRUE(book->active_prices(nm::Side::Buy).empty());
}

TEST(FastOrderBook, ValidatesQuantityThenPriceThenDuplicateId) {
    nm::FastBookConfig config{8U << 20, false};
    auto book = std::make_unique<nm::FastOrderBook>(config);
    nm::test::TradeRecorder trades;
    book->submit({7, 90, 2, nm::Side::Buy, nm::OrderType::Limit}, trades);

    EXPECT_EQ(book->submit({7, 0, 0, nm::Side::Sell, nm::OrderType::Limit},
                           trades)
                  .reject,
              nm::RejectReason::ZeroQty);
    EXPECT_EQ(book->submit({7, 0, 1, nm::Side::Sell, nm::OrderType::Limit},
                           trades)
                  .reject,
              nm::RejectReason::InvalidPrice);
    EXPECT_EQ(book->submit({7, 90, 1, nm::Side::Sell, nm::OrderType::Limit},
                           trades)
                  .reject,
              nm::RejectReason::DuplicateId);
    EXPECT_TRUE(trades.trades.empty());
    EXPECT_EQ(book->active_prices(nm::Side::Buy),
              (std::vector<nm::Price>{90}));
}

TEST(FastOrderBook, MatchingSkipsTombstonesAndAdvancesHead) {
    nm::FastBookConfig config{8U << 20, false};
    auto book = std::make_unique<nm::FastOrderBook>(config);
    nm::test::TradeRecorder trades;
    book->submit({1, 100, 2, nm::Side::Sell, nm::OrderType::Limit}, trades);
    book->submit({2, 100, 3, nm::Side::Sell, nm::OrderType::Limit}, trades);
    ASSERT_TRUE(nm::FastOrderBookTestAccess::tombstone_order(*book, 1));

    const auto partial =
        book->submit({3, 100, 1, nm::Side::Buy, nm::OrderType::Market}, trades);
    EXPECT_EQ(partial.filled, 1U);
    EXPECT_EQ(nm::FastOrderBookTestAccess::head(*book, nm::Side::Sell, 100), 1U);
    ASSERT_EQ(trades.trades.size(), 1U);
    EXPECT_EQ(trades.trades.front(), (nm::Trade{3, 2, 100, 1}));

    const auto complete =
        book->submit({4, 100, 2, nm::Side::Buy, nm::OrderType::Market}, trades);
    EXPECT_EQ(complete.filled, 2U);
    EXPECT_TRUE(book->active_prices(nm::Side::Sell).empty());
    EXPECT_EQ(book->level_slots_used(nm::Side::Sell, 100), 0U);
}

TEST(FastOrderBook, CancelUpdatesDepthAndUnlinksEmptyLevel) {
    nm::FastBookConfig config{8U << 20, false};
    auto book = std::make_unique<nm::FastOrderBook>(config);
    nm::test::TradeRecorder trades;
    book->submit({1, 100, 5, nm::Side::Sell, nm::OrderType::Limit}, trades);
    book->submit({2, 100, 3, nm::Side::Sell, nm::OrderType::Limit}, trades);
    book->submit({3, 90, 1, nm::Side::Buy, nm::OrderType::Limit}, trades);
    const auto partial =
        book->submit({4, 100, 2, nm::Side::Buy, nm::OrderType::Market}, trades);
    EXPECT_EQ(partial.filled, 2U);
    EXPECT_EQ(book->depth_at(nm::Side::Sell, 100), 6U);

    EXPECT_TRUE(book->cancel(1));
    EXPECT_EQ(book->depth_at(nm::Side::Sell, 100), 3U);
    EXPECT_EQ(book->order_count(), 2U);
    EXPECT_EQ(book->level_count(nm::Side::Sell), 1U);

    EXPECT_TRUE(book->cancel(2));
    EXPECT_FALSE(book->cancel(2));
    EXPECT_FALSE(book->cancel(99));
    EXPECT_EQ(book->depth_at(nm::Side::Sell, 100), 0U);
    EXPECT_EQ(book->best_ask(), std::nullopt);
    EXPECT_EQ(book->level_count(nm::Side::Sell), 0U);
    EXPECT_EQ(book->order_count(), 1U);
}

TEST(FastOrderBook, QueriesReportBestPricesDepthAndCounts) {
    nm::FastBookConfig config{8U << 20, false};
    auto book = std::make_unique<nm::FastOrderBook>(config);
    nm::test::TradeRecorder trades;
    book->submit({1, 98, 2, nm::Side::Buy, nm::OrderType::Limit}, trades);
    book->submit({2, 101, 3, nm::Side::Buy, nm::OrderType::Limit}, trades);
    book->submit({3, 104, 4, nm::Side::Sell, nm::OrderType::Limit}, trades);
    book->submit({4, 102, 5, nm::Side::Sell, nm::OrderType::Limit}, trades);

    EXPECT_EQ(book->best_bid(), 101);
    EXPECT_EQ(book->best_ask(), 102);
    EXPECT_EQ(book->depth_at(nm::Side::Buy, 98), 2U);
    EXPECT_EQ(book->depth_at(nm::Side::Sell, 104), 4U);
    EXPECT_EQ(book->depth_at(nm::Side::Buy, 104), 0U);
    EXPECT_EQ(book->order_count(), 4U);
    EXPECT_EQ(book->level_count(nm::Side::Buy), 2U);
    EXPECT_EQ(book->level_count(nm::Side::Sell), 2U);
}

TEST(FastOrderBook, ClearResetsBookAndAllowsIdReuse) {
    nm::FastBookConfig config{8U << 20, false};
    auto book = std::make_unique<nm::FastOrderBook>(config);
    nm::test::TradeRecorder trades;
    book->submit({1, 90, 2, nm::Side::Buy, nm::OrderType::Limit}, trades);
    book->submit({2, 100, 3, nm::Side::Sell, nm::OrderType::Limit}, trades);

    book->clear();

    EXPECT_EQ(book->best_bid(), std::nullopt);
    EXPECT_EQ(book->best_ask(), std::nullopt);
    EXPECT_EQ(book->depth_at(nm::Side::Buy, 90), 0U);
    EXPECT_EQ(book->depth_at(nm::Side::Sell, 100), 0U);
    EXPECT_EQ(book->order_count(), 0U);
    EXPECT_EQ(book->level_count(nm::Side::Buy), 0U);
    EXPECT_EQ(book->level_count(nm::Side::Sell), 0U);

    const auto reused =
        book->submit({1, 90, 1, nm::Side::Buy, nm::OrderType::Limit}, trades);
    EXPECT_EQ(reused.reject, nm::RejectReason::None);
    EXPECT_EQ(reused.rested, 1U);
}
