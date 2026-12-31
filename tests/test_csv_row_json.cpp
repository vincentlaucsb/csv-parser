#include "csv.hpp"

#if CSV_EXCEPTIONS_ENABLED
#include <catch2/catch_all.hpp>
#include "csv.hpp"

#include <sstream>
using namespace csv;

/** Construct a CSVRow object for testing given column names and CSV fields */
CSVRow make_csv_row(std::vector<std::string> data, std::vector<std::string> col_names) {
    // Concatenate vector or strings into one large string
    using namespace csv::internals;

    std::stringstream raw_csv;
    auto writer = make_csv_writer(raw_csv);
    writer << col_names;
    writer << data;

    CSVReader reader(raw_csv);
    CSVRow row;
    reader.read_row(row);

    return row;
}

TEST_CASE("JSON projections without column metadata report missing names", "[csv_row_to_json]") {
    const CSVRow row;
    const internals::JsonConverter converter(row.col_names_ptr());
    const auto field = [](size_t) { return csv::string_view{}; };
    CSVError error;
    CHECK(converter.try_row_to_json<true>(0, field, {}, error) == "{}");
    CHECK_FALSE(error);
    CHECK(converter.try_row_to_json<true>(0, field, {"missing"}, error).empty());
    CHECK(error.code == CSVErrorCode::ColumnNotFound);
}

TEST_CASE("json_escape_string() Test", "[json_escape_string]") {
    using internals::json_escape_string;

    // Assert that special characters are escaped properly
    REQUIRE(json_escape_string("Quote\"Quote") == "Quote\\\"Quote");
    REQUIRE(json_escape_string("RSolidus\\RSolidus")
        == "RSolidus\\\\RSolidus");
    REQUIRE(json_escape_string("Backspace\bBackspace")
        == "Backspace\\bBackspace");
    REQUIRE(json_escape_string("Formfeed\fFormfeed")
        == "Formfeed\\fFormfeed");
    REQUIRE(json_escape_string("Newline\nNewline")
        == "Newline\\nNewline");
    REQUIRE(json_escape_string("CarriageReturn\rCarriageReturn")
        == "CarriageReturn\\rCarriageReturn");
    REQUIRE(json_escape_string("Tab\tTab")
        == "Tab\\tTab");

    // Assert that control characters are escaped properly
    REQUIRE(json_escape_string("Null\0Null")
        == "Null\u0000Null");
}

TEST_CASE("CSVRow to_json() Test", "[csv_row_to_json]") {
    CSVRow row = make_csv_row(
        { "Col 1", "Col 2" },   // Fields
        { "A", "B" }            // Column names
    );

    REQUIRE(row.to_json() == "{\"A\":\"Col 1\",\"B\":\"Col 2\"}");
}

TEST_CASE("CSVRow to_json() Test with Numbers", "[csv_numeric_row_to_json]") {
    CSVRow row = make_csv_row(
        { "1234.3", "234" },    // Fields
        { "A", "B"}             // Column names
    );

    REQUIRE(row.to_json() == "{\"A\":1234.3,\"B\":234}");
}

TEST_CASE("CSVRow to_json() Test - Mixed", "[csv_mixed_row_to_json]") {
    CSVRow row = make_csv_row(
        { "1234.3", "234", "ABCD", "AB1", "1337" },     // Fields
        { "A", "B", "C", "D", "E" }                     // Column names
    );

    SECTION("Full Row") {
        REQUIRE(row.to_json() == "{\"A\":1234.3,\"B\":234,\"C\":\"ABCD\",\"D\":\"AB1\",\"E\":1337}");
    }

    SECTION("Subset") {
        REQUIRE(row.to_json({ "B", "C" }) == "{\"B\":234,\"C\":\"ABCD\"}");
        REQUIRE(row.to_json({ "B", "A" }) == "{\"B\":234,\"A\":1234.3}");
    }
}

