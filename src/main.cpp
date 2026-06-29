#include <charconv>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <vector>

#include "core/baseline_order_book.h"
#include "core/fast_order_book.h"
#include "core/replay.h"
#include "core/trade_checksum.h"
#include "io/csv_event_parser.h"
#include "pipeline/pipeline.h"

namespace {
using Clock = std::chrono::steady_clock;

enum class RunMode { Single, Pipeline };

struct Options {
    std::string input;
    nm::EngineKind engine = nm::EngineKind::Fast;
    RunMode mode = RunMode::Single;
    std::vector<int> pin_cpus;
    bool help = false;
};

void print_usage(std::ostream& output) {
    output << "Usage: nanomatch --input <csv> [--engine fast|baseline] "
              "[--mode single|pipeline] [--pin cpu,cpu,cpu]\n";
}

std::string_view engine_name(nm::EngineKind engine) {
    return engine == nm::EngineKind::Baseline ? "baseline" : "fast";
}

std::vector<int> parse_cpu_list(std::string_view value) {
    std::vector<int> cpus;
    std::size_t start = 0;
    while (start <= value.size()) {
        const std::size_t end = value.find(',', start);
        const std::string_view token =
            value.substr(start, end == std::string_view::npos
                                    ? value.size() - start
                                    : end - start);
        int cpu = 0;
        const auto [parsed_end, error] =
            std::from_chars(token.data(), token.data() + token.size(), cpu);
        if (token.empty() || error != std::errc{} ||
            parsed_end != token.data() + token.size() || cpu < 0) {
            throw std::invalid_argument("invalid CPU list for --pin");
        }
        cpus.push_back(cpu);
        if (end == std::string_view::npos) {
            break;
        }
        start = end + 1;
    }
    return cpus;
}

Options parse_options(int argc, char** argv) {
    Options options;
    for (int i = 1; i < argc; ++i) {
        const std::string_view argument(argv[i]);
        if (argument == "--help" || argument == "-h") {
            options.help = true;
            return options;
        }
        if (argument != "--input" && argument != "--engine" &&
            argument != "--mode" && argument != "--pin") {
            throw std::invalid_argument("unknown option: " + std::string(argument));
        }
        if (i + 1 >= argc) {
            throw std::invalid_argument("missing value for " + std::string(argument));
        }

        const std::string_view value(argv[++i]);
        if (argument == "--input") {
            options.input = value;
        } else if (argument == "--engine") {
            if (value == "fast") {
                options.engine = nm::EngineKind::Fast;
            } else if (value == "baseline") {
                options.engine = nm::EngineKind::Baseline;
            } else {
                throw std::invalid_argument("--engine must be fast or baseline");
            }
        } else if (argument == "--mode") {
            if (value == "single") {
                options.mode = RunMode::Single;
            } else if (value == "pipeline") {
                options.mode = RunMode::Pipeline;
            } else {
                throw std::invalid_argument("--mode must be single or pipeline");
            }
        } else {
            options.pin_cpus = parse_cpu_list(value);
        }
    }

    if (options.input.empty()) {
        throw std::invalid_argument("--input is required");
    }
    if (options.mode == RunMode::Single && !options.pin_cpus.empty()) {
        throw std::invalid_argument("--pin is only supported in pipeline mode");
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
        throw std::runtime_error("malformed expected JSON field: " +
                                 std::string(key));
    }
    const std::size_t start = json.find_first_not_of(" \t\r\n", colon + 1);
    if (start == std::string_view::npos) {
        throw std::runtime_error("missing expected JSON value: " +
                                 std::string(key));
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

std::uint64_t parse_checksum(std::string_view value) {
    if (value.starts_with("0x") || value.starts_with("0X")) {
        value.remove_prefix(2);
    }
    std::uint64_t checksum = 0;
    const auto [end, error] =
        std::from_chars(value.data(), value.data() + value.size(), checksum, 16);
    if (error != std::errc{} || end != value.data() + value.size()) {
        throw std::runtime_error("expected JSON checksum is not hexadecimal");
    }
    return checksum;
}

std::optional<std::uint64_t> load_expected_checksum(const std::string& input) {
    const std::filesystem::path expected_path = input + ".expected.json";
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
    return parse_checksum(*checksum);
}

bool report_checksum(std::uint64_t actual,
                     const std::optional<std::uint64_t>& expected) {
    std::cout << "Checksum: 0x" << std::hex << actual << std::dec;
    if (!expected) {
        std::cout << " (not checked; no expected JSON)\n";
        return true;
    }
    if (actual == *expected) {
        std::cout << " (OK)\n";
        return true;
    }
    std::cout << " (FAIL; expected 0x" << std::hex << *expected << std::dec
              << ")\n";
    return false;
}

template <class Book>
std::unique_ptr<Book> make_book() {
    if constexpr (std::is_same_v<Book, nm::FastOrderBook>) {
        return std::make_unique<Book>(
            nm::FastBookConfig{.arena_bytes = 256ull << 20, .prefault = false});
    } else {
        return std::make_unique<Book>();
    }
}

template <class Book>
nm::TradeChecksum replay_single(const std::vector<nm::OrderEvent>& events,
                                std::int64_t& replay_ns) {
    auto book = make_book<Book>();
    nm::TradeChecksum checksum;
    const auto start = Clock::now();
    for (const auto& event : events) {
        nm::apply(*book, event, checksum);
    }
    replay_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                    Clock::now() - start)
                    .count();
    return checksum;
}

template <class Book>
int run_single(const Options& options,
               const std::optional<std::uint64_t>& expected) {
    const auto parse_start = Clock::now();
    const auto events = nm::load_events(options.input);
    const auto parse_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                              Clock::now() - parse_start)
                              .count();

    std::int64_t replay_ns = 0;
    const nm::TradeChecksum checksum = replay_single<Book>(events, replay_ns);
    const double events_per_second =
        replay_ns > 0
            ? static_cast<double>(events.size()) * 1'000'000'000.0 / replay_ns
            : 0;
    std::cout << "Input: " << options.input << '\n'
              << "Engine: " << engine_name(options.engine) << '\n'
              << "Mode: single\n"
              << "Events: " << events.size() << '\n'
              << std::fixed << std::setprecision(3)
              << "Load/parse: " << static_cast<double>(parse_ns) / 1'000'000.0
              << " ms\n"
              << "Replay: " << static_cast<double>(replay_ns) / 1'000'000.0
              << " ms (" << events_per_second << " events/s)\n"
              << "Trades: " << checksum.trades << '\n'
              << "Traded quantity: " << checksum.qty << '\n';
    return report_checksum(checksum.h, expected) ? 0 : 1;
}

int run_pipeline_mode(const Options& options,
                     const std::optional<std::uint64_t>& expected) {
    const nm::PipelineStats stats =
        nm::run_pipeline(options.input, options.engine, options.pin_cpus);
    std::cout << "Input: " << options.input << '\n'
              << "Engine: " << engine_name(options.engine) << '\n'
              << "Mode: pipeline\n"
              << "Events: " << stats.events << '\n'
              << std::fixed << std::setprecision(3)
              << "Elapsed: " << static_cast<double>(stats.elapsed_ns) / 1'000'000.0
              << " ms (" << stats.events_per_second << " events/s)\n"
              << "Trades: " << stats.trades << '\n'
              << "Traded quantity: " << stats.traded_qty << '\n';
    return report_checksum(stats.checksum, expected) ? 0 : 1;
}
}  // namespace

int main(int argc, char** argv) {
    try {
        const Options options = parse_options(argc, argv);
        if (options.help) {
            print_usage(std::cout);
            return 0;
        }
        const auto expected = load_expected_checksum(options.input);
        if (options.mode == RunMode::Pipeline) {
            return run_pipeline_mode(options, expected);
        }
        if (options.engine == nm::EngineKind::Baseline) {
            return run_single<nm::BaselineOrderBook>(options, expected);
        }
        return run_single<nm::FastOrderBook>(options, expected);
    } catch (const std::exception& error) {
        std::cerr << "nanomatch: " << error.what() << '\n';
        print_usage(std::cerr);
        return 1;
    }
}
