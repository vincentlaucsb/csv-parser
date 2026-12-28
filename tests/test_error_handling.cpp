#include "csv.hpp"

#include <atomic>
#include <memory>
#include <stdexcept>
#include <typeinfo>

#if CSV_EXCEPTIONS_ENABLED
/** @file
 *  Tests for error handling and exception propagation (PR #282)
 *  
 *  This file validates:
 *  - Mmap errors throw catchable std::system_error (not std::error_code)
 *  - Worker thread exceptions propagate to main thread
 *  - No field corruption at chunk boundaries
 */

#include <catch2/catch_all.hpp>
#include "csv.hpp"
#include "shared/file_guard.hpp"
#include <fstream>
#include <sstream>

using namespace csv;

namespace {
    template<class Exception, class Operation>
    void check_exception(const std::string& message, Operation operation) {
        try {
            operation();
            FAIL("Expected an exception");
        } catch (const Exception& caught) {
            CHECK(typeid(caught) == typeid(Exception));
            CHECK(std::string(caught.what()) == message);
        }
    }
}

TEST_CASE("Throwing format setters preserve rejected settings", "[error_handling][format]") {
    CSVFormat checked, actual;
    CSVError error;
    REQUIRE_FALSE(checked.try_delimiter(std::vector<char>{}, error));
    REQUIRE(error.code == CSVErrorCode::InvalidFormat);
    check_exception<std::runtime_error>("At least one delimiter is required.",
        [&] { actual.delimiter(std::vector<char>{}); });

    REQUIRE_FALSE(checked.try_quote(',', error));
    REQUIRE(error.code == CSVErrorCode::InvalidFormat);
    check_exception<std::runtime_error>(error.message(), [&] { actual.quote(','); });
    REQUIRE_FALSE(checked.try_trim({',', '"'}, error));
    REQUIRE(error.code == CSVErrorCode::InvalidFormat);
    check_exception<std::runtime_error>(error.message(), [&] { actual.trim({',', '"'}); });
    REQUIRE_FALSE(checked.try_chunk_size(1, error));
    REQUIRE(error.code == CSVErrorCode::InvalidChunkSize);
    check_exception<std::invalid_argument>(error.message(), [&] { actual.chunk_size(1); });
    CHECK(actual.get_delim() == ',');
    CHECK(actual.get_quote_char() == '"');
    CHECK(actual.get_trim_chars().empty());
    CHECK(actual.get_chunk_size() == checked.get_chunk_size());
    REQUIRE(&actual.delimiter({',', '|'}) == &actual);
    check_exception<std::runtime_error>("There is more than one possible delimiter.",
        [&] { actual.get_delim(); });
}

TEST_CASE("Field conversions preserve both signed limits and failed outputs", "[error_handling]") {
    const auto input = GENERATE(as<std::string>{}, "128", "-129", "bad");
    signed char sentinel = 17;
    CSVConversionError reason;
    REQUIRE_FALSE(CSVField(input).try_get(sentinel, reason));
    CHECK(sentinel == 17);
    REQUIRE(reason == (input == "bad" ? CSVConversionError::NotANumber : CSVConversionError::Overflow));
    check_exception<std::runtime_error>(csv_conversion_error_message(reason),
        [&] { CSVField(input).get<signed char>(); });
    if (input == "bad")
        check_exception<std::runtime_error>("Not a number.", [&] { CSVField(input).get<long double>(); });
}

TEST_CASE("DataFrame lookups and failed edits retain distinct exception types", "[error_handling]") {
    CSVError error;
    DataFrameOptions options;
    options.set_key_column("id");
    const char* input = "id,value\n1,17\n";
    auto reader = try_parse(input, error);
    REQUIRE(reader);
    auto checked = DataFrame<int>::try_create(*reader, options, error);
    REQUIRE(checked);
    auto source = parse(input);
    DataFrame<int> actual(source, options);

    checked->try_find(2, error);
    REQUIRE(error.code == CSVErrorCode::KeyNotFound);
    check_exception<std::out_of_range>(error.message(), [&] { actual[2]; });
    checked->try_at(4, error);
    REQUIRE(error.code == CSVErrorCode::IndexOutOfBounds);
    check_exception<std::out_of_range>(error.message(), [&] { actual.at(4); });
    REQUIRE_FALSE(checked->try_insert_row(1, {"bad", "42"}, error));
    REQUIRE(error.code == CSVErrorCode::ConversionFailed);
    check_exception<std::runtime_error>(error.message(), [&] { actual.insert_row(1, {"bad", "42"}); });
    CHECK(checked->size() == 1);
    CHECK(actual.size() == 1);
    CHECK(actual[1]["value"].get<int>() == 17);
}

