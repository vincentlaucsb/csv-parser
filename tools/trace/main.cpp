#include <csv.hpp>
#include <iostream>

struct Entry {
    int id = 0;
    csv::string_view name;
};

int main(int argc, char** argv) {
    if (argc != 10) return 2;
#ifdef CSV_TRACE_CAPTURE
    auto& trace = csv_trace::recorder;
#if defined(CSV_SIMD_AVX2)
    const char* backend = "AVX2";
#elif defined(CSV_SIMD_SSE2)
    const char* backend = "SSE2";
#elif defined(CSV_SIMD_NEON)
    const char* backend = "NEON";
#elif defined(CSV_NO_SIMD)
    const char* backend = "Scalar";
#else
#error The trace requires a supported SIMD backend or CSV_NO_SIMD
#endif
#if CSV_SIMD_ENABLED
    trace.width = csv::internals::simd::scan_width;
#endif
    trace.cap = std::stoul(argv[6]);
    trace.page = std::stoul(argv[7]);
#endif
#ifndef CSV_TRACE_CAPTURE
    size_t count = 0;
#endif
    csv::CSVFormat format;
    format.delimiter(argv[4][0]).header_row(0).variable_columns(csv::VariableColumnPolicy::THROW);
    if (argv[5][0]) format.quote(argv[5][0]);
    else format.quote(false);
    format.chunk_size(std::stoul(argv[8]));
    csv::CSVError error;
    uint64_t digest = 0;
    auto reader = csv::CSVReader::try_open(argv[1], error, format);
    if (reader && std::string(argv[9]) == "rows") {
        csv::CSVRow row;
        while (reader->try_read_row(row, error)) {
#ifdef CSV_TRACE_CAPTURE
            CSV_TRACE_CAPTURE(read, row.byte_offset(), row.size());
#else
            ++count;
#endif
            digest = digest * 131 + row.size();
            for (size_t i = 0; i < row.size(); ++i) {
                const auto value = row[i].get_sv();
                digest = digest * 131 + value.size();
                for (unsigned char byte : value) digest = digest * 131 + byte;
            }
        }
    } else if (reader) {
        Entry entry;
        auto binding = reader->try_bind_columns(error, csv::column(argv[2], entry.id),
            csv::column(argv[3], entry.name));
        if (!error) {
            while (reader->try_read_row(binding, error)) {
#ifndef CSV_TRACE_CAPTURE
                ++count;
#else
                CSV_TRACE_CAPTURE(publish, entry.id, entry.name.data(), entry.name.size());
#endif
                digest = digest * 131 + static_cast<uint64_t>(entry.id);
                digest = digest * 131 + entry.name.size();
                for (unsigned char byte : entry.name) digest = digest * 131 + byte;
            }
        }
    }
#ifdef CSV_TRACE_CAPTURE
    if (error) trace.failure({__FILE__, __LINE__});
    trace.write(backend, digest, error ? error.message() : "");
#else
    std::cout << count << ' ' << digest << '\n' << (error ? error.message() : "");
#endif
}
