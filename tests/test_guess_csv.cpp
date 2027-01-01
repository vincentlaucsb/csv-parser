#include "csv.hpp"

#if CSV_EXCEPTIONS_ENABLED
/** @file
 *  Tests for CSV parsing
 */

#include <catch2/catch_all.hpp>
#include "csv.hpp"

using namespace csv;
using std::vector;
using std::string;

//
// guess_delim()
//
#ifndef __EMSCRIPTEN__
TEST_CASE("guess_delim() Test - Pipe", "[test_guess_pipe]") {
    CSVGuessResult format = guess_format(
        "./tests/data/real_data/2009PowerStatus.txt");
    REQUIRE(format.delim == '|');
    REQUIRE(format.header_row == 0);
}
#endif

#ifndef __EMSCRIPTEN__
TEST_CASE("guess_delim() Test - Semi-Colon", "[test_guess_scolon]") {
    CSVGuessResult format = guess_format(
        "./tests/data/real_data/YEAR07_CBSA_NAC3.txt");
    REQUIRE(format.delim == ';');
    REQUIRE(format.header_row == 0);
}
#endif

#ifndef __EMSCRIPTEN__
TEST_CASE("guess_delim() Test - CSV with Comments", "[test_guess_comment]") {
    CSVGuessResult format = guess_format(
        "./tests/data/fake_data/ints_comments.csv");
    REQUIRE(format.delim == ',');
    REQUIRE(format.header_row == 5);
}
#endif

#ifndef __EMSCRIPTEN__
TEST_CASE("guess_delim() Test - Header Wider Than Data (Issue #283)", "[test_guess_wide_header]") {
    // This test validates the fix for issue #283
    // When the header has MORE columns than data rows (4 vs 3), the parser
    // should use the first row as the header (because first_row_length >= mode_length)
    //
    // This commonly occurs with:
    // - Optional/sparse columns
    // - Trailing delimiters in headers
    // - Schema evolution (new columns added but old data not backfilled)
    
    CSVGuessResult format = guess_format("./tests/data/fake_data/wide_header.csv");
    REQUIRE(format.delim == ';');
    REQUIRE(format.header_row == 0);
    
    CSVReader reader("./tests/data/fake_data/wide_header.csv");
    auto col_names = reader.get_col_names();

    // With fix for #283: First row (a;b;c;d) has 4 columns >= mode of 3 columns,
    // so it's correctly identified as the header
    REQUIRE(col_names.size() == 4);
    REQUIRE(col_names[0] == "a");
    REQUIRE(col_names[1] == "b");
    REQUIRE(col_names[2] == "c");
    REQUIRE(col_names[3] == "d");
}
#endif

#ifndef __EMSCRIPTEN__
TEST_CASE("guess_delim() Test - Comments Before Header", "[test_guess_comments_before_header]") {
    // Verify the heuristic still handles comment lines correctly
    // When first row is SHORTER than mode, use first row with mode length as header
    
    CSVGuessResult format = guess_format("./tests/data/fake_data/comments_before_header.csv");
    REQUIRE(format.delim == ';');
    REQUIRE(format.header_row == 2);  // Row 2 is "a;b;c"
    
    CSVReader reader("./tests/data/fake_data/comments_before_header.csv");
    auto col_names = reader.get_col_names();
    
    REQUIRE(col_names.size() == 3);
    REQUIRE(col_names[0] == "a");
    REQUIRE(col_names[1] == "b");
    REQUIRE(col_names[2] == "c");
}
#endif

#ifndef __EMSCRIPTEN__
TEST_CASE("get_col_names(filename, format)", "[test_get_col_names_filename_format]") {
    const std::string path = "./tests/data/fake_data/comments_before_header.csv";

    SECTION("Guessed delimiter and header row") {
        CSVFormat format;
        format.delimiter({ ',', ';' });

        auto col_names = get_col_names(path, format);

        REQUIRE(col_names.size() == 3);
        REQUIRE(col_names[0] == "a");
        REQUIRE(col_names[1] == "b");
        REQUIRE(col_names[2] == "c");
    }

    SECTION("Explicit delimiter and header row") {
        CSVFormat format;
        format.delimiter(';').header_row(2);

        auto col_names = get_col_names(path, format);

        REQUIRE(col_names.size() == 3);
        REQUIRE(col_names[0] == "a");
        REQUIRE(col_names[1] == "b");
        REQUIRE(col_names[2] == "c");
    }
}
#endif
#endif

