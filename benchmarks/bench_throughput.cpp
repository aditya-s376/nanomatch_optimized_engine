#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include <x86intrin.h>

#include "core/baseline_order_book.h"
#include "core/fast_order_book.h"
#include "core/replay.h"
#include "core/trade_checksum.h"
#include "io/csv_event_parser.h"

namespace {
using Clock = std::chrono::steady_clock;
constexpr std::size_t kDefaultArenaBytes = 512ull << 20;
constexpr std::size_t kTscOverheadSamples = 10'000;

enum class EngineSelection { Baseline, Fast, Both };

struct Options {
    std::string input;
    EngineSelection engine = EngineSelection::Both;
    std::size_t runs = 5;
    bool latency = false;
    std::optional<std::string> json_path;
    bool help = false;
};

struct ExpectedData {
    uint64_t checksum = 0;
    std::optional<double> fast_engine_min_arena_mb;
};

struct ThroughputStats {
    std::vector<double> eps_runs;
    double median_eps = 0;
    double min_eps = 0;
    double max_eps = 0;
    bool checksums_ok = true;
};

struct Distribution {
    std::size_t count = 0;
    double p50_ns = 0;
    double p90_ns = 0;
    double p99_ns = 0;
    double p999_ns = 0;
    double max_ns = 0;
};

struct LatencyStats {
    Distribution overall;
    std::array<Distribution, 3> by_event_type;
    double timer_overhead_cycles = 0;
    double timer_overhead_ns = 0;
    bool checksum_ok = true;
};

struct EngineReport {
    std::string engine;
    ThroughputStats throughput;
    std::optional<LatencyStats> latency;
};

struct TscCalibration {
    double ns_per_cycle = 0;
    double overhead_cycles = 0;
};

void print_usage(std::ostream& out) {
    out << "Usage: bench_throughput --input <csv> "
           "[--engine baseline|fast|both] [--runs N] [--latency] "
           "[--json <path>]\n";
}

std::size_t parse_positive_size(std::string_view text, std::string_view option) {
    std::size_t value = 0;
    const auto [end, error] =
        std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size() || value == 0) {
        throw std::runtime_error(std::string(option) + " must be a positive integer");
    }
    return value;
}

Options parse_options(int argc, char** argv) {
    Options options;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--help" || arg == "-h") {
            options.help = true;
        } else if (arg == "--input" || arg == "--engine" ||
                   arg == "--runs" || arg == "--json") {
            if (i + 1 >= argc) {
                throw std::runtime_error(std::string(arg) + " requires a value");
            }
            const std::string_view value(argv[++i]);
            if (arg == "--input") {
                options.input = value;
            } else if (arg == "--engine") {
                if (value == "baseline") {
                    options.engine = EngineSelection::Baseline;
                } else if (value == "fast") {
                    options.engine = EngineSelection::Fast;
                } else if (value == "both") {
                    options.engine = EngineSelection::Both;
                } else {
                    throw std::runtime_error("--engine must be baseline, fast, or both");
                }
            } else if (arg == "--runs") {
                options.runs = parse_positive_size(value, "--runs");
            } else {
                options.json_path = std::string(value);
            }
        } else if (arg == "--latency") {
            options.latency = true;
        } else {
            throw std::runtime_error("unknown option: " + std::string(arg));
        }
    }

    if (!options.help && options.input.empty()) {
        throw std::runtime_error("--input is required");
    }
    if (options.json_path && options.json_path->empty()) {
        throw std::runtime_error("--json path must not be empty");
    }
    return options;
}

std::optional<std::string_view> json_scalar(std::string_view json,
                                            std::string_view key) {
    const std::string marker = "\"" + std::string(key) + "\"";
    const std::size_t key_position = json.find(marker);
    if (key_position == std::string_view::npos) {
        return std::nullopt;
    }
    const std::size_t colon = json.find(':', key_position + marker.size());
    if (colon == std::string_view::npos) {
        throw std::runtime_error("malformed expected JSON field: " + std::string(key));
    }
    const std::size_t start = json.find_first_not_of(" \t\r\n", colon + 1);
    if (start == std::string_view::npos) {
        throw std::runtime_error("missing expected JSON value: " + std::string(key));
    }
    if (json[start] == '"') {
        const std::size_t end = json.find('"', start + 1);
        if (end == std::string_view::npos) {
            throw std::runtime_error("unterminated expected JSON value: " +
                                     std::string(key));
        }
        return json.substr(start + 1, end - start - 1);
    }
    const std::size_t end = json.find_first_of(",}\r\n \t", start);
    return json.substr(start, end == std::string_view::npos
                                  ? json.size() - start
                                  : end - start);
}

