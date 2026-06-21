#include <benchmark/benchmark.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <thread>

#include "concurrency/spsc_ring_buffer.h"
#include "concurrency/thread_utils.h"
#include "core/types.h"

namespace {
constexpr std::uint64_t kEventsPerIteration = 1'000'000;
constexpr std::uint64_t kExpectedIdSum =
    kEventsPerIteration * (kEventsPerIteration + 1) / 2;
constexpr std::size_t kRingCapacity = 1 << 16;
using EventRing = nm::SPSCRingBuffer<nm::OrderEvent, kRingCapacity>;

nm::OrderEvent make_event(std::uint64_t id) {
    return {id, 100, 1, nm::Side::Buy, nm::EventType::Add};
}

void BM_SPSC_Throughput(benchmark::State& state) {
    auto ring = std::make_unique<EventRing>();

    for (auto _ : state) {
        std::uint64_t consumed_id_sum = 0;
        std::thread consumer([&] {
            nm::OrderEvent event{};
            for (std::uint64_t i = 0; i < kEventsPerIteration; ++i) {
                while (!ring->try_pop(event)) {
                    nm::cpu_relax();
                }
                consumed_id_sum += event.id;
            }
        });

        for (std::uint64_t id = 1; id <= kEventsPerIteration; ++id) {
            const nm::OrderEvent event = make_event(id);
            while (!ring->try_push(event)) {
                nm::cpu_relax();
            }
        }
        consumer.join();

        if (consumed_id_sum != kExpectedIdSum) {
            state.SkipWithError("SPSC benchmark consumed an unexpected event total");
            return;
        }
        benchmark::DoNotOptimize(consumed_id_sum);
        benchmark::ClobberMemory();
    }

    state.SetItemsProcessed(
        state.iterations() * static_cast<int64_t>(kEventsPerIteration));
}

void BM_SPSC_SameThread(benchmark::State& state) {
    auto ring = std::make_unique<EventRing>();

    for (auto _ : state) {
        std::uint64_t consumed_id_sum = 0;
        for (std::uint64_t id = 1; id <= kEventsPerIteration; ++id) {
            const nm::OrderEvent event = make_event(id);
            while (!ring->try_push(event)) {
                nm::cpu_relax();
            }

            nm::OrderEvent popped{};
            while (!ring->try_pop(popped)) {
                nm::cpu_relax();
            }
            consumed_id_sum += popped.id;
        }

        if (consumed_id_sum != kExpectedIdSum) {
            state.SkipWithError("same-thread benchmark consumed an unexpected event total");
            return;
        }
        benchmark::DoNotOptimize(consumed_id_sum);
        benchmark::ClobberMemory();
    }

    state.SetItemsProcessed(
        state.iterations() * static_cast<int64_t>(kEventsPerIteration));
}

BENCHMARK(BM_SPSC_Throughput)->UseRealTime();
BENCHMARK(BM_SPSC_SameThread)->UseRealTime();
}  // namespace