#include "shared/explicit_error_helpers.hpp"
#include "shared/reader_sources.hpp"

using namespace csv;

TEST_CASE("Format guessing translates errors only at the public boundary", "[explicit_errors][guess_format]") {
    FileGuard file("tests/data/fake_data/explicit_errors_guess_format.csv");
    { std::ofstream out(file.filename); out << "left|right\n3|7\n"; }
    CSVError error;
    SECTION("Successful format") {
        auto format = try_guess_format(file.filename, error, {'|'});
        REQUIRE_FALSE(error);
        REQUIRE(format.delim == '|');
        REQUIRE(format.header_row == 0);
        REQUIRE(format.n_cols == 2);
#if CSV_EXCEPTIONS_ENABLED
        auto throwing = guess_format(file.filename, {'|'});
        REQUIRE(throwing.delim == format.delim);
        REQUIRE(throwing.header_row == format.header_row);
        REQUIRE(throwing.n_cols == format.n_cols);
#endif
    }
    SECTION("Missing source") {
        const auto missing = file.filename + ".missing";
        try_guess_format(missing, error);
        REQUIRE(error.code == CSVErrorCode::OpenFailed);
#if CSV_EXCEPTIONS_ENABLED
        REQUIRE_THROWS_AS(guess_format(missing), std::runtime_error);
#endif
    }
    SECTION("No delimiter candidates") {
        try_guess_format(file.filename, error, {});
        REQUIRE(error.code == CSVErrorCode::InvalidFormat);
#if CSV_EXCEPTIONS_ENABLED
        REQUIRE_THROWS_AS(guess_format(file.filename, {}), std::runtime_error);
#endif
    }
    SECTION("An invalid candidate overrides an earlier successful score") {
        const auto rejected = try_guess_format(file.filename, error, {'|', '"'});
        REQUIRE(error.code == CSVErrorCode::InvalidFormat);
        CHECK(error.context.find("'\"'") != std::string::npos);
        CHECK(rejected.n_cols == 0);
#if CSV_EXCEPTIONS_ENABLED
        CHECK_THROWS_WITH(guess_format(file.filename, {'|', '"'}), error.message());
#endif
        const auto retry = try_guess_format(file.filename, error, {'|', ','});
        REQUIRE_FALSE(error);
        CHECK(retry.delim == '|');
        CHECK(retry.n_cols == 2);
    }
    SECTION("Unsupported encoding") {
        {
            std::ofstream out(file.filename, std::ios::binary);
            const char bytes[] = {'\xFF', '\xFE', 'A', '\0'};
            out.write(bytes, sizeof(bytes));
        }
        try_guess_format(file.filename, error);
        REQUIRE(error.code == CSVErrorCode::UnsupportedEncoding);
        error.clear();
        CHECK(try_get_col_names(file.filename, error).empty());
        CHECK(error.code == CSVErrorCode::UnsupportedEncoding);
        error.clear();
        CHECK(try_get_col_pos(file.filename, "A", error) == CSV_NOT_FOUND);
        CHECK(error.code == CSVErrorCode::UnsupportedEncoding);
#if CSV_EXCEPTIONS_ENABLED
        REQUIRE_THROWS_WITH(guess_format(file.filename), Catch::Matchers::ContainsSubstring("UTF-16"));
        CHECK_THROWS_WITH(get_col_names(file.filename), Catch::Matchers::ContainsSubstring("UTF-16"));
        CHECK_THROWS_WITH(get_col_pos(file.filename, "A"), Catch::Matchers::ContainsSubstring("UTF-16"));
#endif
    }
}