uint64_t parse_checksum(std::string_view value) {
    if (value.starts_with("0x") || value.starts_with("0X")) {
        value.remove_prefix(2);
    }
    uint64_t checksum = 0;
    const auto [end, error] =
        std::from_chars(value.data(), value.data() + value.size(), checksum, 16);
    if (error != std::errc{} || end != value.data() + value.size()) {
        throw std::runtime_error("expected JSON checksum is not a hexadecimal value");
    }
    return checksum;
}

std::optional<double> parse_optional_double(std::string_view json,
                                            std::string_view key) {
    const auto value = json_scalar(json, key);
    if (!value) {
        return std::nullopt;
    }
    double number = 0;
    const auto [end, error] =
        std::from_chars(value->data(), value->data() + value->size(), number);
    if (error != std::errc{} || end != value->data() + value->size() ||
        !std::isfinite(number) || number <= 0) {
        throw std::runtime_error("expected JSON field must be a positive number: " +
                                 std::string(key));
    }
    return number;
}

std::optional<ExpectedData> load_expected(const std::string& input_path) {
    const std::filesystem::path expected_path = input_path + ".expected.json";
    std::error_code error;
    const bool exists = std::filesystem::exists(expected_path, error);
    if (error) {
        throw std::system_error(error, "checking expected JSON file");
    }
    if (!exists) {
        return std::nullopt;
    }

    std::ifstream file(expected_path);
    if (!file) {
        throw std::runtime_error("could not open expected JSON: " +
                                 expected_path.string());
    }
    const std::string json{std::istreambuf_iterator<char>(file),
                           std::istreambuf_iterator<char>()};
    const auto checksum = json_scalar(json, "checksum");
    if (!checksum) {
        throw std::runtime_error("expected JSON is missing checksum");
    }

    ExpectedData expected;
    expected.checksum = parse_checksum(*checksum);
    expected.fast_engine_min_arena_mb =
        parse_optional_double(json, "fast_engine_min_arena_mb");
    return expected;
}

std::size_t fast_arena_bytes(const std::optional<ExpectedData>& expected) {
    constexpr double bytes_per_mb = 1024.0 * 1024.0;
    const double arena_mb = expected && expected->fast_engine_min_arena_mb
                                ? *expected->fast_engine_min_arena_mb * 1.5
                                : 512.0;
    const double bytes = std::ceil(arena_mb * bytes_per_mb);
    if (!std::isfinite(bytes) ||
        bytes > static_cast<double>(std::numeric_limits<std::size_t>::max())) {
        throw std::runtime_error("computed FastOrderBook arena size is out of range");
    }
    return static_cast<std::size_t>(bytes);
}

template <class Book>
std::unique_ptr<Book> make_book(std::size_t arena_bytes) {
    if constexpr (std::is_same_v<Book, nm::FastOrderBook>) {
        return std::make_unique<Book>(
            nm::FastBookConfig{.arena_bytes = arena_bytes, .prefault = true});
    } else {
        return std::make_unique<Book>();
    }
}

double median(std::vector<double> values) {
    std::sort(values.begin(), values.end());
    const std::size_t middle = values.size() / 2;
    if (values.size() % 2 == 0) {
        return (values[middle - 1] + values[middle]) / 2.0;
    }
    return values[middle];
}

std::string checksum_status(const nm::TradeChecksum& checksum,
                            const std::optional<ExpectedData>& expected) {
    if (!expected) {
        return "N/A (no expected JSON)";
    }
    if (checksum.h == expected->checksum) {
        return "OK";
    }
    std::ostringstream message;
    message << "FAIL (actual 0x" << std::hex << checksum.h
            << ", expected 0x" << expected->checksum << ')';
    return message.str();
}

