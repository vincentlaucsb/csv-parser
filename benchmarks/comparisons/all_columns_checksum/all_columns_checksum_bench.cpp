#include "bench_common.hpp"
#include "field_checksum.hpp"
#include "scan_fields.hpp"

namespace {
    void BM_csv_parser_checksum_all_8col(benchmark::State& state) {
        const auto workers = static_cast<std::size_t>(state.range(0));
        const auto format = csv_bench::trade_collection_format(workers);
        csv_bench::benchmark_checksum(state, [&](const std::string& path) {
            csv_bench::Fnv64 hash;
            const auto rows = csv_bench::scan_fields(path, format, workers, hash);
            return csv_bench::ChecksumResult{rows, hash.value()};
        });
    }

    BENCHMARK(BM_csv_parser_checksum_all_8col)->Arg(1)
#if CSV_ENABLE_THREADS
        ->Arg(4)->Arg(12)
#endif
        ->UseRealTime()->Unit(benchmark::kMillisecond);
}