TEST_CASE("CSVRow to_json_array() Test() - Mixed", "[csv_mixed_row_to_json_array]") {
    CSVRow row = make_csv_row(
        { "1234.3", "234", "ABCD", "AB1", "1337" },     // Fields
        { "A", "B", "C", "D", "E" }                     // Column names
    );

    SECTION("Full Row") {
        REQUIRE(row.to_json_array() == "[1234.3,234,\"ABCD\",\"AB1\",1337]");
    }

    SECTION("Subset") {
        REQUIRE(row.to_json_array({ "B", "C" }) == "[234,\"ABCD\"]");
        REQUIRE(row.to_json_array({ "B", "A" }) == "[234,1234.3]");
    }
}

TEST_CASE("CSVRow to_json() serializes empty fields as null", "[csv_row_to_json][csv_null]") {
    CSVRow row = make_csv_row(
        { "hello", "", "world" },
        { "Example1", "ShouldBeNull", "Example2" }
    );

    REQUIRE(row.to_json() == "{\"Example1\":\"hello\",\"ShouldBeNull\":null,\"Example2\":\"world\"}");
    REQUIRE(row.to_json({ "ShouldBeNull" }) == "{\"ShouldBeNull\":null}");
    REQUIRE(row.to_json_array() == "[\"hello\",null,\"world\"]");
    REQUIRE(row.to_json_array({ "ShouldBeNull" }) == "[null]");
}

// Reported in: https://github.com/vincentlaucsb/csv-parser/issues/323
TEST_CASE("CSVRow JSON serialization removes numeric leading zeros", "[csv_row_to_json][issue_323]") {
    CSVRow row = make_csv_row(
        { "069", "-00042", "+009", "000", "000.5", "001e2" },
        { "positive", "negative", "positive_sign", "zero", "fraction", "exponent" }
    );

    REQUIRE(row.to_json()
        == "{\"positive\":69,\"negative\":-42,\"positive_sign\":9,\"zero\":0,\"fraction\":0.5,\"exponent\":1e2}");
    REQUIRE(row.to_json_array() == "[69,-42,9,0,0.5,1e2]");
}

TEST_CASE("CSVRow JSON serialization writes valid numbers for every numeric field", "[csv_row_to_json]") {
    CSVRow row = make_csv_row(
        { ".5", "-.5", "+.5", "5.", "1.e5", " 08 ", " +2", "10.25" },
        { "no_int", "neg_no_int", "pos_no_int", "no_frac", "no_frac_exp", "padded_zero", "padded_sign", "plain" }
    );

    REQUIRE(row.to_json_array() == "[0.5,-0.5,0.5,5.0,1.0e5,8,2,10.25]");
}

TEST_CASE("CSVRow JSON serialization writes hexadecimal integers in decimal", "[csv_row_to_json]") {
    // Classification and hex conversion must agree on whitespace and a leading '+'.
    CSVRow row = make_csv_row(
        { "0x1F", "-0X10", "0x7FFFFFFFFFFFFFFF", "10", " \t+0X2A\r\n" },
        { "hex", "neg_hex", "max_hex", "decimal", "padded_hex" }
    );

    REQUIRE(row.to_json_array() == "[31,-16,9223372036854775807,10,42]");
}

// Reported in: https://github.com/vincentlaucsb/csv-parser/issues/68
TEST_CASE("CSVRow to_json() with Wrong Columns", "[csv_json_wrong_cols]") {
    std::stringstream csv_string(R"(A,B,C,
123,345,678,)");

    auto format = CSVFormat();
    format.column_names({ "A", "B" });

    CSVReader reader(csv_string, format);
    CSVRow first_row;
    reader.read_row(first_row);

    // Since the column names provided were wrong, there won't be any data.
    // to_json() method should then produce an empty object instead of segfaulting.
    REQUIRE(first_row.to_json() == "{}");
    REQUIRE(first_row.to_json_array() == "[]");
}
#endif

#include "shared/explicit_error_helpers.hpp"
#include "shared/reader_sources.hpp"

using namespace csv;