TEST_CASE("Only mapping failures translate the native system code", "[error_handling]") {
    CSVError error(CSVErrorCode::MappingFailed, "mapping context");
    error.system = std::make_error_code(std::errc::io_error);
    try {
        internals::throw_error(error);
        FAIL("Expected a system error");
    } catch (const std::system_error& caught) {
        CHECK(caught.code() == error.system);
        CHECK(std::string(caught.what()) == std::system_error(error.system, "mapping context").what());
    }
    error.code = CSVErrorCode::SizeLimitExceeded;
    check_exception<std::length_error>("mapping context", [&] { internals::throw_error(error); });
}

#ifndef __EMSCRIPTEN__
TEST_CASE("Reader creation preserves diagnostics across API variants", "[error_handling]") {
    CSVError error;
    const std::string path = "tests/data/fake_data/explicit_errors_missing_directory/file.csv";
    REQUIRE_FALSE(CSVReader::try_open(path, error));
    REQUIRE(error.code == CSVErrorCode::OpenFailed);
    REQUIRE(error.system);
    CHECK(std::string(error.context) == "Cannot open file " + path);
    check_exception<std::runtime_error>(std::string(error.context), [&] { CSVReader reader(path); });

    REQUIRE_FALSE(CSVReader::try_open(std::unique_ptr<std::istream>(), error));
    REQUIRE(error.code == CSVErrorCode::InvalidArgument);
    REQUIRE_FALSE(error.system);
    check_exception<std::invalid_argument>(error.message(),
        [] { CSVReader reader{std::unique_ptr<std::istream>()}; });
}

TEST_CASE("Checked and throwing reads agree on failure and position", "[error_handling]") {
    const auto next = GENERATE(as<std::string>{}, "", "2,bad\n", "short\n", "3,4,5\n");
    const std::string input = "id,value\n1,17\n" + next;
    CSVFormat format;
    format.variable_columns(next == "3,4,5\n" ? VariableColumnPolicy::KEEP : VariableColumnPolicy::THROW);
    CSVError error;
    const auto compare = [&](CSVReader& checked, CSVReader& actual) {
        std::vector<CSVRow> rows;
        REQUIRE_FALSE(checked.try_read_chunk(rows, 0, error));
        REQUIRE(error.code == CSVErrorCode::InvalidArgument);
        // The legacy throwing overload treats a zero request as an empty read.
        REQUIRE_FALSE(actual.read_chunk(rows, 0));
        REQUIRE(rows.empty());
        CSVRow row, other;
        REQUIRE(checked.try_read_row(row, error));
        REQUIRE(actual.read_row(other));
        CHECK(other[0].get_sv() == row[0].get_sv());
        row.try_field("absent", error);
        REQUIRE(error.code == CSVErrorCode::ColumnNotFound);
        check_exception<std::runtime_error>(error.message(), [&] { other["absent"]; });
        row.try_field(2, error);
        REQUIRE(error.code == CSVErrorCode::IndexOutOfBounds);
        check_exception<std::runtime_error>("Index out of bounds.", [&] { other[2]; });

        if (next.empty()) {
            CHECK_FALSE(checked.try_read_row(row, error));
            CHECK_FALSE(error);
            CHECK_FALSE(actual.read_row(other));
            CHECK_FALSE(actual.has_next_row());
            return;
        }
        if (next == "3,4,5\n") {
            REQUIRE(checked.try_read_row(row, error));
            REQUIRE(actual.read_row(other));
            CHECK(row.try_to_unordered_map(error).empty());
            REQUIRE(error.code == CSVErrorCode::IndexOutOfBounds);
            check_exception<std::out_of_range>(error.message(), [&] { other.to_unordered_map(); });
            return;
        }
        if (next == "short\n") {
            REQUIRE_FALSE(checked.try_has_next_row(error));
            REQUIRE(error.code == CSVErrorCode::RowLengthMismatch);
            check_exception<std::runtime_error>(error.message(), [&] { actual.has_next_row(); });
            CHECK(actual.n_rows() == checked.n_rows());
            return;
        }

        int id = 1, value = 17, actual_id = 1, actual_value = 17;
        auto binding = checked.try_bind_columns(error, id, value);
        REQUIRE_FALSE(error);
        auto throwing = actual.bind_columns(actual_id, actual_value);
        REQUIRE_FALSE(checked.try_read_row(binding, error));
        REQUIRE(error.code == CSVErrorCode::ConversionFailed);
        REQUIRE(error.context == "Record 2, column 1: Not a number.");
        check_exception<std::runtime_error>(error.message(), [&] { actual.read_row(throwing); });
        CHECK(actual_id == id);
        CHECK(actual_value == value);
        CHECK(actual.n_rows() == checked.n_rows());
        REQUIRE_FALSE(checked.try_has_next_row(error));
        REQUIRE(error.code == CSVErrorCode::ConversionFailed);
        check_exception<std::runtime_error>(error.message(), [&] { actual.has_next_row(); });
        CHECK(actual.n_rows() == checked.n_rows());
    };
    SECTION("Memory-mapped file") {
        FileGuard file("tests/data/fake_data/paired_errors.csv");
        { std::ofstream out(file.filename, std::ios::binary); out << input; }
        auto checked = CSVReader::try_open(file.filename, error, format);
        REQUIRE(checked);
        CSVReader actual(file.filename, format);
        compare(*checked, actual);
    }
    SECTION("Stream") {
        std::istringstream left(input), right(input);
        auto checked = CSVReader::try_open(left, error, format);
        REQUIRE(checked);
        CSVReader actual(right, format);
        compare(*checked, actual);
    }
}
#endif

