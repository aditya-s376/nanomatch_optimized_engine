#pragma once

#include <cstdint>
#include <span>
#include <string>

namespace nm {
enum class EngineKind { Baseline, Fast };

struct PipelineStats {
    std::uint64_t events= 0;
    std::uint64_t trades = 0;
    std::uint64_t traded_qty= 0;
    std::uint64_t checksum = 0;
    std::int64_t elapsed_ns = 0;
    double events_per_second= 0;
};

PipelineStats run_pipeline(const std::string& path, EngineKind kind,
                           std::span<const int> cpus = {});
}  // namespace nm
