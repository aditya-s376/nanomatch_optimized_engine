#include <gtest/gtest.h>

#include <optional>

#include "core/book_concept.h"
#include "core/replay.h"
#include "core/trade_checksum.h"
#include "core/version.h"
#include "test_helpers.h"

namespace {
struct StubBook {
    nm::SubmitResult submit(const nm::OrderRequest& request, nm::NullTradeSink) {
        ++submit_calls;
        last_request = request;
        return {};
    }

    bool cancel(nm::OrderId id) {
        ++cancel_calls;
        last_cancel_id = id;
        return true;
    }

    void clear() {}
    std::optional<nm::Price> best_bid() const { return std::nullopt; }
    std::optional<nm::Price> best_ask() const { return std::nullopt; }
    uint64_t depth_at(nm::Side, nm::Price) const { return 0; }
    std::size_t order_count() const { return 0; }
    std::size_t level_count(nm::Side) const { return 0; }

    std::size_t submit_calls = 0;
    std::size_t cancel_calls = 0;
    nm::OrderId last_cancel_id = 0;
    nm::OrderRequest last_request{};
};

static_assert(nm::OrderBookLike<StubBook>);
}  // namespace

TEST(Smoke, VersionIsSet) {
    EXPECT_STREQ(nm::version(), "0.1.0");
}

TEST(Checksum, KnownVector) {
    // h=0xcbf29ce484222325; [h:=((h^v)*0x100000001b3)%2**64 for v in (1,2,100,5,3,4,101,7)]; print(hex(h))
    nm::test::TradeRecorder recorder;
    recorder(nm::Trade{1, 2, 100, 5});
    recorder(nm::Trade{3, 4, 101, 7});

    nm::TradeChecksum checksum;
    for (const auto& trade : recorder.trades) {
        checksum(trade);
    }

    EXPECT_EQ(checksum.h, 0x1a6e0244122e7bdeULL);
    EXPECT_EQ(checksum.trades, 2U);
    EXPECT_EQ(checksum.qty, 12U);
}

TEST(Replay, AppliesEventTypes) {
    StubBook book;
    nm::NullTradeSink sink;

    nm::apply(book, nm::OrderEvent{1, 100, 5, nm::Side::Buy, nm::EventType::Add}, sink);
    EXPECT_EQ(book.last_request.type, nm::OrderType::Limit);

    nm::apply(book, nm::OrderEvent{2, 101, 7, nm::Side::Sell, nm::EventType::Market}, sink);
    EXPECT_EQ(book.last_request.type, nm::OrderType::Market);
    EXPECT_EQ(book.submit_calls, 2U);

    nm::apply(book, nm::OrderEvent{3, 0, 0, nm::Side::Buy, nm::EventType::Cancel}, sink);
    EXPECT_EQ(book.cancel_calls, 1U);
    EXPECT_EQ(book.last_cancel_id, 3U);

    nm::apply(book, nm::OrderEvent{0, 0, 0, nm::Side::Buy, nm::EventType::End}, sink);
    EXPECT_EQ(book.submit_calls, 2U);
    EXPECT_EQ(book.cancel_calls, 1U);
}