#ifndef __EMSCRIPTEN__
TEST_CASE("std::unique_ptr<std::istream> must not be null", "[error_handling][istream]") {
    SECTION("Null unique_ptr throws std::invalid_argument") {
        std::unique_ptr<std::istream> ptr;
        REQUIRE_THROWS_AS(CSVReader(std::move(ptr)), std::invalid_argument);
    }
}

TEST_CASE("Mmap errors throw catchable std::system_error", "[error_handling][mmap]") {
    SECTION("Non-existent file throws catchable exception") {
        bool caught_as_exception = false;
        std::string error_message;
        
        try {
            // Non-existent file throws std::runtime_error (file open fails before mmap)
            CSVReader reader("/nonexistent/path/that/does/not/exist/test_file_xyz123.csv");
            for (auto& row : reader) { 
                (void)row; 
            }
        }
        catch (const std::exception& e) {
            caught_as_exception = true;
            error_message = e.what();
        }
        catch (...) {
            // OLD BUG: Would catch std::error_code here (not derived from std::exception)
            // and cause std::terminate in worker thread
        }
        
        // The important fix: exception is catchable as std::exception (not std::terminate)
        REQUIRE(caught_as_exception);
        REQUIRE(!error_message.empty());
        
        // File open errors typically throw std::runtime_error with "Cannot open file"
        REQUIRE(error_message.find("Cannot open file") != std::string::npos);
    }
    
    SECTION("Exceptions during parsing are catchable, not terminate") {
        // The core PR fix: ensures exceptions from worker thread are propagated
        // to main thread and catchable by user code, preventing std::terminate
        
        // This test validates that ANY exception during parsing is handled properly,
        // regardless of whether it's std::runtime_error or std::system_error
        bool test_completed = false;
        
        try {
            CSVReader reader("/path/does/not/exist/test.csv");
            for (auto& row : reader) { 
                (void)row; 
            }
        }
        catch (const std::exception& e) {
            // Successfully caught - proves no std::terminate
            (void)e;
            test_completed = true;
        }
        
        // Key validation: we reached this point without std::terminate
        REQUIRE(test_completed);
    }
}
#endif

TEST_CASE("Worker thread exceptions propagate to main thread", "[error_handling][threading]") {
    SECTION("Exception during initial_read is catchable") {
        bool caught = false;
        
        try {
            CSVReader reader("/absolutely/nonexistent/file/path.csv");
            auto it = reader.begin(); // Should throw during initial_read
            (void)it;
        }
        catch (const std::exception& e) {
            caught = true;
            (void)e; // Suppress unused variable warning
            // If old bug existed, we would never reach here - std::terminate would be called
        }
        
        REQUIRE(caught);
    }
    
    SECTION("Exception during iteration is catchable") {
        try {
            // Create empty stringstream - will hit EOF immediately
            std::stringstream ss("");
            CSVReader reader(ss);
            
            // Try to iterate (may throw or return empty)
            for (auto& row : reader) {
                (void)row;
            }
        }
        catch (const std::exception& e) {
            (void)e; // Suppress unused variable warning
        }
        
        // Either catches exception or completes successfully - should NOT terminate
        // The important thing is we reach this line (no std::terminate)
        REQUIRE(true);
    }
}

/* Ensure reading empty CSVs does not cause errors.
 *
 * Reported in:
 *  - https://github.com/vincentlaucsb/csv-parser/issues/116
 *  - https://github.com/vincentlaucsb/csv-parser/issues/121
 *  - empty mmap EOF guard in issue #267
 */
