#include "bound_reads/fixtures.hpp"
#include <thread>

namespace {
    using namespace csv;
    static_assert(std::is_trivially_copyable<CSVRowView>::value, "Views must stay cheap to pass by value");

    struct ImplicitBool { operator bool() const; };
    static_assert(!internals::is_row_callback_result<ImplicitBool>::value, "No implicit conversion");
    static_assert(!internals::is_row_callback_result<int>::value, "Reject integer returns");
    static_assert(!internals::is_row_callback_result<const char*>::value, "Reject string literals");
    static_assert(!internals::is_row_callback_result<CSVError&>::value, "Return errors by value");

    CSVFormat callback_format(bool parallel) {
        CSVFormat format;
        format.header_row(0).variable_columns(VariableColumnPolicy::THROW)
            .threading(parallel).speculative_parallel_threads(parallel ? 4 : 1)
            .speculative_parallel_min_bytes(0);
        return format;
    }

    template<class Callback>
    CSVError visit(const std::string& path, bool stream, const CSVFormat& format, Callback&& callback) {
        CSVError error;
        std::ifstream input;
        if (stream) input.open(path, std::ios::binary);
        auto reader = stream ? CSVReader::try_open(input, error, format)
                             : CSVReader::try_open(path, error, format);
        return reader ? reader->for_each_row(callback) : error;
    }

    void compare_rows(const std::string& path, bool stream, CSVFormat format,
        size_t expected_count, bool resume = false) {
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
        if (resume) {
            std::ifstream file;
            std::ostringstream contents;
            if (stream) {
                file.open(path, std::ios::binary);
                contents << file.rdbuf();
            }
            NonSeekableStream input(contents.str());
            auto actual = stream ? CSVReader::try_open(input, error, format)
                                 : CSVReader::try_open(path, error, format);
            REQUIRE(actual);
            unsigned seed = 517;
            size_t stop = 1;
            do {
                const auto result = actual->for_each_row([&](CSVRowView row) {
                    check(row);
                    return count < stop;
                });
                REQUIRE_FALSE(result);
                REQUIRE(count == stop);
                REQUIRE(actual->n_rows() == count);
                if (stop == expected_count) break;
                seed = seed * 1664525U + 1013904223U;
                stop = (std::min)(expected_count, stop + 1 + seed % 4001);
            } while (true);
            REQUIRE_FALSE(actual->for_each_row(check));
            REQUIRE_FALSE(actual->try_has_next_row(error));
        } else {
            REQUIRE_FALSE(visit(path, stream, format, check));
        }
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
            return ++count < 3;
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
        csv::CSVError error;
        auto reader = csv::CSVReader::try_open(source, error, csv::CSVFormat().header_row(0));
        if (!reader) return error;
        error = reader->for_each_row(
            [&](csv::CSVRowView row) {
                int id = 0;
                if (!row.try_get(0, id) || id != 2)
                    return true;
                found.assign(row[1].data(), row[1].size());
                return false;
            });
        //! [row callback]
        REQUIRE_FALSE(error);
        REQUIRE(found == "Banana");
        error = reader->for_each_row([&](CSVRowView row) {
            CHECK(row[1] == "Pear");
        });
        CHECK(reader->n_rows() == 3);
        return error;
    };
    SECTION("mmap") {
        std::ofstream(file.filename, std::ios::binary) << text;
        REQUIRE_FALSE(check(file.filename));
    }
    SECTION("stream") {
        std::istringstream input(text);
        REQUIRE_FALSE(check(input));
    }
}