template <class Book>
ThroughputStats run_throughput(const std::string& engine,
                               const std::vector<nm::OrderEvent>& events,
                               const std::optional<ExpectedData>& expected,
                               std::size_t runs,
                               std::size_t arena_bytes) {
    ThroughputStats stats;
    stats.eps_runs.reserve(runs);
    std::cout << "\nThroughput — " << engine << '\n'
              << "Run  events/sec  ns/event  checksum\n";

    for (std::size_t run = 0; run < runs; ++run) {
        auto book = make_book<Book>(arena_bytes);
        nm::TradeChecksum checksum;
        const auto start = Clock::now();
        for (const auto& event : events) {
            nm::apply(*book, event, checksum);
        }
        const auto finish = Clock::now();

        const double elapsed_ns =
            std::chrono::duration<double, std::nano>(finish - start).count();
        const double ns_per_event = elapsed_ns / static_cast<double>(events.size());
        const double events_per_second =
            static_cast<double>(events.size()) * 1'000'000'000.0 / elapsed_ns;
        stats.eps_runs.push_back(events_per_second);
        const bool checksum_ok = !expected || checksum.h == expected->checksum;
        stats.checksums_ok &= checksum_ok;

        std::cout << std::fixed << std::setprecision(2) << (run + 1) << "    "
                  << events_per_second << "    " << ns_per_event << "    "
                  << checksum_status(checksum, expected) << '\n';
    }

    stats.median_eps = median(stats.eps_runs);
    const auto [min_it, max_it] =
        std::minmax_element(stats.eps_runs.begin(), stats.eps_runs.end());
    stats.min_eps = *min_it;
    stats.max_eps = *max_it;
    std::cout << "Median / min / max events/sec: "
              << std::fixed << std::setprecision(2) << stats.median_eps << " / "
              << stats.min_eps << " / " << stats.max_eps << '\n';
    return stats;
}

uint64_t read_tsc() noexcept {
    return __rdtsc();
}

uint32_t checked_cycle_delta(uint64_t start, uint64_t finish) {
    if (finish < start) {
        throw std::runtime_error("TSC moved backwards during measurement");
    }
    const uint64_t delta = finish - start;
    if (delta > std::numeric_limits<uint32_t>::max()) {
        throw std::runtime_error("per-event TSC delta does not fit uint32_t");
    }
    return static_cast<uint32_t>(delta);
}

TscCalibration calibrate_tsc() {
    const auto steady_start = Clock::now();
    const uint64_t tsc_start = read_tsc();
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    const uint64_t tsc_finish = read_tsc();
    const auto steady_finish = Clock::now();
    const double elapsed_ns =
        std::chrono::duration<double, std::nano>(steady_finish - steady_start).count();
    if (tsc_finish <= tsc_start || elapsed_ns <= 0) {
        throw std::runtime_error("could not calibrate TSC against steady_clock");
    }

    const double ns_per_cycle =
        elapsed_ns / static_cast<double>(tsc_finish - tsc_start);
    std::vector<uint32_t> overhead_samples(kTscOverheadSamples);
    for (auto& sample : overhead_samples) {
        const uint64_t start = read_tsc();
        const uint64_t finish = read_tsc();
        sample = checked_cycle_delta(start, finish);
    }
    std::sort(overhead_samples.begin(), overhead_samples.end());
    const std::size_t middle = overhead_samples.size() / 2;
    const double overhead_cycles = (static_cast<double>(overhead_samples[middle - 1]) +
                                    static_cast<double>(overhead_samples[middle])) /
                                   2.0;
    return {ns_per_cycle, overhead_cycles};
}

Distribution summarize_cycles(std::vector<uint32_t>& cycles, double ns_per_cycle) {
    Distribution distribution;
    distribution.count = cycles.size();
    if (cycles.empty()) {
        return distribution;
    }
    std::sort(cycles.begin(), cycles.end());
    const auto percentile_ns = [&](double percentile) {
        const auto rank = static_cast<std::size_t>(
            std::ceil(percentile * static_cast<double>(cycles.size())));
        const std::size_t index = std::max<std::size_t>(rank, 1) - 1;
        return static_cast<double>(cycles[index]) * ns_per_cycle;
    };
    distribution.p50_ns = percentile_ns(0.50);
    distribution.p90_ns = percentile_ns(0.90);
    distribution.p99_ns = percentile_ns(0.99);
    distribution.p999_ns = percentile_ns(0.999);
    distribution.max_ns = static_cast<double>(cycles.back()) * ns_per_cycle;
    return distribution;
}

std::size_t event_type_index(nm::EventType type) {
    switch (type) {
        case nm::EventType::Add: return 0;
        case nm::EventType::Market: return 1;
        case nm::EventType::Cancel: return 2;
        case nm::EventType::End: break;
    }
    return 3;
}

