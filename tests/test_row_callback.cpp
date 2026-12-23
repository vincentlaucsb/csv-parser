#include "shared/explicit_error_helpers.hpp"
#include <thread>

namespace {
    using namespace csv;
    static_assert(std::is_trivially_copyable<CSVRowView>::value, "Views must stay cheap to pass by value");

    CSVFormat callback_format(bool parallel) {
        CSVFormat format;
        format.header_row(0).variable_columns(VariableColumnPolicy::THROW)
            .threading(parallel).speculative_parallel_threads(parallel ? 4 : 1)
            .speculative_parallel_min_bytes(0);
        return format;
    }

    template<class Callback>
    CSVError visit(const std::string& path, bool stream, const CSVFormat& format, Callback&& callback) {
        if (stream) {
            std::ifstream input(path, std::ios::binary);
            return for_each_row(input, format, callback);
        }
        return for_each_row(path, format, callback);
    }

    void compare_rows(const std::string& path, bool stream, CSVFormat format, size_t expected_count) {
        CSVError error;
        auto serial = format;
        serial.threading(false);
        auto reader = CSVReader::try_open(path, error, serial);
        REQUIRE_FALSE(error);
        const auto caller = std::this_thread::get_id();
        size_t count = 0;
        CSVRow expected;
        auto check = [&](CSVRowView row) {
            if (std::this_thread::get_id() != caller || !reader->try_read_row(expected, error)
                || row.byte_offset() != expected.byte_offset() || row.raw_length() != expected.raw_length()
                || row.size() != expected.size() || row.empty() != expected.empty())
                FAIL("Metadata, order or thread mismatch at record " << count);
            size_t i = 0;
            for (auto value : row) {
                if (value != row[i] || value != expected.try_field(i, error).get_sv() || error)
                    FAIL("Field mismatch at " << count << ", " << i);
                ++i;
            }
            if (i != row.size()) FAIL("Incomplete iteration");
            ++count;
        };
        REQUIRE_FALSE(visit(path, stream, format, check));
        REQUIRE(count == expected_count);
        REQUIRE_FALSE(reader->try_read_row(expected, error));
        REQUIRE_FALSE(error);
    }
}

TEST_CASE("Borrowed callbacks preserve source order and decoded bytes across windows", "[callback]") {
    static csv_test::GeneratedFile file("tests/data/fake_data/callback_multiline.csv");
    const auto& path = file.path([](std::ostream& out) {
        out << "\xef\xbb\xbf" "id,city,note,total\r\n";
        for (size_t i = 0; i < 500000; ++i) {
            if (i) out << "\r\n";
            out << i << ",\"Boston, MA\",\"line " << i + 1 << "\n\"\"two\"\"\",";
            if (i % 3) out << i * 5;
        }
    });
    const bool parallel = GENERATE(false, true);
    auto format = callback_format(parallel);
    CSVError error;
    REQUIRE(format.try_chunk_size(10000000, error));
    SECTION("mmap") { compare_rows(path, false, format, 500000); }
    SECTION("stream") { compare_rows(path, true, format, 500000); }
}

TEST_CASE("Borrowed rows handle blanks, long escapes and changing widths", "[callback]") {
    FileGuard file("tests/data/fake_data/callback_wide.csv");
    {
        std::ofstream out(file.filename, std::ios::binary);
        out << "a;b\r\n\r\n";
        for (size_t i = 0; i < 200; ++i) {
            out << "  " << i << "  ;'a;''b''" "''\r\nc';'x''" << std::string(900, 'y')
                << '\0' << "\xc3\xa9';'d''" << std::string(1024, 'w') << "'";
            for (size_t j = 4; j < 1025; ++j) out << ';' << j;
            out << "\r\nshort;row\r\n";
        }
        out << "last;'unfinished";
    }
    auto format = callback_format(GENERATE(false, true));
    CSVError error;
    REQUIRE(format.try_delimiter(';', error));
    REQUIRE(format.try_quote('\'', error));
    REQUIRE(format.try_trim({' ', '\t'}, error));
    REQUIRE(format.try_chunk_size(512000, error));
    format.variable_columns(VariableColumnPolicy::KEEP);
    SECTION("mmap") { compare_rows(file.filename, false, format, 402); }
    SECTION("stream") { compare_rows(file.filename, true, format, 402); }
}

