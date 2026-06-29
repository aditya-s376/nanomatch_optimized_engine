#include <gtest/gtest.h>

#include <cstdint>
#include <stdexcept>
#include <string>

#include "pipeline/pipeline.h"

namespace {
constexpr std::uint64_t kExpectedEvents = 10'000;
constexpr std::uint64_t kExpectedTrades = 3'809;
constexpr std::uint64_t kExpectedTradedQty = 119'046;
constexpr std::uint64_t kExpectedChecksum = 0x4d44027129025789ULL;

std::string fixture_path() {
    return std::string(NM_TEST_DATA_DIR) + "/orders_10k.csv";
}
}  // namespace

TEST(Pipeline, BaselineMatchesFixtureOracle) {
    const nm::PipelineStats stats =
        nm::run_pipeline(fixture_path(), nm::EngineKind::Baseline);

    EXPECT_EQ(stats.events, kExpectedEvents);
    EXPECT_EQ(stats.trades, kExpectedTrades);
    EXPECT_EQ(stats.traded_qty, kExpectedTradedQty);
    EXPECT_EQ(stats.checksum, kExpectedChecksum);
    EXPECT_GT(stats.elapsed_ns, 0);
    EXPECT_GT(stats.events_per_second, 0);
}

TEST(Pipeline, FastMatchesFixtureOracle) {
    const nm::PipelineStats stats =
        nm::run_pipeline(fixture_path(), nm::EngineKind::Fast);

    EXPECT_EQ(stats.events, kExpectedEvents);
    EXPECT_EQ(stats.trades, kExpectedTrades);
    EXPECT_EQ(stats.traded_qty, kExpectedTradedQty);
    EXPECT_EQ(stats.checksum, kExpectedChecksum);
    EXPECT_GT(stats.elapsed_ns, 0);
    EXPECT_GT(stats.events_per_second, 0);
}

TEST(Pipeline, ReaderFailureIsRethrownAfterWorkersStop) {
    const std::string missing_path =
        std::string(NM_TEST_DATA_DIR) + "/missing_pipeline_input.csv";

    EXPECT_THROW(
        nm::run_pipeline(missing_path, nm::EngineKind::Baseline),
        std::runtime_error);
}