template <class Book>
LatencyStats run_latency(const std::string& engine,
                         const std::vector<nm::OrderEvent>& events,
                         const std::optional<ExpectedData>& expected,
                         std::size_t arena_bytes,
                         const TscCalibration& calibration) {
    auto book = make_book<Book>(arena_bytes);
    nm::TradeChecksum checksum;
    std::vector<uint32_t> cycles(events.size());
    std::array<std::size_t, 3> type_counts{};
    for (const auto& event : events) {
        const std::size_t type = event_type_index(event.type);
        if (type < type_counts.size()) {
            ++type_counts[type];
        }
    }
    for (std::size_t i = 0; i < events.size(); ++i) {
        const uint64_t start = read_tsc();
        nm::apply(*book, events[i], checksum);
        const uint64_t finish = read_tsc();
        cycles[i] = checked_cycle_delta(start, finish);
    }

    LatencyStats stats;
    stats.checksum_ok = !expected || checksum.h == expected->checksum;
    stats.timer_overhead_cycles = calibration.overhead_cycles;
    stats.timer_overhead_ns =
        calibration.overhead_cycles * calibration.ns_per_cycle;

    std::array<std::vector<uint32_t>, 3> grouped_cycles;
    for (std::size_t type = 0; type < grouped_cycles.size(); ++type) {
        grouped_cycles[type].reserve(type_counts[type]);
    }
    for (std::size_t i = 0; i < events.size(); ++i) {
        const std::size_t type = event_type_index(events[i].type);
        if (type < grouped_cycles.size()) {
            grouped_cycles[type].push_back(cycles[i]);
        }
    }

    stats.overall = summarize_cycles(cycles, calibration.ns_per_cycle);
    for (std::size_t type = 0; type < grouped_cycles.size(); ++type) {
        stats.by_event_type[type] =
            summarize_cycles(grouped_cycles[type], calibration.ns_per_cycle);
    }

    std::cout << "\nLatency — " << engine << " (separate TSC-timed replay)\n";
    std::cout << "Latency-run checksum: "
              << checksum_status(checksum, expected) << '\n';
    std::cout << "TSC timer overhead median: " << std::fixed << std::setprecision(2)
              << stats.timer_overhead_cycles << " cycles / "
              << stats.timer_overhead_ns << " ns; included in reported values\n";
    std::cout << "Scope       events       p50 ns       p90 ns       p99 ns"
                 "      p99.9 ns        max ns\n";

    const auto print_distribution = [](std::string_view label,
                                       const Distribution& distribution) {
        std::cout << std::left << std::setw(10) << label << std::right
                  << std::setw(9) << distribution.count;
        if (distribution.count == 0) {
            std::cout << "          n/a          n/a          n/a"
                         "          n/a          n/a\n";
            return;
        }
        std::cout << std::fixed << std::setprecision(2)
                  << std::setw(13) << distribution.p50_ns
                  << std::setw(13) << distribution.p90_ns
                  << std::setw(13) << distribution.p99_ns
                  << std::setw(14) << distribution.p999_ns
                  << std::setw(13) << distribution.max_ns << '\n';
    };
    print_distribution("overall", stats.overall);
    print_distribution("add", stats.by_event_type[0]);
    print_distribution("market", stats.by_event_type[1]);
    print_distribution("cancel", stats.by_event_type[2]);
    return stats;
}

std::string read_cpu_model() {
    std::ifstream cpuinfo("/proc/cpuinfo");
    if (!cpuinfo) {
        throw std::runtime_error("could not open /proc/cpuinfo for JSON metadata");
    }
    std::string line;
    while (std::getline(cpuinfo, line)) {
        const std::size_t colon = line.find(':');
        if (colon == std::string::npos ||
            line.substr(0, colon).find("model name") == std::string::npos) {
            continue;
        }
        const std::size_t start = line.find_first_not_of(" \t", colon + 1);
        if (start != std::string::npos) {
            return line.substr(start);
        }
    }
    throw std::runtime_error("CPU model was not found in /proc/cpuinfo");
}

std::string json_escape(std::string_view value) {
    std::ostringstream escaped;
    for (const unsigned char character : value) {
        switch (character) {
            case '"': escaped << "\\\""; break;
            case '\\': escaped << "\\\\"; break;
            case '\b': escaped << "\\b"; break;
            case '\f': escaped << "\\f"; break;
            case '\n': escaped << "\\n"; break;
            case '\r': escaped << "\\r"; break;
            case '\t': escaped << "\\t"; break;
            default:
                if (character < 0x20) {
                    escaped << "\\u" << std::hex << std::setw(4)
                            << std::setfill('0') << static_cast<unsigned>(character)
                            << std::dec << std::setfill(' ');
                } else {
                    escaped << character;
                }
        }
    }
    return escaped.str();
}

