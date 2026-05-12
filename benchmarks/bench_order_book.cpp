#include <benchmark/benchmark.h>

#include "core/version.h"

static void BM_Version(benchmark::State& state) {
    for (auto _ : state) {
        benchmark::DoNotOptimize(nm::version());
    }
}

BENCHMARK(BM_Version);
