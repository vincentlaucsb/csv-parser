#include <csv_document.hpp>
#include <algorithm>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
    using Clock = std::chrono::steady_clock;
    double ms(Clock::time_point start, Clock::time_point end) {
        return std::chrono::duration<double, std::milli>(end - start).count();
    }

    constexpr auto status = "csv_bench_status";
    constexpr auto edited = "edited, \"last\"";
    constexpr auto pending = "pending";
    constexpr auto reviewed = "reviewed";

    // Check both saved files with the sequential reader outside the timers.
    // Comparing every field also catches lost quoting, reordered rows and
    // changes to unedited data beyond the initial page.
    void verify(const char* input, const char* sparse, const char* projected, csv::CSVFormat format,
                size_t count, const std::vector<std::string>& inserted) {
        csv::CSVReader original(input, format), cells(sparse, format), output(projected, format);
        auto names = original.get_col_names();
        if (names != cells.get_col_names()) throw std::runtime_error("Sparse header changed");
        const auto width = names.size();
        names.insert(names.begin() + 1, status);
        if (names != output.get_col_names()) throw std::runtime_error("Projected header mismatch");

        csv::CSVRow source, changed, row;
        for (size_t i = 0; i < count; ++i) {
            if (i == count / 2) {
                if (!output.read_row(row) || row.size() != inserted.size())
                    throw std::runtime_error("Missing inserted row");
                for (size_t j = 0; j < inserted.size(); ++j)
                    if (row[j].get_sv() != csv::string_view(inserted[j]))
                        throw std::runtime_error("Inserted field mismatch");
            }
            if (!original.read_row(source) || !cells.read_row(changed) || !output.read_row(row) ||
                source.size() != width || changed.size() != width || row.size() != width + 1)
                throw std::runtime_error("Expected rectangular CSV at data row " + std::to_string(i));
            if (row[1].get_sv() != csv::string_view(i == 0 ? reviewed : pending))
                throw std::runtime_error("Column default or override mismatch");
            for (size_t j = 0; j < width; ++j) {
                const auto expected = (i == count - 1 && j == 0) ? csv::string_view(edited) : source[j].get_sv();
                if (changed[j].get_sv() != expected || row[j + (j != 0)].get_sv() != expected)
                    throw std::runtime_error("Saved value mismatch at data row " + std::to_string(i));
            }
        }
        if (original.read_row(source) || cells.read_row(changed) || output.read_row(row))
            throw std::runtime_error("Extra rows after editing");
    }
}

int main(int argc, char** argv) try {
    if (argc != 4) {
        std::cerr << "usage: csv_document_bench input.csv new-sparse.csv new-projected.csv\n";
        return 1;
    }
    csv::CSVFormat format;
    format.delimiter(',').header_row(0).threading(false).variable_columns(csv::VariableColumnPolicy::KEEP);
    const auto start = Clock::now();
    csv::Document doc(argv[1], format);
    const auto page = doc.read_rows(0, 500);
    const auto first = Clock::now();
    const auto available = doc.available_rows();
    const auto count = doc.n_rows();
    const auto indexed = Clock::now();
    if (!count || !doc.n_cols() || page.size() != (std::min)(count, size_t(500)) || available != page.size())
        throw std::runtime_error("Expected a nonempty first page and an incremental index");
    doc.set_cell(count - 1, 0, edited);
    const auto cell = Clock::now();
    doc.write(argv[2]);
    const auto sparse = Clock::now();
    doc.insert_column(1, status, pending);
    const auto column = Clock::now();
    doc.set_cell(0, 1, reviewed);
    std::vector<std::string> inserted(doc.n_cols());
    for (size_t i = 0; i < inserted.size(); ++i) inserted[i] = "new," + std::to_string(i);
    const auto before_insert = Clock::now();
    doc.insert_row(count / 2, inserted);
    const auto inserted_at = Clock::now();
    doc.write(argv[3]);
    const auto saved = Clock::now();
    verify(argv[1], argv[2], argv[3], format, count, inserted);

    std::cout << "rows,first_page_ms,complete_index_ms,edit_last_ms,sparse_save_ms,"
                 "insert_column_ms,insert_row_ms,projected_save_ms\n"
              << count << ',' << ms(start, first) << ',' << ms(start, indexed) << ','
              << ms(indexed, cell) << ',' << ms(cell, sparse) << ',' << ms(sparse, column) << ','
              << ms(before_insert, inserted_at) << ',' << ms(inserted_at, saved) << '\n';
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