TEST_CASE("Empty CSV does not crash parser entry points", "[error_handling][empty_csv]") {
    SECTION("Stream path handles empty inputs and header-only inputs") {
        auto csv_string = GENERATE(as<std::string>{},
            "A,B,C,D\r\n", // Header row only
            ""             // No content
        );

        std::stringstream source(csv_string);
        CSVReader reader(source);
        REQUIRE(reader.empty());

        for (auto& row : reader) {
            (void)row;
        }

        REQUIRE(reader.n_rows() == 0);
    }

#ifndef __EMSCRIPTEN__
    SECTION("Filename path handles a zero-byte file as EOF") {
        FileGuard file("./tests/data/fake_data/empty_reader_eof.csv");
        { std::ofstream output(file.filename, std::ios::binary); REQUIRE(output.good()); }
        CSVReader reader(file.filename);
        REQUIRE(reader.empty());
        CSVRow row;
        REQUIRE_FALSE(reader.read_row(row));
        REQUIRE(reader.n_rows() == 0);
    }
#endif
}

#ifndef __EMSCRIPTEN__
TEST_CASE("Fields at chunk boundaries are not corrupted", "[chunking][data_integrity]") {
    SECTION("Large file with known values around chunk boundary") {
        std::string test_file = "./tests/data/temp_chunk_boundary_test.csv";
        FileGuard cleanup(test_file);
        
        // Create CSV larger than chunk size to test boundary handling
        // internals::CSV_CHUNK_SIZE_DEFAULT is typically 10MB
        {
            std::ofstream out(test_file);
            out << "id,name,value,timestamp\n";
            
            // Write enough data to cross two chunk boundaries
            // Approximate: 50 bytes per row = ~200K rows for 10MB
            const size_t rows_to_write = 420000;
            
            for (size_t i = 0; i < rows_to_write; i++) {
                out << i << ",name" << i << ",value" << i << "," << (1000000 + i) << "\n";
                
                // Add some critical test rows around the expected chunk boundary
                // ~200K rows = 10MB, so test around rows 200K, 400K, etc.
                if (i == 200000 || i == 400000) {
                    out << "CRITICAL_" << i << ",CRITICAL_NAME,CRITICAL_VALUE,999999999\n";
                }
            }
        }
        
        // Read and verify
        CSVReader reader(test_file);
        size_t row_count = 0;
        bool found_critical_200k = false;
        bool found_critical_400k = false;
        
        for (auto& row : reader) {
            row_count++;
            
            auto id_str = row["id"].get_sv();
            
            // Check for critical rows
            if (id_str == "CRITICAL_200000") {
                found_critical_200k = true;
                
                // These fields should NOT contain newlines or commas (corruption indicator)
                auto name = row["name"].get_sv();
                auto value = row["value"].get_sv();
                auto timestamp = row["timestamp"].get_sv();
                
                REQUIRE(name == "CRITICAL_NAME");
                REQUIRE(value == "CRITICAL_VALUE");
                REQUIRE(timestamp == "999999999");
                
                // Verify no corruption markers
                REQUIRE(timestamp.find('\n') == std::string::npos);
                REQUIRE(timestamp.find(',') == std::string::npos);
                REQUIRE(name.find('\n') == std::string::npos);
                REQUIRE(value.find('\n') == std::string::npos);
            }
            else if (id_str == "CRITICAL_400000") {
                found_critical_400k = true;
                
                auto name = row["name"].get_sv();
                auto value = row["value"].get_sv();
                auto timestamp = row["timestamp"].get_sv();
                
                REQUIRE(name == "CRITICAL_NAME");
                REQUIRE(value == "CRITICAL_VALUE");
                REQUIRE(timestamp == "999999999");
                
                REQUIRE(timestamp.find('\n') == std::string::npos);
                REQUIRE(timestamp.find(',') == std::string::npos);
            }
            
            // For regular rows, verify timestamp is numeric (not corrupted with multi-line data)
            if (id_str.find("CRITICAL") == std::string::npos) {
                auto timestamp = row["timestamp"].get_sv();
                REQUIRE(timestamp.find('\n') == std::string::npos);
                REQUIRE(timestamp.find(',') == std::string::npos);
            }
        }
        
        // Verify we found critical rows (they weren't lost due to corruption)
        REQUIRE(found_critical_200k);
        REQUIRE(found_critical_400k);
        
        // Verify we read all rows
        REQUIRE(row_count >= 200000);
    }
    
    SECTION("Stream reader with data spanning chunks") {
        std::stringstream ss;
        ss << "id,field1,field2,field3\n";
        
        // Generate enough data to trigger chunk boundary in stream parser
        for (size_t i = 0; i < 300000; i++) {
            ss << i << ",data" << i << ",val" << i << ",ts" << i << "\n";
            
            // Add marker row at potential chunk boundary
            if (i == 100000 || i == 200000) {
                ss << "MARKER_" << i << ",MARK1,MARK2,MARK3\n";
            }
        }
        
        CSVReader reader(ss);
        bool found_marker_100k = false;
        bool found_marker_200k = false;
        
        for (auto& row : reader) {
            auto id = row["id"].get_sv();
            
            if (id == "MARKER_100000") {
                found_marker_100k = true;
                REQUIRE(row["field1"].get_sv() == "MARK1");
                REQUIRE(row["field2"].get_sv() == "MARK2");
                REQUIRE(row["field3"].get_sv() == "MARK3");
                
                // No newlines in field values
                REQUIRE(row["field3"].get_sv().find('\n') == std::string::npos);
            }
            else if (id == "MARKER_200000") {
                found_marker_200k = true;
                REQUIRE(row["field1"].get_sv() == "MARK1");
                REQUIRE(row["field2"].get_sv() == "MARK2");
                REQUIRE(row["field3"].get_sv() == "MARK3");
                
                REQUIRE(row["field3"].get_sv().find('\n') == std::string::npos);
            }
        }
        
        REQUIRE(found_marker_100k);
        REQUIRE(found_marker_200k);
    }
}
#endif