TEST_CASE("Checked access, cancellation and errors share reader semantics", "[callback]") {
    const auto& path = csv_test::explicit_errors::large_csv(true, true);
    auto format = callback_format(GENERATE(false, true));
    format.column_names_policy(ColumnNamePolicy::CASE_INSENSITIVE);
    auto check = [&](bool stream) {
        size_t count = 0;
        auto stop = [&](CSVRowView row) {
            CSVError error;
            REQUIRE(row.try_field("B", error) == row[1]);
            REQUIRE_FALSE(error);
            REQUIRE(row.try_field(99, error).empty());
            REQUIRE(error.code == CSVErrorCode::IndexOutOfBounds);
            REQUIRE(row.try_field("missing", error).empty());
            REQUIRE(error.code == CSVErrorCode::ColumnNotFound);
            int value = 0;
            REQUIRE(row.try_get(0, value));
            REQUIRE_FALSE(row.try_get(99, value));
            REQUIRE(value == static_cast<int>(count * 5));
            return ++count == 3 ? CSVRowAction::Stop : CSVRowAction::Continue;
        };
        REQUIRE_FALSE(visit(path, stream, format, stop));
        REQUIRE(count == 3);
        count = 0;
        auto fail = [&](CSVRowView) {
            if (++count == 5) return CSVError(CSVErrorCode::ConversionFailed, "application error");
            return CSVError{};
        };
        const auto error = visit(path, stream, format, fail);
        REQUIRE(error.code == CSVErrorCode::ConversionFailed);
        REQUIRE(error.context == "application error");
        REQUIRE(count == 5);
        count = 0;
        auto result = visit(path, stream, format, [&](CSVRowView) { ++count; });
        REQUIRE(result.code == CSVErrorCode::RowLengthMismatch);
        REQUIRE(count == 100);
#if CSV_EXCEPTIONS_ENABLED
        struct Interrupted {};
        REQUIRE_THROWS_AS(visit(path, stream, format, [](CSVRowView) { throw Interrupted{}; }), Interrupted);
#endif
    };
    SECTION("mmap") { check(false); }
    SECTION("stream") { check(true); }
}

TEST_CASE("Stopping at a matching row is successful", "[callback]") {
    FileGuard file("tests/data/fake_data/callback_find.csv");
    const std::string text = "id,name\n1,Apple\n2,Banana\n3,Pear\n";
    auto check = [](auto& source) {
        //! [row callback]
        std::string found;
        auto error = csv::for_each_row(source, csv::CSVFormat().header_row(0),
            [&](csv::CSVRowView row) {
                int id = 0;
                if (!row.try_get(0, id) || id != 2)
                    return csv::CSVRowAction::Continue;
                found.assign(row[1].data(), row[1].size());
                return csv::CSVRowAction::Stop;
            });
        //! [row callback]
        REQUIRE_FALSE(error);
        REQUIRE(found == "Banana");
    };
    SECTION("mmap") {
        std::ofstream(file.filename, std::ios::binary) << text;
        check(file.filename);
    }
    SECTION("stream") {
        std::istringstream input(text);
        check(input);
    }
}

