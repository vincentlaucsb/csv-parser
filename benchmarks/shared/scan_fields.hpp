#pragma once

#include "trade_collection_bench_common.hpp"

namespace csv_bench {
    template<class Accumulator>
    std::uint64_t scan_fields(const std::string& path, const csv::CSVFormat& format,
                              std::size_t workers, Accumulator& accumulator) {
        csv::CSVReader reader(path, format);
        csv_bench::check_workers(reader, workers);
        if (reader.get_col_names().size() != 8) {
            throw std::runtime_error("CSV checksum input must have an eight-column header.");
        }

        std::uint64_t rows = 0;
        csv::CSVRow row;
        while (reader.read_row(row)) {
            for (auto field : row.to_sv_range()) {
                accumulator.add_field(field);
            }
            ++rows;
        }
        return rows;
    }
}