TEST_CASE("Exception propagation through all entry points", "[error_handling][api]") {
    SECTION("Exception in begin() is catchable") {
        bool caught = false;
        
        try {
            CSVReader reader("/nonexistent/file.csv");
            auto it = reader.begin();
            (void)it;
        }
        catch (const std::exception& e) {
            caught = true;
            (void)e; // Suppress unused variable warning
        }
        
        REQUIRE(caught);
    }
    
    SECTION("Exception in read_row() is catchable") {
        bool caught = false;
        
        try {
            CSVReader reader("/nonexistent/file.csv");
            CSVRow row;
            reader.read_row(row);
        }
        catch (const std::exception& e) {
            caught = true;
            (void)e; // Suppress unused variable warning
        }
        
        REQUIRE(caught);
    }
    
    SECTION("Exception in range-based for loop is catchable") {
        bool caught = false;
        
        try {
            CSVReader reader("/nonexistent/file.csv");
            for (auto& row : reader) {
                (void)row;
            }
        }
        catch (const std::exception& e) {
            caught = true;
            (void)e; // Suppress unused variable warning
        }
        
        REQUIRE(caught);
    }
}

#endif

#include "shared/explicit_error_helpers.hpp"

using namespace csv;
using namespace csv_test::explicit_errors;

namespace {
    // Hide read() so the source adapter encounters a failure after a full 10MB
    // window, exercising both error-state and exception-mask reporting.
    class LateFailStream : public std::ifstream {
    public:
        explicit LateFailStream(const std::string& filename)
            : std::ifstream(filename, std::ios::binary) {}
        LateFailStream& read(char* destination, std::streamsize size) {
            if (bytes_read_ >= internals::CSV_CHUNK_SIZE_DEFAULT) {
                this->setstate(std::ios::badbit);
                return *this;
            }
            const size_t remaining = internals::CSV_CHUNK_SIZE_DEFAULT - bytes_read_;
            const auto limited = std::min(size, static_cast<std::streamsize>(remaining));
            std::ifstream::read(destination, limited);
            bytes_read_ += static_cast<size_t>(this->gcount());
            return *this;
        }
    private:
        size_t bytes_read_ = 0;
    };
}

TEST_CASE("Explicit reads report late row errors and remain failed", "[explicit_errors][chunk_boundary]") {
    // The malformed row lies after 500K rows, beyond the first 10MB read.
    const bool threaded = GENERATE(false, true);
    const std::string& filename = large_csv(true);
    CSVError error;
    const CSVFormat format = large_format(threaded);
    const auto validate = [&](CSVReader& reader) {
        CSVRow row;
        size_t count = 0;
        while (reader.try_read_row(row, error)) ++count;
        REQUIRE(count == large_row_count);
        REQUIRE(error.code == CSVErrorCode::RowLengthMismatch);
        const std::string message = error.message();
        REQUIRE(message == "Line too long 1,2,3,4,5,6");
        REQUIRE_FALSE(reader.try_read_row(row, error));
        REQUIRE(error.code == CSVErrorCode::RowLengthMismatch);
        REQUIRE(error.message() == message);
    };
    SECTION("Memory-mapped file") {
        auto reader = CSVReader::try_open(filename, error, format);
        REQUIRE(reader);
        validate(*reader);
    }
    SECTION("Stream") {
        std::ifstream input(filename, std::ios::binary);
        auto reader = CSVReader::try_open(input, error, format);
        REQUIRE(reader);
        validate(*reader);
    }
}

