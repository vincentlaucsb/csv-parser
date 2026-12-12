#pragma once

#include "field_checksum.hpp"

#include <csv.hpp>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace csv_bench {
    struct Trade {
        std::string note;
        int quantity = 0;
        double amount = 0;
    };

    inline void add_trade_checksum(Fnv64& hash, csv::string_view note, int quantity, double amount) {
        static_assert(std::numeric_limits<double>::is_iec559);
        hash.add_field(note);
        hash.add_u64(static_cast<std::uint64_t>(quantity));
        hash.add_u64(std::bit_cast<std::uint64_t>(amount));
    }

    inline std::uint64_t trade_checksum(const std::vector<Trade>& trades) {
        Fnv64 hash;
        for (const auto& trade : trades) {
            add_trade_checksum(hash, trade.note, trade.quantity, trade.amount);
        }
        return hash.value();
    }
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
    inline csv::CSVFormat trade_collection_format(std::size_t workers, bool guess = false) {
        auto format = guess ? csv::CSVFormat::guess_csv() : csv::CSVFormat();
        if (!guess) format.delimiter(',').header_row(0);
        format.variable_columns(csv::VariableColumnPolicy::THROW)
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

    // Keep the iterator collector above unchanged as the benchmark control.
    template<class Row, bool DirectVector>
    inline std::vector<Row> collect_batch(const std::string& path, const csv::CSVFormat& format,
                                          std::size_t workers, std::size_t* chunks = nullptr) {
        csv::CSVReader reader(path, format);
        check_workers(reader, workers);
        auto rows = [&]() {
            if constexpr (DirectVector) {
                return std::vector<Row>(reader);
            } else {
                std::vector<Row> out;
                reader.read_chunk(out, out.max_size());
                return out;
            }
        }();
        if (chunks) {
            *chunks = reader.speculative_diagnostics().chunks;
        }
        return rows;
    }
}
