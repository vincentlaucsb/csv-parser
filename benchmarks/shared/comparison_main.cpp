#include "bench_common.hpp"
#include "comparison_commands.hpp"

int main(int argc, char** argv) {
    try {
        if (argc == 5 && std::string_view(argv[1]) == "--analyze") {
            csv_bench::benchmark_analysis(argv[2], argv[3], argv[4]);
            return 0;
        }
        if (argc == 4 && std::string_view(argv[1]) == "--vehicle-id") {
            csv_bench::benchmark_vehicle_id(argv[2], argv[3]);
            return 0;
        }
#if defined(CSV_BENCH_HAS_STRASSER) || defined(CSV_BENCH_HAS_GLAZE) || defined(CSV_BENCH_HAS_ZSV) || defined(CSV_BENCH_HAS_ARROW)
        if (argc == 4 && std::string_view(argv[1]) == "--verify-trade-peer") {
            csv_bench::verify_trade_peer(argv[2], argv[3]);
            return 0;
        }
#endif
        return csv_bench::benchmark_main(argc, argv);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