TEST_CASE("JSON agrees with eager classification of timestamps and hexadecimal fields", "[csv_row_to_json]") {
    const std::string input =
        "at,malformed,overflow,minimum\n"
        "2024-01-31T23:59:58Z,0x2G,0x8000000000000000,-0X8000000000000000\n";
    CSVFormat format;
    format.header_row(0).eager_field_classification();
    csv_test::for_reader_sources(input, format, [](CSVReader& reader, CSVError& error) {
        CSVRow row;
        REQUIRE(reader.try_read_row(row, error));
        REQUIRE(row.try_field(0, error).type() == DataType::CSV_TIMESTAMP);
        REQUIRE(row.try_field(1, error).type() == DataType::CSV_STRING);
        REQUIRE(row.try_field(2, error).type() == DataType::CSV_STRING);
        REQUIRE(row.try_field(3, error).type() == DataType::CSV_INT64);
        CHECK(row.try_to_json({}, error)
            == R"({"at":"2024-01-31T23:59:58Z","malformed":"0x2G",)"
               R"("overflow":"0x8000000000000000","minimum":-9223372036854775808})");
        CHECK_FALSE(error);
        CHECK(row.try_to_json_array({}, error)
            == R"(["2024-01-31T23:59:58Z","0x2G","0x8000000000000000",-9223372036854775808])");
        CHECK_FALSE(error);
    });
}

TEST_CASE("JSON normalizes digits around decimal points and exponents", "[csv_row_to_json]") {
    CSVError error;
    auto reader = try_parse("fraction,exponent,padded,zero\n0.5,1.e5,01,0E-2\n", error);
    REQUIRE(reader);
    CSVRow row;
    REQUIRE(reader->try_read_row(row, error));
    CHECK(row.try_to_json_array({}, error) == "[0.5,1.0e5,1,0E-2]");
    CHECK_FALSE(error);
}

TEST_CASE("JSON number formatting recognizes only ASCII whitespace and digits", "[csv_row_to_json]") {
    const std::string spaces = " \t\n\v\f\r";
    const std::string digits = "0123456789";
    for (int byte = 0; byte < 256; ++byte) {
        CAPTURE(byte);
        const char ch = static_cast<char>(byte);
        CHECK(internals::is_ascii_space(ch) == (spaces.find(ch) != std::string::npos));
        CHECK(internals::is_ascii_digit(ch) == (digits.find(ch) != std::string::npos));
    }
}

TEST_CASE("JSON numeric helpers leave prior output intact when no number is appended", "[csv_row_to_json]") {
    std::string out = "prefix";
    SECTION("Empty or whitespace-only input") {
        const auto value = GENERATE(as<std::string>{}, "", " \t\n\v\f\r");
        internals::append_json_number(out, value);
        CHECK(out == "prefix");
    }
    SECTION("Missing, malformed or out-of-range hexadecimal digits") {
        const auto value = GENERATE(as<std::string>{}, "0x", "0x2G", "0x8000000000000000");
        CHECK_FALSE(internals::append_json_hex_integer(out, value));
        CHECK(out == "prefix");
    }
}

TEST_CASE("Checked serialization reports unknown names and mismatched widths", "[explicit_errors]") {
    CSVError error;
    CSVFormat format;
    format.header_row(0).variable_columns(VariableColumnPolicy::KEEP);
    auto reader = try_parse("a,b\n3,7,11\n", error, format);
    REQUIRE(reader);
    CSVRow row;
    REQUIRE(reader->try_read_row(row, error));
    REQUIRE(row.try_to_unordered_map(error).empty());
    REQUIRE(error.code == CSVErrorCode::IndexOutOfBounds);
    REQUIRE(row.try_to_unordered_map(error, {"missing"}).empty());
    REQUIRE(error.code == CSVErrorCode::ColumnNotFound);
    REQUIRE(row.try_to_json({"missing"}, error).empty());
    REQUIRE(error.code == CSVErrorCode::ColumnNotFound);
    REQUIRE(row.try_to_json_array({"missing"}, error).empty());
    REQUIRE(error.code == CSVErrorCode::ColumnNotFound);
#if CSV_EXCEPTIONS_ENABLED
    REQUIRE_THROWS_AS(row.to_unordered_map(), std::out_of_range);
#endif
}