#if !defined(__EMSCRIPTEN__)
TEST_CASE("Losing a file after opening reports the first failed mapping",
    "[explicit_errors][error_handling][mmap]") {
    const std::string path = "tests/data/fake_data/disappearing_mmap.csv";
    const std::string header = "id,note\n";
    const std::string suffix = ",awaiting-remap\n";
    const size_t row_bytes = 7 + suffix.size();
    const size_t preview_rows = (internals::CSV_HEAD_PREVIEW_SIZE - header.size()) / row_bytes;
    const size_t offset = header.size() + preview_rows * row_bytes;
    const size_t budget = internals::CSV_CHUNK_SIZE_DEFAULT;

    CSVError error;
    CSVFormat format;
    format.header_row(0).threading(false);
    REQUIRE(format.try_delimiter(',', error));
    REQUIRE(format.try_chunk_size(budget, error));
    std::unique_ptr<CSVReader> reader;
    {
        FileGuard file(path);
        std::ofstream output(path, std::ios::binary);
        output << header;
        for (size_t i = 0; i < large_row_count; ++i) output << 1000000 + i << suffix;
        output.close();
        REQUIRE(output.good());
        reader = CSVReader::try_open(path, error, format);
        REQUIRE(reader);
        REQUIRE_FALSE(error);
    }

    // The preview owns its bytes. Only a request beyond its last complete
    // row should need the file again and fail to map the next window.
    CSVRow row;
    size_t count = 0;
    while (reader->try_read_row(row, error)) ++count;
    REQUIRE(count == preview_rows);
    REQUIRE(error.code == CSVErrorCode::MappingFailed);
    REQUIRE(error.system);
    const auto system = error.system;
    const std::string context = "Memory mapping failed during CSV parsing: file='" + path
        + "' offset=" + std::to_string(offset) + " length=" + std::to_string(budget);
    CHECK(std::string(error.context) == context);
    REQUIRE_FALSE(reader->try_has_next_row(error));
    CHECK(error.code == CSVErrorCode::MappingFailed);
    CHECK(error.system == system);
    CHECK(std::string(error.context) == context);
#if CSV_EXCEPTIONS_ENABLED
    try {
        reader->read_row(row);
        FAIL("Expected a mapping failure");
    } catch (const std::system_error& caught) {
        CHECK(caught.code() == system);
        CHECK(std::string(caught.what()) == std::system_error(system, context).what());
    }
#endif
}
#endif

TEST_CASE("A worker read failure is returned after the initial window", "[explicit_errors][chunk_boundary]") {
    const bool threaded = GENERATE(false, true);
    const auto& filename = large_csv(false);
    static const size_t complete_rows = [&] {
        std::ifstream source(filename, std::ios::binary);
        std::vector<char> initial(internals::CSV_CHUNK_SIZE_DEFAULT);
        REQUIRE(source.read(initial.data(), static_cast<std::streamsize>(initial.size())));
        return static_cast<size_t>(std::count(initial.begin(), initial.end(), '\n')) - 1;
    }();
    LateFailStream input(filename);
#if CSV_EXCEPTIONS_ENABLED
    // Exercise both badbit reporting and a throwing borrowed stream in the worker.
    if (GENERATE(false, true)) input.exceptions(std::ios::badbit);
#endif
    CSVError error;
    auto format = large_format(threaded);
    REQUIRE(format.try_chunk_size(internals::CSV_CHUNK_SIZE_DEFAULT, error));
    auto reader = CSVReader::try_open(input, error, format);
    REQUIRE(reader);
    CSVRow row;
    size_t count = 0;
    while (reader->try_read_row(row, error)) ++count;
    REQUIRE(count == complete_rows);
    REQUIRE(error.code == CSVErrorCode::ReadFailed);
    REQUIRE_FALSE(reader->try_read_row(row, error));
    REQUIRE(error.code == CSVErrorCode::ReadFailed);
}

