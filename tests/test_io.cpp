#include <gtest/gtest.h>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include <unistd.h>

#include "io/csv_event_parser.h"
#include "io/mapped_file.h"

namespace {
class TemporaryFile {
public:
    explicit TemporaryFile(std::string_view contents) {
        char path[] = "/tmp/nanomatch_test_XXXXXX";
        const int fd = ::mkstemp(path);
        if (fd == -1) {
            throw std::runtime_error("mkstemp failed");
        }
        path_ = path;
        if (::close(fd) == -1) {
            std::remove(path_.c_str());
            throw std::runtime_error("close failed");
        }

        std::ofstream file(path_, std::ios::binary | std::ios::trunc);
        if (!file) {
            std::remove(path_.c_str());
            throw std::runtime_error("could not write temporary file");
        }
        file.write(contents.data(), static_cast<std::streamsize>(contents.size()));
        if (!file) {
            std::remove(path_.c_str());
            throw std::runtime_error("could not write temporary file");
        }
    }

    ~TemporaryFile() {
        std::remove(path_.c_str());
    }

    const std::string& path() const noexcept { return path_; }

private:
    std::string path_;
};
}  // namespace

TEST(MappedFile, ReadsExactBytes) {
    const std::string contents = "type,id,side,price,qty\r\nA,1,B,99,2";
    TemporaryFile file(contents);

    const nm::MappedFile mapped(file.path());

    EXPECT_EQ(mapped.view(), contents);
}

TEST(MappedFile, EmptyFileHasEmptyView) {
    TemporaryFile file("");

    const nm::MappedFile mapped(file.path());

    EXPECT_TRUE(mapped.view().empty());
}

TEST(MappedFile, MissingFileThrows) {
    TemporaryFile file("");
    ASSERT_EQ(std::remove(file.path().c_str()), 0);

    EXPECT_THROW(static_cast<void>(nm::MappedFile(file.path())), std::runtime_error);
}

TEST(MappedFile, MoveTransfersMappingOwnership) {
    const std::string contents = "mapped bytes";
    TemporaryFile file(contents);
    nm::MappedFile original(file.path());

    nm::MappedFile moved(std::move(original));

    EXPECT_TRUE(original.view().empty());
    EXPECT_EQ(moved.view(), contents);
}

TEST(CsvEventParser, ParsesAllEventTypesAndCrLfWithoutTrailingNewline) {
    constexpr std::string_view csv =
        "type,id,side,price,qty\r\n"
        "A,1,B,100,2\r\n"
        "M,2,S,99,3\r\n"
        "C,1,,,";  // Last row intentionally has no newline.
    nm::CsvEventParser parser(csv);
    nm::OrderEvent event{};

    ASSERT_TRUE(parser.next(event));
    EXPECT_EQ(event.type, nm::EventType::Add);
    EXPECT_EQ(event.id, 1U);
    EXPECT_EQ(event.side, nm::Side::Buy);
    EXPECT_EQ(event.price, 100);
    EXPECT_EQ(event.qty, 2U);

    ASSERT_TRUE(parser.next(event));
    EXPECT_EQ(event.type, nm::EventType::Market);
    EXPECT_EQ(event.id, 2U);
    EXPECT_EQ(event.side, nm::Side::Sell);
    EXPECT_EQ(event.price, 99);
    EXPECT_EQ(event.qty, 3U);

    ASSERT_TRUE(parser.next(event));
    EXPECT_EQ(event.type, nm::EventType::Cancel);
    EXPECT_EQ(event.id, 1U);
    EXPECT_EQ(event.side, nm::Side::Buy);
    EXPECT_EQ(event.price, 0);
    EXPECT_EQ(event.qty, 0U);
    EXPECT_FALSE(parser.next(event));
}

TEST(CsvEventParser, HeaderOnlyFileHasNoEvents) {
    nm::CsvEventParser parser("type,id,side,price,qty\r\n");
    nm::OrderEvent event{};

    EXPECT_FALSE(parser.next(event));
}

TEST(CsvEventParser, MalformedLineThrowsWithLineNumber) {
    nm::CsvEventParser parser("type,id,side,price,qty\nA,invalid,B,10,1");
    nm::OrderEvent event{};

    try {
        parser.next(event);
        FAIL() << "expected malformed CSV to throw";
    } catch (const std::runtime_error& error) {
        EXPECT_NE(std::string(error.what()).find("line 2"), std::string::npos);
    }
}

TEST(CsvEventParser, LoadEventsReadsGeneratedFixture) {
    const auto events =
        nm::load_events(std::string(NM_TEST_DATA_DIR) + "/orders_10k.csv");

    EXPECT_EQ(events.size(), 10000U);
}
