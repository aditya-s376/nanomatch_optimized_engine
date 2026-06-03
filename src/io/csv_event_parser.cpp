#include "io/csv_event_parser.h"

#include <array>
#include <charconv>
#include <cstdint>
#include <stdexcept>
#include <system_error>

#include "io/mapped_file.h"

namespace nm {
namespace {
[[noreturn]] void malformed_line(std::size_t line_number, std::string_view reason) {
    throw std::runtime_error(
        "malformed CSV at line " + std::to_string(line_number) + ": " + std::string(reason));
}

template <class Integer>
Integer parse_integer(std::string_view text, std::size_t line_number, std::string_view field) {
    if (text.empty()) {
        malformed_line(line_number, "invalid " + std::string(field));
    }
    Integer value{};
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size()) {
        malformed_line(line_number, "invalid " + std::string(field));
    }
    return value;
}
}  // namespace

CsvEventParser::CsvEventParser(std::string_view csv) noexcept : csv_(csv) {
    const auto newline = csv_.find('\n');
    position_ = newline == std::string_view::npos ? csv_.size() : newline + 1;
}

bool CsvEventParser::next(OrderEvent& out) {
    if (position_ >= csv_.size()) {
        return false;
    }

    const auto newline = csv_.find('\n', position_);
    const auto line_end = newline == std::string_view::npos ? csv_.size() : newline;
    auto line = csv_.substr(position_, line_end - position_);
    position_ = newline == std::string_view::npos ? csv_.size() : newline + 1;
    ++line_number_;

    if (!line.empty() && line.back() == '\r') {
        line.remove_suffix(1);
    }

    std::array<std::string_view, 5> fields;
    std::size_t field_start = 0;
    for (std::size_t i = 0; i < fields.size() - 1; ++i) {
        const auto comma = line.find(',', field_start);
        if (comma == std::string_view::npos) {
            malformed_line(line_number_, "expected five fields");
        }
        fields[i] = line.substr(field_start, comma - field_start);
        field_start = comma + 1;
    }
    if (line.find(',', field_start) != std::string_view::npos) {
        malformed_line(line_number_, "too many fields");
    }
    fields.back() = line.substr(field_start);

    OrderEvent event{};
    if (fields[0] == "C") {
        if (!fields[2].empty() || !fields[3].empty() || !fields[4].empty()) {
            malformed_line(line_number_, "cancel fields must be empty");
        }
        event.id = parse_integer<OrderId>(fields[1], line_number_, "id");
        event.type = EventType::Cancel;
    } else if (fields[0] == "A" || fields[0] == "M") {
        event.id = parse_integer<OrderId>(fields[1], line_number_, "id");
        if (fields[2] == "B") {
            event.side = Side::Buy;
        } else if (fields[2] == "S") {
            event.side = Side::Sell;
        } else {
            malformed_line(line_number_, "side must be B or S");
        }
        event.price = parse_integer<Price>(fields[3], line_number_, "price");
        event.qty = parse_integer<Qty>(fields[4], line_number_, "qty");
        event.type = fields[0] == "A" ? EventType::Add : EventType::Market;
    } else {
        malformed_line(line_number_, "event type must be A, M, or C");
    }

    out = event;
    return true;
}

std::vector<OrderEvent> load_events(const std::string& path) {
    const MappedFile file(path);
    const auto csv = file.view();
    std::size_t line_count = 0;
    for (const char character : csv) {
        if (character == '\n') {
            ++line_count;
        }
    }
    if (!csv.empty() && csv.back() != '\n') {
        ++line_count;
    }

    std::vector<OrderEvent> events;
    events.reserve(line_count > 0 ? line_count - 1 : 0);
    CsvEventParser parser(csv);
    OrderEvent event{};
    while (parser.next(event)) {
        events.push_back(event);
    }
    return events;
}
}  // namespace nm
