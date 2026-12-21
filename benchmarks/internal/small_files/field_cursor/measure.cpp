#include "trade_collection_bench_common.hpp"
#include "mixed_record.hpp"
#include <bit>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <iostream>

using namespace csv::internals;
using namespace csv::internals::parser;
using Clock = std::chrono::steady_clock;

struct Counts {
    double amount = 0;
    int quantity = 0;
    size_t rows = 0, columns = 0;
    double sum = 0;
};
#ifdef FIELD
// The field-only experiment omitted the additional record context.
template <auto Member, typename... Context>
const char* prefix(void* row, const char* start, const char* end, Context...) {
    BoundCursor cursor{};
    cursor.pos = start;
    cursor.end = end;
    return cursor.read(static_cast<Counts *>(row)->*Member) ? cursor.pos : nullptr;
}
#endif

// Exclude the header and all setup from the scanner timing.
void scan(const std::string &path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    std::string data(input.tellg(), '\0');
    input.seekg(0);
    input.read(data.data(), data.size());
    auto start = data.find('\n') + 1;
    csv::string_view bytes(data.data() + start, data.size() - start);
    const std::vector<size_t> cols{4, 5};
    const auto flags = make_parse_flags(',', '"');
    WhitespaceMap ws{};
    double seconds = 0;
    for (int i = 0; i <= 5; ++i) {
        Counts counters{};
#ifdef FIELD
        const BoundRowSink::Read readers[]{prefix<&Counts::amount>, prefix<&Counts::quantity>};
#endif
        BoundRowSink sink{cols,
#ifdef FIELD
                          readers,
                          &counters,
#endif
                          nullptr,
                          &counters,
                          [](void *) {},
                          [](void *context, size_t slot, csv::string_view text) {
                              auto &totals = *static_cast<Counts *>(context);
                              const auto status = slot ? stage_bound_value(text, totals.quantity)
                                                       : stage_bound_value(text, totals.amount);
                              if (status != csv::CSVConversionError::None)
                                  throw std::runtime_error("conversion");
                          },
                          [](void *context, size_t width, csv::string_view, size_t) {
                              auto &totals = *static_cast<Counts *>(context);
                              totals.rows++;
                              totals.columns += width;
                              totals.sum += totals.amount + totals.quantity;
                          }};
        BoundScanner scanner(flags, ws);
        auto started = Clock::now();
        auto result = scanner.parse_chunk(bytes, {}, sink);
        auto elapsed = std::chrono::duration<double>(Clock::now() - started).count();
        if (counters.columns != 8 * counters.rows || result.complete_prefix_length != bytes.size())
            throw std::runtime_error("bad scan");
        if (i)
            seconds += elapsed;
        if (i == 5)
            std::cout << seconds / 5 << " " << counters.rows << " " << static_cast<uint64_t>(counters.sum)
                      << " 0";
    }
}

// The timer stops before verification and vector destruction.
template <class Row> void collect(const std::string &path, size_t workers, bool guess) {
    auto format = csv_bench::trade_collection_format(workers, guess);
    size_t chunks = 0;
    auto started = Clock::now();
    auto rows = csv_bench::collect_batch<Row, true>(path, format, workers, &chunks);
    double seconds = std::chrono::duration<double>(Clock::now() - started).count();
    uint64_t hash = 14695981039346656037ULL;
    if constexpr (std::is_same_v<Row, csv_bench::Trade>)
        hash = csv_bench::trade_checksum(rows);
    else {
        auto mix = [&](uint64_t value) { hash = (hash ^ value) * 1099511628211ULL; };
        int i = 0;
        for (const auto &row : rows) {
            if (!verify_mixed(row, ++i))
                throw std::runtime_error("invalid data");
            mix(row.id);
            mix(row.units);
            mix(std::bit_cast<uint32_t>(row.rate));
            mix(std::bit_cast<uint64_t>(row.price));
            mix(std::bit_cast<uint64_t>(double(row.total)));
            mix(row.active);
            mix(row.at.time_since_epoch().count());
            mix(row.day.count());
            for (unsigned char byte : row.note)
                mix(byte);
            mix(row.balance);
            if (i == 500000)
                i = 0;
        }
    }
    std::cout << seconds << " " << rows.size() << " " << hash << " " << chunks;
}

int main(int argc, char **argv) {
    if (argc != 4)
        return 2;
    std::cout << std::setprecision(16);
    std::string name = argv[1];
    if (name == "scan")
        scan(argv[2]);
    else if (name == "mixed")
        collect<Mixed>(argv[2], std::stoul(argv[3]), false);
    else
        collect<csv_bench::Trade>(argv[2], std::stoul(argv[3]), name == "guess");
#ifdef PROBE
    for (auto &count : csv::internals::parser::counts)
        std::cout << " " << count.load();
#endif
    std::cout << std::endl;
}
