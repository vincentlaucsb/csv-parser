#pragma once

#include <string>
#include <string_view>

namespace csv_bench {
    void benchmark_analysis(std::string_view engine, std::string_view workload, const std::string& path);
    void benchmark_vehicle_id(std::string_view engine, const std::string& path);

#if defined(CSV_BENCH_HAS_STRASSER) || defined(CSV_BENCH_HAS_GLAZE) || defined(CSV_BENCH_HAS_ZSV) || defined(CSV_BENCH_HAS_ARROW)
    void verify_trade_peer(std::string_view engine, const std::string& path);
#endif
}