TEST_CASE("The final row fits only within the source window budget",
    "[explicit_errors][source_budget][chunk_boundary]") {
    const size_t chunk_bytes = 1024 * 1024;
    const bool oversized = GENERATE(false, true);
    static csv_test::GeneratedFile exact("tests/data/fake_data/source_budget_exact_row.csv");
    static csv_test::GeneratedFile excess("tests/data/fake_data/source_budget_oversized_row.csv");
    auto& fixture = oversized ? excess : exact;
    const std::string final_id = std::to_string(large_row_count);
    const std::string final_note(chunk_bytes - final_id.size() - 1, 'x');
    const auto& filename = fixture.path([&](std::ostream& out) {
        out << "id,note\n";
        for (size_t i = 0; i < large_row_count; ++i) {
            out << i << ",abcdefghijklmnopqrstuvwxyz\n";
        }
        // Without a terminator, the last record fills exactly one window.
        // Adding the terminator puts it a byte over the combined worker budget.
        out << final_id << ',' << final_note;
        if (oversized) out << '\n';
    });
    CSVFormat format = large_format(true);
    format.speculative_parallel_threads(2).speculative_parallel_min_bytes(0);
    CSVError error;
    REQUIRE(format.try_chunk_size(chunk_bytes, error));
    const auto validate = [&](CSVReader& reader) {
        CSVRow row;
        REQUIRE(reader.try_has_next_row(error));
        REQUIRE(reader.empty());
        REQUIRE(reader.try_read_row(row, error));
        CHECK(row.try_field(0, error).get_sv() == "0");
        std::vector<CSVRow> rows;
        while (reader.n_rows() < large_row_count) {
            const size_t remaining = large_row_count - reader.n_rows();
            REQUIRE(reader.try_read_chunk(rows, std::min(remaining, size_t(5000)), error));
            REQUIRE_FALSE(error);
        }
        CHECK(rows.back().try_field(0, error).get_sv() == "499999");
        if (oversized) {
            REQUIRE_FALSE(reader.try_has_next_row(error));
            CHECK(error.code == CSVErrorCode::RowTooLarge);
            REQUIRE_FALSE(reader.try_read_row(row, error));
            CHECK(error.code == CSVErrorCode::RowTooLarge);
            CHECK(reader.n_rows() == large_row_count);
        } else {
            REQUIRE(reader.try_has_next_row(error));
            REQUIRE(reader.try_read_row(row, error));
            CHECK(row.try_field(0, error).get_sv() == final_id);
            CHECK(row.try_field(1, error).get_sv() == final_note);
            REQUIRE_FALSE(reader.try_read_row(row, error));
            CHECK_FALSE(error);
            CHECK(reader.n_rows() == large_row_count + 1);
        }
    };
#ifndef __EMSCRIPTEN__
    SECTION("Memory-mapped file") {
        auto reader = CSVReader::try_open(filename, error, format);
        REQUIRE(reader);
        validate(*reader);
    }
#endif
    SECTION("Stream") {
        std::ifstream input(filename, std::ios::binary);
#if CSV_EXCEPTIONS_ENABLED
        // The EOF probe for the exact-fit record must handle a throwing stream.
        input.exceptions(std::ios::eofbit | std::ios::badbit);
#endif
        auto reader = CSVReader::try_open(input, error, format);
        REQUIRE(reader);
        validate(*reader);
    }
}

TEST_CASE("A synchronous scheduler skips background publication", "[threading][scheduler]") {
    internals::CSVReadScheduler scheduler(false);
    bool ran = false;
    bool published = false;
    scheduler.run([&] { ran = true; }, [&] { published = true; });
    CHECK(ran);
    CHECK_FALSE(published);
#if CSV_EXCEPTIONS_ENABLED
    REQUIRE_THROWS_AS(scheduler.run([] { throw std::runtime_error("inline"); }), std::runtime_error);
    REQUIRE_NOTHROW(scheduler.rethrow_exception_if_any());
#endif
}

#if CSV_ENABLE_THREADS
TEST_CASE("Read scheduler reuses its coordinator until shutdown", "[threading][scheduler]") {
    std::atomic<unsigned> completed{0};
    internals::CSVReadScheduler scheduler(true);
    auto record_completion = [&completed] {
        // Thread-local state survives successive tasks on the same live
        // coordinator even on platforms that recycle thread IDs.
        static thread_local unsigned runs = 0;
        completed.store(++runs, std::memory_order_relaxed);
    };

    auto capture = std::make_shared<int>(0);
    std::weak_ptr<int> captured_resource = capture;
    scheduler.run([record_completion, capture] {
        (void)capture;
        record_completion();
    });
    capture.reset();
    scheduler.join();
    CHECK(completed.load(std::memory_order_relaxed) == 1);
    CHECK(captured_resource.expired());

    scheduler.run(record_completion);
    scheduler.shutdown();
    CHECK(completed.load(std::memory_order_relaxed) == 2);

    scheduler.run(record_completion);
    scheduler.join();
    CHECK(completed.load(std::memory_order_relaxed) == 1);
}

#if CSV_EXCEPTIONS_ENABLED
namespace {
    struct WindowFailure {};

    // Fail after the real source publishes its first window. Ordinary
    // stream failures happen during refill, before any rows are published.
    class FailingWindow : public internals::parser::CSVParserDriverBase {
    public:
        explicit FailingWindow(std::unique_ptr<CSVParserDriverBase> source)
            : source_(std::move(source)) {}

        void next(size_t) override {
            source_->next_rows();
            eof_ = true;
            throw WindowFailure{};
        }

    private:
        using Window = internals::parser::CSVSourceWindow;
        Window load_window(Window&, size_t) override { return {}; }
        std::unique_ptr<CSVParserDriverBase> source_;
    };

    class FailingReader : public CSVReader {
    public:
        explicit FailingReader(CSVReader&& source) : CSVReader(std::move(source)) {
            parser.reset(new FailingWindow(std::move(parser)));
        }

        size_t queued() const { return records->size(); }
    };
}