TEST_CASE("Format guessing and reading skip one leading BOM", "[read_unicode_bom][guess_format]") {
    const std::string bom = "\xef\xbb\xbf";
    // A leftover BOM before the opening quote makes the commas look
    // like delimiters. A second BOM in the data must survive unchanged.
    const std::string header = bom + "\"a,b,c,d,e,f\"|count\r\n";
    const std::string input = header + bom + "fruit|17\r\n";
    CSVError error;
    SECTION("Standalone guess") {
        FileGuard file("tests/data/fake_data/guess_bom_header.csv");
        csv_test::write_fixture(file, input);
        const auto guessed = try_guess_format(file.filename, error, {',', '|'});
        REQUIRE_FALSE(error);
        CHECK(guessed.delim == '|');
        CHECK(guessed.n_cols == 2);
    }
    SECTION("Inferred format") {
        csv_test::for_reader_sources(input, CSVFormat::guess_csv(), [&](CSVReader& reader, CSVError& failure) {
            REQUIRE(reader.utf8_bom());
            CHECK(reader.get_col_names() == std::vector<std::string>{"a,b,c,d,e,f", "count"});
            CSVRow row;
            REQUIRE(reader.try_read_row(row, failure));
            CHECK(row.byte_offset() == header.size());
            CHECK(row.try_field(0, failure).get_sv() == bom + "fruit");
            CHECK(row.try_field(1, failure).get_sv() == "17");
            CHECK_FALSE(failure);
        });
    }
    SECTION("Consecutive BOMs") {
        csv_test::for_reader_sources(bom + input.substr(header.size()), CSVFormat::guess_csv(),
            [&](CSVReader& reader, CSVError&) {
                REQUIRE(reader.utf8_bom());
                CHECK(reader.get_col_names() == std::vector<std::string>{bom + "fruit", "17"});
            });
    }
}

TEST_CASE("Format guessing counts the trailing empty field at EOF", "[guess_format]") {
    const std::string sample = "left|\"escaped\"\"quote\"|";
    CSVError error;
    CSVFormat format;
    REQUIRE(format.try_delimiter({',', '|'}, error));

    auto check_header = [&](const std::unique_ptr<CSVReader>& reader) {
        REQUIRE_FALSE(error);
        REQUIRE(reader);
        const std::vector<std::string> expected = {"left", "escaped\"quote", ""};
        REQUIRE(reader->get_col_names() == expected);
    };

    SECTION("Memory-mapped file") {
        FileGuard file("tests/data/fake_data/guess_format_trailing_empty_field.csv");
        { std::ofstream out(file.filename, std::ios::binary); out << sample; }
        const auto guessed = try_guess_format(file.filename, error, {',', '|'});
        REQUIRE_FALSE(error);
        REQUIRE(guessed.delim == '|');
        REQUIRE(guessed.n_cols == 3);
        check_header(CSVReader::try_open(file.filename, error, format));
    }

    SECTION("Stream") {
        std::istringstream stream(sample);
        check_header(CSVReader::try_open(stream, error, format));
    }
}

TEST_CASE("Format guessing uses the reader's quoting", "[guess_format]") {
    using Rows = std::vector<std::vector<std::string>>;
    CSVError error;
    CSVFormat format;

    auto check_read = [&](const std::string& content, const Rows& expected) {
        REQUIRE_FALSE(error);
        csv_test::for_reader_sources(content, format, [&](CSVReader& reader, CSVError& read_error) {
            const std::vector<std::string> header = {"id", "text"};
            CHECK(reader.get_col_names() == header);
            Rows rows;
            CSVRow row;
            while (reader.try_read_row(row, read_error)) {
                rows.push_back(static_cast<std::vector<std::string>>(row));
            }
            REQUIRE_FALSE(read_error);
            CHECK(rows == expected);
        });
    };

    SECTION("Custom quote character and one delimiter") {
        REQUIRE(format.try_quote('\'', error));
        check_read("id,text\n1,'red, green, blue'\n2,'one, two, three'\n",
            {{"1", "red, green, blue"}, {"2", "one, two, three"}});
    }
    SECTION("Custom quote character and several delimiters") {
        REQUIRE(format.try_quote('\'', error));
        REQUIRE(format.try_delimiter({',', ';'}, error));
        check_read("id;text\n1;'red; green; blue'\n2;'one; two; three'\n",
            {{"1", "red; green; blue"}, {"2", "one; two; three"}});
    }
    SECTION("Custom quote character and a line before the header") {
        REQUIRE(format.try_quote('\'', error));
        check_read("'Red, green, blue'\nid,text\n1,'a, b'\n2,c\n", {{"1", "a, b"}, {"2", "c"}});
    }
    SECTION("Quoting turned off") {
        format.quote(false);
        REQUIRE(format.try_delimiter({',', '|'}, error));
        check_read("id|text\n1|\"unclosed\n2|b\n3|c\n", {{"1", "\"unclosed"}, {"2", "b"}, {"3", "c"}});
    }
    SECTION("Default quoting") {
        check_read("id,text\n1,\"red, green, blue\"\n2,'b'\n", {{"1", "red, green, blue"}, {"2", "'b'"}});
    }
}
