#pragma once

#include <string>
#include <vector>

namespace csv_bench {
    struct Analysis;
    struct IdAggregation;
    struct Trade;

    void arrow_analysis(const std::string& path, Analysis& result, int workers);
    IdAggregation arrow_ids(const std::string& path, int workers);
    std::vector<Trade> arrow_trades(const std::string& path, int workers);
}
