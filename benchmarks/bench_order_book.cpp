#include <benchmark/benchmark.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "core/baseline_order_book.h"
#include "core/fast_order_book.h"
#include "core/replay.h"
#include "core/trade_checksum.h"
#include "io/csv_event_parser.h"

namespace {
constexpr std::size_t kBatchSize = 10'000;
constexpr nm::Price kBidBase = 1'000;
constexpr nm::Price kAskBase = 1'200;
constexpr nm::Price kSweepAskBase = 10'000;

template <class Book>
std::unique_ptr<Book> make_book() {
    if constexpr (std::is_same_v<Book, nm::FastOrderBook>) {
        return std::make_unique<Book>(
            nm::FastBookConfig{.arena_bytes = 256ull << 20, .prefault = true});
    } else {
        return std::make_unique<Book>();
    }
}

nm::OrderRequest resting_order(std::size_t index) {
    const auto level = static_cast<nm::Price>((index / 2) % 100);
    if (index % 2 == 0) {
        return {index + 1, kBidBase + level, 1, nm::Side::Buy, nm::OrderType::Limit};
    }
    return {index + 1, kAskBase + level, 1, nm::Side::Sell, nm::OrderType::Limit};
}

template <class Book>
bool add_resting_batch(Book& book, nm::TradeChecksum& sink) {
    for (std::size_t i = 0; i < kBatchSize; ++i) {
        const auto request = resting_order(i);
        const auto result = book.submit(request, sink);
        if (result.reject != nm::RejectReason::None || result.rested != request.qty) {
            return false;
        }
    }
    return true;
}

std::vector<nm::OrderId> shuffled_order_ids() {
    std::vector<nm::OrderId> ids(kBatchSize);
    for (std::size_t i = 0; i < kBatchSize; ++i) {
        ids[i] = i + 1;
    }
    std::mt19937 generator(42);
    std::shuffle(ids.begin(), ids.end(), generator);
    return ids;
}

template <class Book>
void BM_AddResting(benchmark::State& state) {
    auto book = make_book<Book>();
    nm::TradeChecksum sink;

    for (auto _ : state) {
        state.PauseTiming();
        book->clear();
        sink = {};
        state.ResumeTiming();

        for (std::size_t i = 0; i < kBatchSize; ++i) {
            const auto request = resting_order(i);
            auto result = book->submit(request, sink);
            if (result.reject != nm::RejectReason::None || result.rested != request.qty) {
                state.SkipWithError("BM_AddResting encountered a rejected order");
                return;
            }
            benchmark::DoNotOptimize(result);
        }
        benchmark::DoNotOptimize(sink);
        benchmark::ClobberMemory();
    }

    state.SetItemsProcessed(state.iterations() * static_cast<int64_t>(kBatchSize));
}

template <class Book>
void BM_CancelResting(benchmark::State& state) {
    auto book = make_book<Book>();
    nm::TradeChecksum sink;
    const auto cancel_ids = shuffled_order_ids();

    for (auto _ : state) {
        state.PauseTiming();
        book->clear();
        sink = {};
        const bool setup_ok = add_resting_batch(*book, sink);
        state.ResumeTiming();
        if (!setup_ok) {
            state.SkipWithError("BM_CancelResting setup encountered a rejected order");
            return;
        }

        for (const auto id : cancel_ids) {
            bool cancelled = book->cancel(id);
            if (!cancelled) {
                state.SkipWithError("BM_CancelResting could not cancel a resting order");
                return;
            }
            benchmark::DoNotOptimize(cancelled);
        }
        benchmark::DoNotOptimize(sink);
        benchmark::ClobberMemory();
    }

    state.SetItemsProcessed(state.iterations() * static_cast<int64_t>(kBatchSize));
}

}  // namespace

BENCHMARK_TEMPLATE(BM_AddResting, nm::BaselineOrderBook);
BENCHMARK_TEMPLATE(BM_AddResting, nm::FastOrderBook);
BENCHMARK_TEMPLATE(BM_CancelResting, nm::BaselineOrderBook);
BENCHMARK_TEMPLATE(BM_CancelResting, nm::FastOrderBook);
