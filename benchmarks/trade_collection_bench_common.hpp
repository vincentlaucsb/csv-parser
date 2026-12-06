#pragma once

#include <csv.hpp>

#include <cstddef>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace csv_bench {
    struct Trade {
        std::string note;
        int quantity = 0;
        double amount = 0;
    };
}

template<>
struct csv::record_traits<csv_bench::Trade> {
    template<class Bind>
    static void columns(Bind bind) {
        using csv_bench::Trade;
        bind(csv::column("note", &Trade::note),
             csv::column("quantity", &Trade::quantity),
             csv::column("amount", &Trade::amount));
    }
};

namespace csv_bench {
    inline csv::CSVFormat trade_collection_format(std::size_t workers) {
        csv::CSVFormat format;
        format.delimiter(',').header_row(0)
            .variable_columns(csv::VariableColumnPolicy::THROW)
            .threading(workers > 1)
            .speculative_parallel_threads(workers)
            .speculative_parallel_min_bytes(0);
        return format;
    }

    inline void check_workers(const csv::CSVReader& reader, std::size_t workers) {
        if (reader.parse_worker_count() != workers) {
            throw std::runtime_error("CSV reader did not activate the requested worker count.");
        }
    }

    inline std::vector<Trade> collect_trades(const std::string& path, const csv::CSVFormat& format,
                                            std::size_t workers, std::size_t* chunks = nullptr) {
        csv::CSVReader reader(path, format);
        check_workers(reader, workers);
        auto rows = reader.rows<Trade>();
        std::vector<Trade> trades(
            std::make_move_iterator(rows.begin()), std::make_move_iterator(rows.end()));
        if (chunks) {
            *chunks = reader.speculative_diagnostics().chunks;
        }
        return trades;
    }
}
