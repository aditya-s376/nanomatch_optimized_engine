#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
#include <random>
#include <vector>

#include "core/baseline_order_book.h"
#include "core/fast_order_book.h"
#include "test_helpers.h"

namespace {

void expect_same_result(const nm::SubmitResult& baseline,
                        const nm::SubmitResult& fast) {
    EXPECT_EQ(baseline.filled, fast.filled);
    EXPECT_EQ(baseline.rested, fast.rested);
    EXPECT_EQ(baseline.reject, fast.reject);
}

}  // namespace

TEST(OrderBookDifferential, RandomizedOperationsMatchAcrossSeeds) {
    constexpr std::size_t OPERATION_COUNT = 20'000;
    std::uniform_int_distribution<nm::Price> prices(9950, 10050);
    std::uniform_int_distribution<nm::Qty> quantities(1, 50);
    std::uniform_int_distribution<int> sides(0, 1);
    std::uniform_int_distribution<int> operation_kind(0, 99);

    for (std::uint64_t seed = 1; seed <= 20; ++seed) {
        SCOPED_TRACE(::testing::Message() << "seed=" << seed);
        auto baseline = std::make_unique<nm::BaselineOrderBook>();
        auto fast = std::make_unique<nm::FastOrderBook>(
            nm::FastBookConfig{.arena_bytes = 64ull << 20, .prefault = false});
        nm::test::TradeRecorder baseline_trades;
        nm::test::TradeRecorder fast_trades;
        baseline_trades.trades.reserve(OPERATION_COUNT);
        fast_trades.trades.reserve(OPERATION_COUNT);
        std::vector<nm::OrderId> used_ids;
        used_ids.reserve(OPERATION_COUNT);
        std::mt19937_64 random(seed);
        nm::OrderId next_id = 1;

        for (std::size_t operation = 0; operation < OPERATION_COUNT; ++operation) {
            SCOPED_TRACE(::testing::Message() << "operation=" << operation);
            const std::size_t first_trade = baseline_trades.trades.size();
            ASSERT_EQ(first_trade, fast_trades.trades.size());

            const int kind = operation_kind(random);
            if (used_ids.empty() || kind < 70) {
                const nm::OrderType type =
                    !used_ids.empty() && kind >= 60
                        ? nm::OrderType::Market
                        : nm::OrderType::Limit;
                const nm::OrderRequest request{
                    next_id++, prices(random), quantities(random),
                    sides(random) == 0 ? nm::Side::Buy : nm::Side::Sell, type};
                used_ids.push_back(request.id);
                const auto baseline_result =
                    baseline->submit(request, baseline_trades);
                const auto fast_result = fast->submit(request, fast_trades);
                expect_same_result(baseline_result, fast_result);
            } else {
                const nm::OrderId id = used_ids[random() % used_ids.size()];
                EXPECT_EQ(baseline->cancel(id), fast->cancel(id));
            }

            ASSERT_EQ(baseline_trades.trades.size(), fast_trades.trades.size());
            // Prior trade prefixes were checked already; compare this operation's output.
            for (std::size_t i = first_trade; i < baseline_trades.trades.size(); ++i) {
                EXPECT_EQ(baseline_trades.trades[i], fast_trades.trades[i]);
            }
            EXPECT_EQ(baseline->best_bid(), fast->best_bid());
            EXPECT_EQ(baseline->best_ask(), fast->best_ask());
            EXPECT_EQ(baseline->order_count(), fast->order_count());
            EXPECT_EQ(baseline->level_count(nm::Side::Buy),
                      fast->level_count(nm::Side::Buy));
            EXPECT_EQ(baseline->level_count(nm::Side::Sell),
                      fast->level_count(nm::Side::Sell));

            if ((operation + 1) % 1000 == 0) {
                for (nm::Price price = 9950; price <= 10050; ++price) {
                    EXPECT_EQ(baseline->depth_at(nm::Side::Buy, price),
                              fast->depth_at(nm::Side::Buy, price));
                    EXPECT_EQ(baseline->depth_at(nm::Side::Sell, price),
                              fast->depth_at(nm::Side::Sell, price));
                }
            }
        }

        EXPECT_EQ(baseline_trades.trades, fast_trades.trades);
    }
}
