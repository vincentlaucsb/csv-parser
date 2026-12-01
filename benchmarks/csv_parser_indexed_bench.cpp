#include "csv_indexed.hpp"
#include <chrono>
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: csv_parser_indexed_bench <csv-with-header>\n";
        return 1;
    }
    using Clock = std::chrono::steady_clock;
    using Milliseconds = std::chrono::duration<double, std::milli>;
    const auto start = Clock::now();
    csv::CSVFormat format;
    format.header_row(0);
    csv::CSVError error;
    auto editor = csv::IndexedCSV::try_open(argv[1], error, format);
    if (editor) editor->try_advance(64, error);
    if (!error) editor->try_read_rows(0, 64, error);
    const auto page_ready = Clock::now();
    while (!error && !editor->complete()) editor->try_advance(4096, error);
    const auto index_ready = Clock::now();
    if (!error && editor->row_count()) editor->try_set_cell(editor->row_count() - 1, 0, "edited", error);
    const auto edited = Clock::now();
    if (error) {
        std::cerr << error.message() << '\n';
        return 1;
    }
    std::cout << "rows,first_page_ms,complete_index_ms,first_edit_ms\n"
              << editor->row_count() << ',' << Milliseconds(page_ready - start).count() << ','
              << Milliseconds(index_ready - start).count() << ','
              << Milliseconds(edited - index_ready).count() << '\n';
}
