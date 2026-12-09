#pragma once
#include "csv.hpp"
#include "shared/file_guard.hpp"
#include <array>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>
#include <unistd.h>
#include <utility>

namespace csv_fuzz {
inline void require(bool ok) { if (!ok) std::abort(); }
// One file per process, reused across persistent libFuzzer iterations. Workers
// finish and mappings close before the next rewrite; FileGuard owns cleanup.
inline FileGuard& input_file() {
    static FileGuard file((std::filesystem::temp_directory_path() /
        ("csv-fuzz-" + std::to_string(getpid()) + ".csv")).string());
    return file;
}
// Two control bytes precede the CSV payload so every option varies independently.
// control: bit 0 guess delimiter, else bits 1-2 pick one; bit 3 no header, else
// bit 4 is the header row; bit 5 disables quoting; bit 6 trims ' ' and '\r'.
// policy: bits 0-1 select the variable-column policy (THROW..KEEP_NON_EMPTY).
constexpr size_t control_bytes = 2;
inline csv::CSVFormat format(uint8_t control, uint8_t policy) {
    csv::CSVFormat result;
    csv::CSVError error;
    if (control & 1) require(result.try_delimiter(std::vector<char>{',', ';', '\t', '|'}, error));
    else require(result.try_delimiter(",;\t|"[(control >> 1) & 3], error));
    if (control & 8) result.no_header();
    else result.header_row((control >> 4) & 1);
    result.quote((control & 32) == 0);
    if (control & 64) require(result.try_trim({' ', '\r'}, error));
    result.variable_columns(static_cast<csv::VariableColumnPolicy>(static_cast<int>(policy & 3) - 1));
    return result;
}
inline csv::CSVFormat format(const uint8_t* data) { return format(data[0], data[1]); }
inline std::string payload(const uint8_t* data, size_t size) {
    return std::string(reinterpret_cast<const char*>(data + control_bytes), size - control_bytes);
}
struct Result {
    std::vector<std::vector<std::string>> rows;
    std::vector<std::string> names;
    std::vector<char> delimiters, trim;
    size_t count = 0;
    int header = 0;
    char quote = 0;
    bool quoting = false;
    csv::CSVErrorCode error = csv::CSVErrorCode::None;
    std::string row_length_context;
    bool operator==(const Result&) const = default;
};
inline Result consume(std::unique_ptr<csv::CSVReader> reader, csv::CSVError error,
                      bool scheduling) {
    Result out;
    if (reader) {
        csv::CSVRow row;
        while (reader->try_read_row(row, error)) {
            std::vector<std::string> fields;
            fields.reserve(row.size());
            for (auto field : row) {
                fields.emplace_back(field.get_sv());
                (void)field.type();
                csv::CSVConversionError conversion_error;
                int64_t integer = 0;
                uint64_t natural = 0;
                double real = 0;
                bool boolean = false;
                (void)field.try_get(integer, conversion_error);
                (void)field.try_get(natural, conversion_error);
                (void)field.try_get(real, conversion_error);
                (void)field.try_get(boolean, conversion_error);
                require(fields.back() == field.get_sv());
            }
            out.rows.push_back(std::move(fields));
            if (scheduling && (out.rows.size() % 127 == 0)) std::this_thread::yield();
        }
        // Move construction joins even when a consumer-side row-policy error
        // stopped reading early. Inspect terminal status only after that join.
        reader = std::make_unique<csv::CSVReader>(std::move(*reader));
        require(!reader->try_read_row(row, error));
        const auto resolved = reader->get_format();
        out.names = reader->get_col_names();
        out.delimiters = resolved.get_possible_delims();
        out.trim = resolved.get_trim_chars();
        out.header = resolved.get_header();
        out.quote = resolved.get_quote_char();
        out.quoting = resolved.is_quoting_enabled();
        out.count = reader->n_rows();
        reader.reset();
    }
    out.error = error.code;
    if (error.code == csv::CSVErrorCode::RowLengthMismatch)
        out.row_length_context = error.context;
    return out;
}
inline Result stream(const std::string& bytes, csv::CSVFormat config, bool scheduling) {
    std::istringstream source(bytes);
    csv::CSVError error;
    auto reader = csv::CSVReader::try_open(source, error, config);
    return consume(std::move(reader), error, scheduling);
}
inline void equal(const Result& expected, const Result& actual, const char* backend, bool threaded) {
    if (expected == actual) return;
    std::fprintf(stderr, "CSV differential mismatch: backend=%s threaded=%d rows=%zu/%zu count=%zu/%zu error=%d/%d\n",
        backend, static_cast<int>(threaded), expected.rows.size(), actual.rows.size(),
        expected.count, actual.count, static_cast<int>(expected.error), static_cast<int>(actual.error));
    std::abort();
}
template<size_t... Slots>
inline void check_projection(std::unique_ptr<csv::CSVReader> reader, csv::CSVError error,
                             const Result& reference, const char* backend, bool threaded,
                             bool require_repair, const std::array<size_t, sizeof...(Slots)>& columns,
                             std::index_sequence<Slots...>) {
    auto check = [backend, threaded](bool ok, const char* description, size_t row) {
        if (ok) return;
        std::fprintf(stderr, "CSV bound differential mismatch: backend=%s threaded=%d row=%zu check=%s\n",
            backend, static_cast<int>(threaded), row, description);
        std::abort();
    };
    size_t row = 0;
    const auto has_columns = [&](const auto& fields) { return ((columns[Slots] < fields.size()) && ...); };
    csv::CSVErrorCode terminal_error = reference.error;
    size_t terminal_count = reference.count;
    if (reader) {
        // A view keeps the projection small even for long fields. Compare it
        // before the next read reuses the binding's storage.
        std::array<csv::string_view, sizeof...(Slots)> values{};
        auto binding = reader->try_bind_columns(error, csv::column(columns[Slots], values[Slots])...);
        check(!error, "binding", row);
        while (reader->try_read_row(binding, error)) {
            check(row < reference.rows.size(), "extra row", row);
            const auto& fields = reference.rows[row];
            check(has_columns(fields) && ((values[Slots] == fields[columns[Slots]]) && ...),
                "selected fields", row);
            ++row;
            if (threaded && (row % 127 == 0)) std::this_thread::yield();
        }
        if (row < reference.rows.size()) {
            // KEEP can accept rows shorter than the projection, including a
            // blank record. A binding stops at the first missing column.
            check(!has_columns(reference.rows[row]), "missing rows", row);
            terminal_error = csv::CSVErrorCode::IndexOutOfBounds;
            terminal_count = row;
        }
        // Moving a reader ends an active binding, so join without retrying it.
        reader = std::make_unique<csv::CSVReader>(std::move(*reader));
        check(reader->n_rows() == terminal_count, "reader count", row);
        if (require_repair && threaded) {
            const auto diagnostics = reader->speculative_diagnostics();
            check(diagnostics.validation_repairs > 0, "validation repair", row);
        }
    } else {
        check(reference.rows.empty(), "missing rows", row);
    }
    check(error.code == terminal_error, "terminal error code", row);
    if (error.code == csv::CSVErrorCode::RowLengthMismatch)
        check(error.context == reference.row_length_context, "terminal row length context", row);
}

enum class Projection { None, Ordinary, Repair };

inline Result compare(const std::string& bytes, csv::CSVFormat config, Projection projection = Projection::None) {
    auto& file = input_file();
    {
        std::ofstream output(file.filename, std::ios::binary | std::ios::trunc);
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        output.close();
        require(bool(output));
    }
    config.threading(false);
    auto baseline = stream(bytes, config, false);
    const bool project_two = projection == Projection::Ordinary &&
        (baseline.names.size() >= 2 || (!baseline.rows.empty() && baseline.rows.front().size() >= 2));
    for (bool threaded : {false, true}) {
        config.threading(threaded);
        equal(baseline, stream(bytes, config, threaded), "stream", threaded);
        csv::CSVError error;
        auto reader = csv::CSVReader::try_open(file.filename, error, config);
        equal(baseline, consume(std::move(reader), error, threaded), "mmap", threaded);
        auto project = [&]<size_t N>(const std::array<size_t, N>& columns, bool require_repair) {
            const std::make_index_sequence<N> slots;
            std::istringstream source(bytes);
            reader = csv::CSVReader::try_open(source, error, config);
            check_projection(std::move(reader), error, baseline, "stream", threaded, require_repair, columns, slots);
            reader = csv::CSVReader::try_open(file.filename, error, config);
            check_projection(std::move(reader), error, baseline, "mmap", threaded, require_repair, columns, slots);
        };
        if (projection == Projection::Repair) {
            project(std::array<size_t, 2>{2, 0}, true);
        } else if (projection == Projection::Ordinary) {
            if (project_two) project(std::array<size_t, 2>{1, 0}, false);
            else project(std::array<size_t, 1>{0}, false);
        }
    }
    return baseline;
}
}
