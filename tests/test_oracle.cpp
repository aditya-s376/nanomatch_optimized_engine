#include <gtest/gtest.h>

#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>

#include "core/baseline_order_book.h"
#include "core/fast_order_book.h"
#include "core/replay.h"
#include "core/trade_checksum.h"
#include "io/csv_event_parser.h"

namespace {
using Engines = ::testing::Types<nm::BaselineOrderBook, nm::FastOrderBook>;

template <class Book>
std::unique_ptr<Book> make_oracle_book() {
    if constexpr (std::is_same_v<Book, nm::FastOrderBook>) {
        return std::make_unique<Book>(
            nm::FastBookConfig{.arena_bytes = 64ull << 20, .prefault = false});
    } else {
        return std::make_unique<Book>();
    }
}

std::string read_file(const std::string& path) {
    std::ifstream file(path);
    if (!file) {
        throw std::runtime_error("could not open " + path);
    }
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

std::string json_value(const std::string& json, const std::string& key) {
    const std::string quoted_key = "\"" + key + "\"";
    const auto key_pos = json.find(quoted_key);
    if (key_pos == std::string::npos) {
        throw std::runtime_error("missing JSON field " + key);
    }
    const auto colon_pos = json.find(':', key_pos + quoted_key.size());
    if (colon_pos == std::string::npos) {
        throw std::runtime_error("missing value for JSON field " + key);
    }
    const auto value_start = json.find_first_not_of(" \t\r\n", colon_pos + 1);
    if (value_start == std::string::npos) {
        throw std::runtime_error("empty value for JSON field " + key);
    }

    if (json[value_start] == '"') {
        const auto value_end = json.find('"', value_start + 1);
        if (value_end == std::string::npos) {
            throw std::runtime_error("unterminated string for JSON field " + key);
        }
        return json.substr(value_start + 1, value_end - value_start - 1);
    }

    const auto value_end = json.find_first_of(",}\r\n", value_start);
    const auto end = value_end == std::string::npos ? json.size() : value_end;
    return json.substr(value_start, end - value_start);
}

uint64_t expected_uint(const std::string& json, const std::string& key) {
    return std::stoull(json_value(json, key), nullptr, 0);
}

std::optional<nm::Price> expected_price(const std::string& json, const std::string& key) {
    const auto value = json_value(json, key);
    if (value == "null") {
        return std::nullopt;
    }
    return std::stoll(value);
}

template <class Book>
class OrderBookOracle : public ::testing::Test {
protected:
    std::unique_ptr<Book> book = make_oracle_book<Book>();
};

TYPED_TEST_SUITE(OrderBookOracle, Engines);

TYPED_TEST(OrderBookOracle, ReplaysGeneratedDatasetAgainstPythonOracle) {
    const std::string data_dir = NM_TEST_DATA_DIR;
    const std::string expected = read_file(data_dir + "/orders_10k.csv.expected.json");
    const auto events = nm::load_events(data_dir + "/orders_10k.csv");

    nm::TradeChecksum checksum;
    for (const auto& event : events) {
        nm::apply(*this->book, event, checksum);
    }

    EXPECT_EQ(events.size(), expected_uint(expected, "events"));
    EXPECT_EQ(checksum.trades, expected_uint(expected, "trades"));
    EXPECT_EQ(checksum.qty, expected_uint(expected, "traded_qty"));
    EXPECT_EQ(checksum.h, expected_uint(expected, "checksum"));
    EXPECT_EQ(this->book->best_bid(), expected_price(expected, "final_best_bid"));
    EXPECT_EQ(this->book->best_ask(), expected_price(expected, "final_best_ask"));
    EXPECT_EQ(this->book->order_count(), expected_uint(expected, "final_live_orders"));
    EXPECT_EQ(this->book->level_count(nm::Side::Buy), expected_uint(expected, "final_bid_levels"));
    EXPECT_EQ(this->book->level_count(nm::Side::Sell), expected_uint(expected, "final_ask_levels"));

    ASSERT_TRUE(this->book->best_bid());
    ASSERT_TRUE(this->book->best_ask());
    const nm::Price final_mid =
        (*this->book->best_bid() + *this->book->best_ask()) / 2;
    uint64_t bid_qty = 0;
    uint64_t ask_qty = 0;
    for (nm::Price price = final_mid - 1000; price <= final_mid + 1000; ++price) {
        bid_qty += this->book->depth_at(nm::Side::Buy, price);
        ask_qty += this->book->depth_at(nm::Side::Sell, price);
    }
    EXPECT_EQ(bid_qty, expected_uint(expected, "final_bid_qty"));
    EXPECT_EQ(ask_qty, expected_uint(expected, "final_ask_qty"));
}
}  // namespace