TEST_CASE("JSON projections skip absent fields and preserve duplicate selections", "[csv_row_to_json]") {
    CSVError error;
    CSVFormat format;
    format.variable_columns(VariableColumnPolicy::KEEP);
    auto reader = try_parse("a,b,c\n3,7\n", error, format);
    REQUIRE(reader);
    CSVRow row;
    REQUIRE(reader->try_read_row(row, error));

    const std::vector<std::string> subset{"c", "b", "c", "a", "b"};
    CHECK(row.try_to_json(subset, error) == R"({"b":7,"a":3,"b":7})");
    CHECK_FALSE(error);
    CHECK(row.try_to_json_array(subset, error) == "[7,3,7]");
    CHECK_FALSE(error);
    CHECK(row.try_to_json({"a", "missing"}, error).empty());
    CHECK(error.code == CSVErrorCode::ColumnNotFound);
    CHECK(row.try_to_json_array({"c"}, error) == "[]");
    CHECK_FALSE(error);
}

TEST_CASE("CSVRow JSON projections honor case-insensitive column names", "[csv_row_to_json][case_insensitive]") {
    CSVError error;
    CSVFormat format;
    format.column_names_policy(ColumnNamePolicy::CASE_INSENSITIVE);
    auto reader = try_parse("Name,Age,City\nAlice,30,Paris\n", error, format);
    REQUIRE(reader);
    CSVRow row;
    REQUIRE(reader->try_read_row(row, error));
    REQUIRE_FALSE(error);

    CHECK(row.try_to_json({"name", "CITY"}, error) == R"({"Name":"Alice","City":"Paris"})");
    CHECK_FALSE(error);
    CHECK(row.try_to_json_array({"CITY", "age", "name"}, error) == R"(["Paris",30,"Alice"])");
    CHECK_FALSE(error);
    CHECK(row.try_to_json({"missing"}, error).empty());
    CHECK(error.code == CSVErrorCode::ColumnNotFound);
    CHECK(row.try_to_json_array({"missing"}, error).empty());
    CHECK(error.code == CSVErrorCode::ColumnNotFound);
#if CSV_EXCEPTIONS_ENABLED
    CHECK(row.to_json({"name", "CITY"}) == R"({"Name":"Alice","City":"Paris"})");
    CHECK(row.to_json_array({"CITY", "age", "name"}) == R"(["Paris",30,"Alice"])");
    CHECK_THROWS_AS(row.to_json({"missing"}), std::runtime_error);
#endif

    // Default EXACT policy remains case-sensitive.
    auto exact_reader = try_parse("Name,Age\nAlice,30\n", error);
    REQUIRE(exact_reader);
    CSVRow exact_row;
    REQUIRE(exact_reader->try_read_row(exact_row, error));
    CHECK(exact_row.try_to_json({"name"}, error).empty());
    CHECK(error.code == CSVErrorCode::ColumnNotFound);
}

TEST_CASE("JSON writes boolean fields as booleans, not strings", "[csv_row_to_json]") {
    // Classification accepts any casing and surrounding whitespace, but
    // JSON only allows the lowercase literals. Other words stay strings.
    CSVError error;
    auto reader = try_parse(
        "enabled,disabled,mixed,shouting,padded,word\n"
        "true,false,True,FALSE, true ,yes\n", error);
    REQUIRE(reader);
    CSVRow row;
    REQUIRE(reader->try_read_row(row, error));
    CHECK(row.try_to_json({}, error)
        == R"({"enabled":true,"disabled":false,"mixed":true,)"
           R"("shouting":false,"padded":true,"word":"yes"})");
    CHECK_FALSE(error);
    CHECK(row.try_to_json_array({}, error)
        == R"([true,false,true,false,true,"yes"])");
    CHECK_FALSE(error);
}
