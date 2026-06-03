#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "core/types.h"

namespace nm {
class CsvEventParser {
public:
    explicit CsvEventParser(std::string_view csv) noexcept;

    bool next(OrderEvent& out);

private:
    std::string_view csv_;
    std::size_t position_ = 0;
    std::size_t line_number_ = 1;
};

std::vector<OrderEvent> load_events(const std::string& path);
}  // namespace nm