std::string timestamp_utc() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t time = std::chrono::system_clock::to_time_t(now);
    std::tm utc_time{};
    if (gmtime_r(&time, &utc_time) == nullptr) {
        throw std::runtime_error("could not format UTC timestamp");
    }
    std::ostringstream output;
    output << std::put_time(&utc_time, "%Y-%m-%dT%H:%M:%SZ");
    return output.str();
}

void append_json(const std::string& json_path,
                 const std::string& dataset,
                 std::size_t event_count,
                 const EngineReport& report,
                 const std::string& cpu_model) {
    const std::filesystem::path path(json_path);
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path());
    }
    std::ofstream output(path, std::ios::app);
    if (!output) {
        throw std::runtime_error("could not open JSON output: " + json_path);
    }

    output << std::setprecision(12)
           << "{\"dataset\":\"" << json_escape(dataset)
           << "\",\"events\":" << event_count
           << ",\"engine\":\"" << json_escape(report.engine)
           << "\",\"median_eps\":" << report.throughput.median_eps
           << ",\"p50_ns\":";
    if (report.latency) {
        output << report.latency->overall.p50_ns;
    } else {
        output << "null";
    }
    output << ",\"p99_ns\":";
    if (report.latency) {
        output << report.latency->overall.p99_ns;
    } else {
        output << "null";
    }
    output << ",\"timestamp\":\"" << timestamp_utc()
           << "\",\"cpu_model\":\"" << json_escape(cpu_model) << "\"}\n";
    if (!output) {
        throw std::runtime_error("failed writing JSON output: " + json_path);
    }
}

template <class Book>
EngineReport run_engine(const std::string& engine,
                        const std::vector<nm::OrderEvent>& events,
                        const std::optional<ExpectedData>& expected,
                        const Options& options,
                        std::size_t arena_bytes,
                        const std::optional<TscCalibration>& calibration) {
    EngineReport report;
    report.engine = engine;
    report.throughput =
        run_throughput<Book>(engine, events, expected, options.runs, arena_bytes);
    if (options.latency) {
        report.latency =
            run_latency<Book>(engine, events, expected, arena_bytes, *calibration);
    }
    return report;
}
}  // namespace

int main(int argc, char** argv) {
    try {
        const Options options = parse_options(argc, argv);
        if (options.help) {
            print_usage(std::cout);
            return 0;
        }

        const auto events = nm::load_events(options.input);
        if (events.empty()) {
            throw std::runtime_error("input CSV contains no events");
        }
        const auto expected = load_expected(options.input);
        const std::size_t arena_bytes = fast_arena_bytes(expected);

        std::cout << "Dataset: " << options.input << " (" << events.size()
                  << " events)\n";
        if (expected) {
            std::cout << "Expected checksum: 0x" << std::hex << expected->checksum
                      << std::dec << '\n';
        } else {
            std::cout << "Expected checksum: unavailable; checksum checks skipped\n";
        }
        std::cout << "FastOrderBook arena: " << std::fixed << std::setprecision(1)
                  << static_cast<double>(arena_bytes) / (1024.0 * 1024.0)
                  << " MiB, prefault enabled\n";

        std::optional<TscCalibration> calibration;
        if (options.latency) {
            calibration = calibrate_tsc();
            std::cout << "TSC calibration: " << std::fixed << std::setprecision(6)
                      << calibration->ns_per_cycle << " ns/cycle\n";
        }

        std::vector<EngineReport> reports;
        if (options.engine != EngineSelection::Fast) {
            reports.push_back(run_engine<nm::BaselineOrderBook>(
                "baseline", events, expected, options, arena_bytes, calibration));
        }
        if (options.engine != EngineSelection::Baseline) {
            reports.push_back(run_engine<nm::FastOrderBook>(
                "fast", events, expected, options, arena_bytes, calibration));
        }

        bool all_checksums_ok = true;
        for (const auto& report : reports) {
            all_checksums_ok &= report.throughput.checksums_ok;
            if (report.latency) {
                all_checksums_ok &= report.latency->checksum_ok;
            }
        }

        if (options.json_path) {
            const std::string cpu_model = read_cpu_model();
            const std::string dataset =
                std::filesystem::path(options.input).filename().string();
            for (const auto& report : reports) {
                append_json(*options.json_path, dataset, events.size(), report, cpu_model);
            }
        }

        return all_checksums_ok ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << "bench_throughput: " << error.what() << '\n';
        return 1;
    }
}