TEST_CASE("Borrowed callbacks support format inference and report open errors", "[callback]") {
    FileGuard file("tests/data/fake_data/callback_guess.csv");
    auto check = [](auto& source) {
        int total = 0;
        CSVError error;
        auto reader = CSVReader::try_open(source, error);
        REQUIRE(reader);
        error = reader->for_each_row([&](CSVRowView row) {
            int value = 0;
            REQUIRE(row.try_get(1, value));
            total += value;
        });
        REQUIRE_FALSE(error);
        REQUIRE(total == 42);
    };
    SECTION("mmap") {
        CSVError error;
        REQUIRE_FALSE(CSVReader::try_open(file.filename, error));
        REQUIRE(error.code == CSVErrorCode::OpenFailed);
        std::ofstream(file.filename, std::ios::binary) << "key|value\na|19\nb|23\n";
        check(file.filename);
    }
    SECTION("stream") {
        std::istringstream bad;
        bad.setstate(std::ios::badbit);
        CSVError error;
        REQUIRE_FALSE(CSVReader::try_open(bad, error));
        REQUIRE(error.code == CSVErrorCode::ReadFailed);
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
            return true;
        };
        CSVError open_error;
        std::ifstream input(file.filename, std::ios::binary);
        auto reader = stream ? CSVReader::try_open(input, open_error, format)
                             : CSVReader::try_open(file.filename, open_error, format);
        REQUIRE(reader);
        REQUIRE_FALSE(reader->for_each_row([&](CSVRowView row) {
            next(row);
            return false;
        }));
        REQUIRE(count == 1);
        REQUIRE_FALSE(reader->for_each_row(next));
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
        compare_rows(file.filename, stream, format, 500000, true);
        auto serial = format;
        serial.threading(false);
        compare_rows(file.filename, stream, serial, 500000, true);
        size_t count = 0;
        auto stop = [&](CSVRowView row) {
            if (row[0] != std::to_string(count)) FAIL("Reordered callback");
            return ++count < 60003;
        };
        REQUIRE_FALSE(visit(file.filename, stream, format, stop));
        REQUIRE(count == 60003);
        count = 0;
        std::ifstream source(file.filename, std::ios::binary);
        CSVError open_error;
        auto reader = stream ? CSVReader::try_open(source, open_error, format)
                             : CSVReader::try_open(file.filename, open_error, format);
        REQUIRE(reader);
        REQUIRE_FALSE(reader->for_each_row(stop));
        REQUIRE_FALSE(reader->for_each_row([&](CSVRowView row) {
            if (row[0] != std::to_string(count++)) FAIL("Lost a pending callback batch");
        }));
        CHECK(count == 500000);
        CHECK(reader->n_rows() == count);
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

TEST_CASE("Callbacks share the cursor with lookahead and typed reads", "[callback][resume]") {
    auto format = callback_format(GENERATE(false, true));
    format.variable_columns(VariableColumnPolicy::IGNORE_ROW);
    const std::string input = "id,note\r\n1,one\r\nskipped\r\n2,\"t\"\"wo\"\n"
        "3,three\n4,\"line\nfour\"\r\n5,five\n6,six\n7,seven\ninvalid,last";
    csv_test::bound_reads::for_bound_sources(input, format, [](CSVReader& reader, CSVError& error) {
        REQUIRE(reader.empty());
        REQUIRE(reader.try_has_next_row(error));
        CHECK(reader.empty());
        CSVRow row;
        REQUIRE(reader.try_read_row(row, error));
        REQUIRE(row.try_field(0, error).get_sv() == "1");
        REQUIRE_FALSE(reader.for_each_row([](CSVRowView view) {
            CHECK(view[0] == "2");
            CHECK(view[1] == "t\"wo");
            return false;
        }));
        REQUIRE(reader.n_rows() == 2);
        REQUIRE_FALSE(reader.empty());
        int id = 0;
        csv::string_view note;
        auto binding = reader.try_bind_columns(error, id, note);
        REQUIRE_FALSE(error);
        REQUIRE(reader.try_read_row(binding, error));
        CHECK(id == 3);
        CHECK(note == "three");
        REQUIRE_FALSE(reader.for_each_row([](CSVRowView view) {
            CHECK(view[1] == "line\nfour");
            return false;
        }));
        REQUIRE(reader.try_has_next_row(error));
        REQUIRE(reader.try_read_row(row, error));
        CHECK(row.try_field(0, error).get_sv() == "5");
        REQUIRE_FALSE(reader.for_each_row([](CSVRowView view) {
            CHECK(view[0] == "6");
            return false;
        }));
        REQUIRE(reader.try_read_row(binding, error));
        CHECK(id == 7);
        CHECK(reader.n_rows() == 7);
        REQUIRE_FALSE(reader.try_read_row(binding, error));
        CHECK(error.code == CSVErrorCode::ConversionFailed);
        CHECK(error.message().find("Record 9, column 0") != std::string::npos);
    });
}

TEST_CASE("A stopped callback can switch consumers in the final window", "[callback][resume]") {
    const auto format = callback_format(GENERATE(false, true));
    const std::string input = "id,note\n1,\"a\"\"b\"\r\n2,two\n3,\"three\nlines\"\n4,last";
    csv_test::bound_reads::for_bound_sources(input, format, [](CSVReader& reader, CSVError& error) {
        auto first = [](CSVRowView row) {
            REQUIRE(row[1] == "a\"b");
            return false;
        };
        REQUIRE_FALSE(reader.for_each_row(first));
        REQUIRE(reader.n_rows() == 1);
        CSVReader moved(std::move(reader));
        int id = 0;
        auto binding = moved.try_bind_columns(error, column("id", id));
        REQUIRE(moved.try_read_row(binding, error));
        REQUIRE(id == 2);
        REQUIRE_FALSE(moved.for_each_row([](CSVRowView row) {
            REQUIRE(row[1] == "three\nlines");
            return false;
        }));
        REQUIRE(moved.try_has_next_row(error));
        REQUIRE_FALSE(moved.for_each_row([](CSVRowView row) {
            REQUIRE(row[1] == "last");
            return CSVError{};
        }));
        REQUIRE(moved.n_rows() == 4);
        REQUIRE_FALSE(moved.try_has_next_row(error));
        REQUIRE_FALSE(error);
    });
}

TEST_CASE("Empty callback input stays exhausted", "[callback][resume]") {
    auto format = callback_format(GENERATE(false, true));
    const std::string input = GENERATE(std::string(), std::string("id,note\n"));
    csv_test::bound_reads::for_bound_sources(input, format, [](CSVReader& reader, CSVError& error) {
        REQUIRE_FALSE(reader.for_each_row([](CSVRowView) { FAIL("Unexpected data row"); }));
        REQUIRE_FALSE(reader.try_has_next_row(error));
        REQUIRE_FALSE(error);
        CHECK(reader.empty());
    });
}

TEST_CASE("Callback failures remain observable by later reads", "[callback][resume]") {
    auto format = callback_format(GENERATE(false, true));
    csv_test::bound_reads::for_bound_sources("id\n1\n2\n", format, [](CSVReader& reader, CSVError& error) {
        SECTION("application error") {
            auto result = reader.for_each_row([](CSVRowView) {
                return CSVError(CSVErrorCode::InvalidArgument, "stopped");
            });
            REQUIRE(result.code == CSVErrorCode::InvalidArgument);
            CHECK(reader.for_each_row([](CSVRowView) {}).context == "stopped");
        }
#if CSV_EXCEPTIONS_ENABLED
        SECTION("user exception") {
            struct Stop {};
            REQUIRE_THROWS_AS(reader.for_each_row([](CSVRowView) { throw Stop{}; }), Stop);
        }
#endif
        CSVRow row;
        REQUIRE_FALSE(reader.try_read_row(row, error));
        CHECK(error);
        CHECK(reader.n_rows() == 1);
    });
}

#if CSV_ENABLE_THREADS
TEST_CASE("A stop preserves the unread packed fallback batch", "[callback][resume]") {
    auto format = callback_format(true);
    CSVError setup;
    // An exhausted preview exercises the large-budget dispatch without
    // asking a stream to allocate a two-gigabyte input window.
    REQUIRE(format.try_chunk_size(size_t(1) << 31, setup));
    csv_test::bound_reads::for_bound_sources("id\n1\n2\n3\n4\n", format,
        [](CSVReader& reader, CSVError& error) {
            REQUIRE(reader.parse_worker_count() > 1);
            REQUIRE_FALSE(reader.for_each_row([](CSVRowView row) { return row[0] != "2"; }));
            REQUIRE(reader.n_rows() == 2);
            std::vector<CSVRow> rows;
            REQUIRE(reader.try_read_chunk(rows, 1, error));
            REQUIRE(rows.size() == 1);
            CHECK(rows[0].try_field(0, error).get_sv() == "3");
            REQUIRE_FALSE(reader.for_each_row([](CSVRowView row) { CHECK(row[0] == "4"); }));
            CHECK(reader.n_rows() == 4);
        });
}
#endif
