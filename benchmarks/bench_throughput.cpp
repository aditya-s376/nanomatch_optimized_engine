#include <chrono>
#include <cstddef>
#include <iostream>
#include <memory>
#include <string>
#include <type_traits>

#include "core/baseline_order_book.h"
#include "core/fast_order_book.h"
#include "core/replay.h"
#include "core/trade_checksum.h"
#include "io/csv_event_parser.h"

namespace {
template <class Book>
std::unique_ptr<Book> make_book() {
    if constexpr (std::is_same_v<Book, nm::FastOrderBook>) {
        return std::make_unique<Book>(nm::FastBookConfig{.arena_bytes = 256ull << 20,
                                                         .prefault = true});
    } else {
        return std::make_unique<Book>();
    }
}

template <class Book>
void run(const std::string& path, int runs) {
    const auto events = nm::load_events(path);
    for (int run_index = 0; run_index < runs; ++run_index) {
        auto book = make_book<Book>();
        nm::TradeChecksum sink;
        const auto start = std::chrono::steady_clock::now();
        for (const auto& event : events) {
            nm::apply(*book, event, sink);
        }
        const auto stop = std::chrono::steady_clock::now();
        const auto elapsed = std::chrono::duration<double>(stop - start).count();
        const double events_per_second = static_cast<double>(events.size()) / elapsed;
        std::cout << "run " << (run_index + 1) << ": " << events_per_second
                  << " events/s; checksum=" << sink.h << '\n';
    }
}
}  // namespace

int main(int argc, char** argv) {
    std::string input;
    std::string engine = "both";
    int runs = 5;
    for (int i = 1; i < argc; ++i) {
        const std::string option = argv[i];
        if (option == "--input" && i + 1 < argc) input = argv[++i];
        else if (option == "--engine" && i + 1 < argc) engine = argv[++i];
        else if (option == "--runs" && i + 1 < argc) runs = std::stoi(argv[++i]);
        else {
            std::cerr << "usage: bench_throughput --input CSV [--engine baseline|fast|both] [--runs N]\n";
            return 2;
        }
    }
    if (input.empty() || runs < 1) return 2;
    if (engine == "baseline" || engine == "both") run<nm::BaselineOrderBook>(input, runs);
    if (engine == "fast" || engine == "both") run<nm::FastOrderBook>(input, runs);
    if (engine != "baseline" && engine != "fast" && engine != "both") return 2;
}