TEST_CASE("Borrowed callbacks support format inference and report open errors", "[callback]") {
    FileGuard file("tests/data/fake_data/callback_guess.csv");
    auto check = [](auto& source) {
        int total = 0;
        auto error = for_each_row(source, [&](CSVRowView row) {
            int value = 0;
            REQUIRE(row.try_get(1, value));
            total += value;
        });
        REQUIRE_FALSE(error);
        REQUIRE(total == 42);
    };
    SECTION("mmap") {
        REQUIRE(for_each_row(file.filename, [](CSVRowView) {}).code == CSVErrorCode::OpenFailed);
        std::ofstream(file.filename, std::ios::binary) << "key|value\na|19\nb|23\n";
        check(file.filename);
    }
    SECTION("stream") {
        std::istringstream bad;
        bad.setstate(std::ios::badbit);
        REQUIRE(for_each_row(bad, [](CSVRowView) {}).code == CSVErrorCode::ReadFailed);
        std::istringstream input("key|value\na|19\nb|23\n");
        check(input);
    }
}

TEST_CASE("Continuing callbacks handle split CRLF, ignored widths and an unterminated tail", "[callback]") {
    FileGuard file("tests/data/fake_data/callback_split.csv");
    const size_t budget = 512000;
    {
        std::ofstream out(file.filename, std::ios::binary);
        out << "a,b\n1," << std::string(budget - 3, 'x') << "\r\nignored\n2,last";
    }
    auto format = callback_format(GENERATE(false, true));
    CSVError error;
    REQUIRE(format.try_chunk_size(budget, error));
    format.variable_columns(VariableColumnPolicy::IGNORE_ROW);
    auto check = [&](bool stream) {
        size_t count = 0;
        auto next = [&](CSVRowView row) {
            ++count;
            REQUIRE(row.size() == 2);
            if (count == 1) {
                REQUIRE(row[1].size() == budget - 3);
                REQUIRE(row.byte_offset() == 4);
            } else {
                REQUIRE(row[1] == "last");
                REQUIRE(row.byte_offset() == budget + 13);
            }
            return CSVRowAction::Continue;
        };
        REQUIRE_FALSE(visit(file.filename, stream, format, next));
        REQUIRE(count == 2);
    };
    SECTION("mmap") { check(false); }
    SECTION("stream") { check(true); }
}

TEST_CASE("Borrowed callback batches preserve repaired and partial records", "[callback][seam]") {
    FileGuard file("tests/data/fake_data/callback_batches.csv");
    {
        std::ofstream out(file.filename, std::ios::binary);
        out << "\xef\xbb\xbf" "id,city,note,total\r\n";
        unsigned state = 113;
        for (size_t i = 0; i < 500000; ++i) {
            state = state * 1664525U + 1013904223U;
            if (i) out << ((state & 1) ? "\n" : "\r\n");
            out << i << ",\"Bo,ston\",\"" << std::string((state >> 8) % 67, 'x');
            if (i == 30001) out << std::string(315000, 'q');
            out << "\"\"\"\"\n" << state << "\",";
            if (i % 4) out << i * 9;
        }
    }
    CSVError error;
    auto format = callback_format(true);
    REQUIRE(format.try_chunk_size(512000, error));
    auto check = [&](bool stream) {
        compare_rows(file.filename, stream, format, 500000);
        size_t count = 0;
        auto stop = [&](CSVRowView row) {
            if (row[0] != std::to_string(count)) FAIL("Reordered callback");
            return ++count == 60003 ? CSVRowAction::Stop : CSVRowAction::Continue;
        };
        REQUIRE_FALSE(visit(file.filename, stream, format, stop));
        REQUIRE(count == 60003);
        count = 0;
        auto fail = [&](CSVRowView row) {
            CSVError result;
            if (++count == 61003) row.try_field(1000, result);
            return result;
        };
        REQUIRE(visit(file.filename, stream, format, fail).code == CSVErrorCode::IndexOutOfBounds);
        REQUIRE(count == 61003);
#if CSV_EXCEPTIONS_ENABLED
        count = 0;
        auto throwing = [&](CSVRowView) {
            if (++count == 70003) throw std::runtime_error("callback failed");
        };
        REQUIRE_THROWS_AS(visit(file.filename, stream, format, throwing), std::runtime_error);
        REQUIRE(count == 70003);
#endif
    };
    SECTION("mmap") { check(false); }
    SECTION("stream") { check(true); }
}