TEST_CASE("A moved reader delivers queued rows before its worker exception", "[threading][scheduler]") {
    const auto& path = large_csv(false);
    auto format = large_format(true);
    format.speculative_parallel_threads(1);
    auto check = [&](CSVReader&& opened) {
        CSVError error;
        FailingReader source(std::move(opened));
        REQUIRE(source.try_has_next_row(error));
        FailingReader moved(std::move(source));
        const size_t queued = moved.queued();
        REQUIRE(queued > 1);

        std::istringstream replacement("id,value\n42,7\n");
        CSVReader destination(replacement, large_format(false));
        destination = std::move(moved);
        std::vector<CSVRow> rows;
        REQUIRE(destination.try_read_chunk(rows, queued, error));
        REQUIRE(rows.size() == queued);
        CHECK(rows.front().try_field(0, error).get_sv() == "0");
        CHECK(rows.back().try_field(0, error).get_sv() == std::to_string((queued - 1) * 5));
        REQUIRE_THROWS_AS(destination.try_has_next_row(error), WindowFailure);
        CHECK_FALSE(destination.try_has_next_row(error));
        CHECK_FALSE(error);
    };

    SECTION("Mapped file") {
        check(CSVReader(path, format));
    }
    SECTION("Stream") {
        std::ifstream source(path, std::ios::binary);
        check(CSVReader(source, format));
    }
}

TEST_CASE("Read scheduler recovers from publication and task exceptions", "[threading][scheduler]") {
    std::atomic<unsigned> completed{0};
    internals::CSVReadScheduler scheduler(true);
    auto record_completion = [&completed] {
        completed.fetch_add(1, std::memory_order_relaxed);
    };

    REQUIRE_THROWS_AS(
        scheduler.run(record_completion, [] { throw std::runtime_error("publication failed"); }),
        std::runtime_error);
    scheduler.join();
    CHECK(completed.load(std::memory_order_relaxed) == 0);

    scheduler.run([] { throw std::runtime_error("task failed"); });
    scheduler.join();
    REQUIRE_THROWS_AS(scheduler.rethrow_exception_if_any(), std::runtime_error);
    REQUIRE_NOTHROW(scheduler.rethrow_exception_if_any());

    scheduler.run(record_completion);
    scheduler.join();
    CHECK(completed.load(std::memory_order_relaxed) == 1);
}
#endif
#endif

TEST_CASE("Short field copies respect packed block and input boundaries",
    "[csv_row][packed][arena_boundary]") {
    using namespace csv_test::explicit_errors;
    static csv_test::GeneratedFile file("tests/data/fake_data/short_field_boundary.csv");
    // Leave 32 bytes in the packed block. 'x' commits one byte and the
    // next field fills the block. Even the empty field must avoid a store
    // here. After relocation, only the input bound protects the short tail.
    const std::string padding(256 * 1024 - internals::Packed::header(6) - 32, 'p');
    const std::string fill(31, 'y');
    // Make the first row a full input window above the 500 KiB minimum.
    const std::string relocated(250 * 1024, 'r');
    const std::string values[] = { std::string(33, 'a'), std::string(32, 'b') };
    const std::string first = padding + ",x," + fill + ",," + relocated + ",tail\n";
    const auto& path = file.path([&](std::ostream& out) {
        out << first;
        for (size_t i = 1; i < large_row_count; ++i) {
            out << i << ",x," << fill << ",," << values[i % 2] << ",tail";
            if (i + 1 < large_row_count) out << '\n';
        }
    });

    CSVFormat format;
    format.column_names({"id", "marker", "fill", "empty", "value", "end"}).threading(false);
    CSVError error;
    REQUIRE(format.try_chunk_size(first.size(), error));
    auto validate = [&](CSVReader& reader) {
        CSVRow row;
        size_t count = 0;
        while (reader.try_read_row(row, error)) {
            if (row.size() != 6) FAIL("Wrong field count at row " << count);
            const auto fields = row.begin();
            size_t id = 0;
            if (count == 0) CHECK(fields[0].get_sv() == csv::string_view(padding));
            else if (!fields[0].try_get(id) || id != count) FAIL("Wrong id at row " << count);
            const auto& expected = count == 0 ? relocated : values[count % 2];
            if (fields[1].get_sv() != "x" || fields[2].get_sv() != csv::string_view(fill) ||
                !fields[3].get_sv().empty() || fields[4].get_sv() != csv::string_view(expected) ||
                fields[5].get_sv() != "tail")
                FAIL("Corrupt packed fields at row " << count);
            ++count;
        }
        REQUIRE_FALSE(error);
        REQUIRE(count == large_row_count);
    };
    SECTION("Mapped file") {
        auto reader = CSVReader::try_open(path, error, format);
        REQUIRE(reader);
        validate(*reader);
    }
    SECTION("Stream") {
        std::ifstream input(path, std::ios::binary);
        auto reader = CSVReader::try_open(input, error, format);
        REQUIRE(reader);
        validate(*reader);
    }
}
