#include "csv.hpp"

#if CSV_EXCEPTIONS_ENABLED
#include "csv.hpp"
#include <chrono>
#include <catch2/catch_all.hpp>
#ifdef CSV_HAS_CXX17
#include <optional>
#endif
#include <cmath>
#include <iostream>
#include <sstream>

using namespace csv;

#include "./shared/float_test_cases.hpp"

TEMPLATE_TEST_CASE("CSVField get<> - String Value", "[test_csv_field_get_string]",
    signed char, short int, int, long long int, double, long double) {
    CSVField field("applesauce");
    REQUIRE(field.get<>() == "applesauce");

    std::string str_out;
    REQUIRE(field.try_get(str_out));
    REQUIRE(str_out == "applesauce");

    csv::string_view sv_out;
    REQUIRE(field.try_get(sv_out));
    REQUIRE(sv_out == "applesauce");

    // Assert that improper conversions attempts are thwarted
    bool ex_caught = false;
    try {
        field.get<TestType>();
    }
    catch (std::runtime_error& err) {
        REQUIRE(std::string(err.what()) == "Not a number.");
        ex_caught = true;
    }

    TestType out = {};
    REQUIRE_FALSE(field.try_get(out));

    REQUIRE(ex_caught);
}

TEST_CASE("CSVField handles default string_view as empty", "[test_csv_field_get_string]") {
    CSVField field((csv::string_view()));

    REQUIRE(field.type() == DataType::CSV_NULL);
    REQUIRE(field.get<csv::string_view>().empty());
    REQUIRE(field.get<std::string>().empty());
}

TEST_CASE("CSVField get<> - Error Messages", "[test_csv_field_get_error]") {
    CSVField field("applesauce");
    
    bool ex_caught = false;
    try {
        field.get<double>();
    }
    catch (std::runtime_error& err) {
        REQUIRE(std::string(err.what()) == "Not a number.");
        ex_caught = true;
    }

    double out = 0;
    REQUIRE_FALSE(field.try_get(out));

    REQUIRE(ex_caught);
}

#ifdef CSV_HAS_STD_EXPECTED
TEST_CASE("CSVField as<T>() returns expected", "[test_csv_field_expected]") {
    //! [CSVField Expected Conversion]
    auto number = CSVField("2019").as<std::uint32_t>();
    REQUIRE(number);
    REQUIRE(*number == 2019);

    auto not_number = CSVField("applesauce").as<std::uint32_t>();
    REQUIRE_FALSE(not_number);
    REQUIRE(not_number.error() == CSVConversionError::NotANumber);

    auto overflow = CSVField("2019").as<signed char>();
    REQUIRE_FALSE(overflow);
    REQUIRE(overflow.error() == CSVConversionError::Overflow);

    auto float_to_int = CSVField("2.718").as<int>();
    REQUIRE_FALSE(float_to_int);
    REQUIRE(float_to_int.error() == CSVConversionError::FloatToInt);

    auto negative_to_unsigned = CSVField("-1").as<std::uint32_t>();
    REQUIRE_FALSE(negative_to_unsigned);
    REQUIRE(negative_to_unsigned.error() == CSVConversionError::NegativeToUnsigned);
    REQUIRE(std::string(csv_conversion_error_message(negative_to_unsigned.error())) ==
        "Negative numbers cannot be converted to unsigned types.");
    //! [CSVField Expected Conversion]
}
#endif

TEST_CASE("CSVField get<>() - Integral Value", "[test_csv_field_get_int]") {
    CSVField this_year("2019");
    REQUIRE(this_year.get<>() == "2019");
    REQUIRE(this_year.get<csv::string_view>() == "2019");
    REQUIRE(this_year.get<int>() == 2019);
    REQUIRE(this_year.get<long long int>() == 2019);
    REQUIRE(this_year.get<float>() == 2019.0f);
    REQUIRE(this_year.get<double>() == 2019.0);
    REQUIRE(this_year.get<long double>() == 2019l);

    int int_out = 0;
    REQUIRE(this_year.try_get(int_out));
    REQUIRE(int_out == 2019);

    long long ll_out = 0;
    REQUIRE(this_year.try_get(ll_out));
    REQUIRE(ll_out == 2019);

    double double_out = 0;
    REQUIRE(this_year.try_get(double_out));
    REQUIRE(double_out == 2019.0);

    std::string str_out;
    REQUIRE(this_year.try_get(str_out));
    REQUIRE(str_out == "2019");

    csv::string_view sv_out;
    REQUIRE(this_year.try_get(sv_out));
    REQUIRE(sv_out == "2019");

    bool ex_caught = false;
    try {
        this_year.get<signed char>();
    }
    catch (std::runtime_error& err) {
        REQUIRE(std::string(err.what()) == "Overflow error.");
        ex_caught = true;
    }

    signed char sc_out = 0;
    REQUIRE_FALSE(this_year.try_get(sc_out));

    REQUIRE(ex_caught);
}

#ifdef CSV_HAS_CXX17
TEST_CASE("CSVField converts to std::optional", "[test_csv_field_optional]") {
    //! [CSVField Optional Conversion]
    std::optional<std::uint32_t> number = CSVField("2019");
    REQUIRE(number);
    REQUIRE(*number == 2019);

    std::optional<std::uint32_t> not_number = CSVField("applesauce");
    REQUIRE_FALSE(not_number);

    std::optional<std::uint32_t> negative_unsigned = CSVField("-1");
    REQUIRE_FALSE(negative_unsigned);

    std::optional<bool> truth = CSVField("true");
    REQUIRE(truth);
    REQUIRE(*truth);

    std::optional<bool> numeric_bool = CSVField("1");
    REQUIRE_FALSE(numeric_bool);
    //! [CSVField Optional Conversion]
}
#endif

TEST_CASE("CSVField get<>() - Integer Boundary Value", "[test_csv_field_get_boundary]") {
    // Note: Tests may fail if compiler defines typenames differently than
    // Microsoft/GCC/clang
    REQUIRE(CSVField("127").get<signed char>() == 127);
    REQUIRE(CSVField("32767").get<short>() == 32767);
    REQUIRE(CSVField("2147483647").get<int>() == 2147483647);

    REQUIRE(CSVField("255").get<unsigned char>() == 255);
    REQUIRE(CSVField("65535").get<unsigned short>() == 65535);
    REQUIRE(CSVField("4294967295").get<unsigned>() == 4294967295);

    signed char sc_out = 0;
    REQUIRE(CSVField("127").try_get(sc_out));
    REQUIRE(sc_out == 127);

    unsigned short us_out = 0;
    REQUIRE(CSVField("65535").try_get(us_out));
    REQUIRE(us_out == 65535);
}

// Test converting a small integer to unsigned and signed integer types
TEMPLATE_TEST_CASE("CSVField get<>() - Integral Value to Int", "[test_csv_field_convert_int]",
    unsigned char, unsigned short, unsigned int, unsigned long long,
    char, short, int, long long int) {
    CSVField savage("21");
    REQUIRE(savage.get<TestType>() == 21);

    TestType out = 0;
    REQUIRE(savage.try_get(out));
    REQUIRE(out == 21);
}

TEST_CASE("CSVField get<>() - Floating Point Value", "[test_csv_field_get_float]") {
    SECTION("Test get() with various float types") {
        //! [CSVField Floating Point Conversion]
        CSVField euler("2.718");
        REQUIRE(euler.get<>() == "2.718");
        REQUIRE(euler.get<csv::string_view>() == "2.718");
        REQUIRE(euler.get<float>() == Catch::Approx(2.718f));
        REQUIRE(euler.get<double>() == Catch::Approx(2.718));
        REQUIRE(internals::is_equal(euler.get<long double>(), 2.718L));

        float float_out = 0;
        REQUIRE(euler.try_get(float_out));
        REQUIRE(float_out == Catch::Approx(2.718f));

        double double_out = 0;
        REQUIRE(euler.try_get(double_out));
        REQUIRE(double_out == Catch::Approx(2.718));

        long double long_double_out = 0;
        REQUIRE(euler.try_get(long_double_out));
        REQUIRE(long_double_out == Catch::Approx(2.718l));

        int int_out = 0;
        REQUIRE_FALSE(euler.try_get(int_out));
        //! [CSVField Floating Point Conversion]
    }

    SECTION("Test get() with various values") {
        std::string input;
        long double expected = 0;

        std::tie(input, expected) =
            GENERATE(table<std::string, long double>(
                csv_test::FLOAT_TEST_CASES));

        CSVField testField(input);

        REQUIRE(internals::is_equal(testField.get<long double>(), expected));
    }
}

TEST_CASE("CSVField try_get<long double>()", "[test_csv_field_try_get_long_double]") {
    SECTION("Numeric value") {
        CSVField field("2.718");
        long double out = 0;

        REQUIRE(field.try_get(out));
        REQUIRE(internals::is_equal(out, 2.718L));
    }

    SECTION("Non-numeric value") {
        CSVField field("not-a-number");
        long double out = 123.0L;

        REQUIRE_FALSE(field.try_get(out));
        REQUIRE(internals::is_equal(out, 123.0L));
    }
}

TEST_CASE("CSVField bool conversion requires boolean classification", "[test_csv_field_bool]") {
    //! [CSVField Bool Conversion]
    SECTION("Numeric fields are not implicitly booleans") {
        bool out = false;
        REQUIRE_FALSE(CSVField("1").try_get(out));
    }

    SECTION("Boolean literals parse as booleans") {
        bool out = false;
        REQUIRE(CSVField("true").try_get(out));
        REQUIRE(out);

        out = true;
        REQUIRE(CSVField("false").try_get(out));
        REQUIRE_FALSE(out);
    }

    SECTION("Other string fields are not implicitly booleans") {
        bool out = false;
        REQUIRE_FALSE(CSVField("truthy").try_get(out));
    }
    //! [CSVField Bool Conversion]
}

TEST_CASE("CSVField timestamp parsing", "[test_csv_field_timestamp]") {
    //! [CSVField Timestamp Conversion]
    CSVField field("1970-01-02T00:00:00.123Z");

    REQUIRE(field.type() == DataType::CSV_TIMESTAMP);

    std::uint64_t milliseconds = 0;
    REQUIRE(field.try_parse_timestamp(milliseconds));
    REQUIRE(milliseconds == 86400123);

    unsigned long long milliseconds_ull = 0;
    REQUIRE(field.try_parse_timestamp(milliseconds_ull));
    REQUIRE(milliseconds_ull == 86400123ULL);

    std::chrono::milliseconds duration_ms(0);
    REQUIRE(field.try_get(duration_ms));
    REQUIRE(duration_ms == std::chrono::milliseconds(86400123));

    std::chrono::seconds duration_s(0);
    REQUIRE(field.try_get(duration_s));
    REQUIRE(duration_s == std::chrono::seconds(86400));

    std::chrono::system_clock::time_point time_point;
    REQUIRE(field.try_get(time_point));
    REQUIRE(time_point.time_since_epoch() == std::chrono::milliseconds(86400123));

    CSVField integer_timestamp("86400123");
    std::chrono::seconds coerced_seconds(0);
    REQUIRE(integer_timestamp.try_parse_timestamp(coerced_seconds));
    REQUIRE(coerced_seconds == std::chrono::seconds(86400));

    std::uint64_t unchanged = 123;
    REQUIRE_FALSE(CSVField("not-a-timestamp").try_parse_timestamp(unchanged));
    REQUIRE(unchanged == 123);

    unchanged = 123;
    REQUIRE_FALSE(CSVField("-1").try_parse_timestamp(unchanged));
    REQUIRE(unchanged == 123);
    //! [CSVField Timestamp Conversion]
}

TEST_CASE("CSVField try_parse_hex()", "[test_csv_field_parse_hex]") {
    //! [CSVField Hex Conversion]
    long long value = 0;

    SECTION("Valid Hex Values") {
        std::unordered_map<std::string, long long> test_cases = {
            {"  A   ", 10},
            {"0A", 10},
            {"0B", 11},
            {"0C", 12},
            {"0D", 13},
            {"0E", 14},
            {"0F", 15},
            {"0x10", 16},
            {"FF", 255},
            {"B00B5", 721077},
            {"D3ADB33F", 3551376191},
            {"  D3ADB33F  ", 3551376191}
        };

        for (auto& _case : test_cases) {
            REQUIRE(CSVField(_case.first).try_parse_hex(value));
            REQUIRE(value == _case.second);
        }
    }

    SECTION("Invalid Values") {
        std::vector<std::string> invalid_test_cases = {
            "", "    ", "carneasda", "carne asada", "0fg"
        };

        for (auto& _case : invalid_test_cases) {
            REQUIRE(CSVField(_case).try_parse_hex(value) == false);
        }
    }

    SECTION("Reject Values Outside Target Type Range") {
        unsigned char byte_value = 0;
        REQUIRE(CSVField("FF").try_parse_hex(byte_value));
        REQUIRE(byte_value == 255);
        REQUIRE_FALSE(CSVField("100").try_parse_hex(byte_value));

        signed char signed_byte_value = 0;
        REQUIRE(CSVField("7F").try_parse_hex(signed_byte_value));
        REQUIRE(signed_byte_value == 127);
        REQUIRE_FALSE(CSVField("80").try_parse_hex(signed_byte_value));

        unsigned int unsigned_value = 0;
        REQUIRE_FALSE(CSVField("-1").try_parse_hex(unsigned_value));
    }
    //! [CSVField Hex Conversion]
}


TEST_CASE("CSVField try_parse_decimal()", "[test_csv_field_parse_hex]") {
    //! [CSVField Decimal Separator Conversion]
    SECTION("Test try_parse_decimal() with non-numeric value") {
        long double output = 0;
        std::string input = "stroustrup";
        CSVField testField(input);

        REQUIRE(testField.try_parse_decimal(output, ',') == false);
        REQUIRE(testField.type() == DataType::CSV_STRING);
    }

    SECTION("Test try_parse_decimal() with integer value") {
        long double output = 0;
        std::string input = "2024";
        CSVField testField(input);

        REQUIRE(testField.try_parse_decimal(output, ',') == true);
        REQUIRE(testField.type() == DataType::CSV_INT16);
        REQUIRE(internals::is_equal(output, 2024.0l));
    }

    SECTION("Test try_parse_decimal() with various valid values") {
        std::string input;
        long double output = 0;
        long double expected = 0;

        std::tie(input, expected) =
            GENERATE(table<std::string, long double>(
                csv_test::FLOAT_TEST_CASES));

        // Replace '.' with ','
        std::replace(input.begin(), input.end(), '.', ',');

        CSVField testField(input);

        REQUIRE(testField.try_parse_decimal(output, ',') == true);
        REQUIRE(testField.type() == DataType::CSV_DOUBLE);
        REQUIRE(internals::is_equal(output, expected));
    }
    //! [CSVField Decimal Separator Conversion]
}

TEMPLATE_TEST_CASE("CSVField get<>() - Disallow Float to Int", "[test_csv_field_get_float_as_int]",
    unsigned char, unsigned short, unsigned int, unsigned long long int,
    signed char, short, int, long long int) {
    CSVField euler("2.718");
    bool ex_caught = false;

    try {
        euler.get<TestType>();
    }
    catch (std::runtime_error& err) {
        REQUIRE(std::string(err.what()) == "Attempted to convert a floating point value to an integral type.");
        ex_caught = true;
    }

    TestType out = 0;
    REQUIRE_FALSE(euler.try_get(out));

    REQUIRE(ex_caught);
}

TEMPLATE_TEST_CASE("CSVField get<>() - Disallow Negative to Unsigned", "[test_csv_field_no_unsigned_neg]",
    unsigned char, unsigned short, unsigned int, unsigned long long int) {
    CSVField neg("-1337");
    bool ex_caught = false;

    try {
        neg.get<TestType>();
    }
    catch (std::runtime_error& err) {
        REQUIRE(std::string(err.what()) == "Negative numbers cannot be converted to unsigned types.");
        ex_caught = true;
    }

    TestType out = 0;
    REQUIRE_FALSE(neg.try_get(out));

    REQUIRE(ex_caught);
}

TEST_CASE("CSVField Equality Operator", "[test_csv_field_operator==]") {
    CSVField field("3.14");
    REQUIRE(field == "3.14");
    REQUIRE(field == 3.14f);
    REQUIRE(field == 3.14);
}
#endif

#include "shared/explicit_error_helpers.hpp"
#include "shared/reader_sources.hpp"
#include <limits>

using namespace csv;

TEST_CASE("Explicit conversion errors share the expected error model", "[explicit_errors]") {
    CSVConversionError error = CSVConversionError::Overflow;
    int value = 42;
    REQUIRE(CSVField("17").try_get(value, error));
    REQUIRE(value == 17);
    REQUIRE(error == CSVConversionError::None);
    REQUIRE_FALSE(CSVField("text").try_get(value, error));
    REQUIRE(error == CSVConversionError::NotANumber);
    REQUIRE(value == 17);
    REQUIRE_FALSE(CSVField("1.5").try_get(value, error));
    REQUIRE(error == CSVConversionError::FloatToInt);
    unsigned positive = 12;
    REQUIRE_FALSE(CSVField("-1").try_get(positive, error));
    REQUIRE(error == CSVConversionError::NegativeToUnsigned);
    signed char small = 0;
    REQUIRE_FALSE(CSVField("128").try_get(small, error));
    REQUIRE(error == CSVConversionError::Overflow);
    std::string text;
    REQUIRE(CSVField("hello").try_get(text, error));
    REQUIRE(text == "hello");
    REQUIRE(error == CSVConversionError::None);
    csv::string_view view;
    REQUIRE(CSVField("view").try_get(view, error));
    REQUIRE(view == "view");
    long double number = 0;
    REQUIRE(CSVField("2.5").try_get(number, error));
    REQUIRE(number == 2.5L);
#ifdef CSV_HAS_STD_EXPECTED
    auto converted = CSVField("1.5").as<int>();
    REQUIRE_FALSE(converted);
    REQUIRE(converted.error() == CSVConversionError::FloatToInt);
#endif
#if CSV_EXCEPTIONS_ENABLED
    REQUIRE_THROWS_AS(CSVField("text").get<int>(), std::runtime_error);
#endif
}

TEST_CASE("CSVField reports overflow for decimals outside the range of double", "[test_csv_field_decimal_range]") {
    const auto text = GENERATE("1e400", "-1.5e309", "3.2e-350", "-2e-400");
    CAPTURE(text);
    const auto check = [&](CSVField field) {
        CSVConversionError reason = CSVConversionError::None;
        double number = 9.5;
        CHECK_FALSE(field.try_get(number, reason));
        CHECK(reason == CSVConversionError::Overflow);
        CHECK(number == 9.5);

        long double wide = 9.5L;
        CHECK_FALSE(field.try_get(wide, reason));
        CHECK(reason == CSVConversionError::Overflow);
        CHECK(wide == 9.5L);
        CHECK_FALSE(field.try_parse_decimal(wide));
        CHECK(wide == 9.5L);
        CHECK(field.get_sv() == text);

        bool boolean = true;
        CHECK_FALSE(field.try_get(boolean, reason));
        CHECK(reason == CSVConversionError::NotANumber);
#if CSV_EXCEPTIONS_ENABLED
        CHECK_THROWS_MATCHES(field.get<double>(), std::runtime_error,
            Catch::Matchers::Message(csv_conversion_error_message(CSVConversionError::Overflow)));
#endif
    };

    SECTION("Fresh field") {
        check(CSVField(text));
    }
    SECTION("Reader fields with eager or lazy classification") {
        const bool eager = GENERATE(false, true);
        CAPTURE(eager);
        CSVFormat format;
        format.eager_field_classification(eager);
        csv_test::for_reader_sources(std::string("value\n") + text + '\n', format,
            [&](CSVReader& reader, CSVError& error) {
                CSVRow row;
                REQUIRE(reader.try_read_row(row, error));
                auto field = row.try_field("value", error);
                REQUIRE_FALSE(error);
                check(field);
            });
    }
}

TEST_CASE("CSVField rejects bigint to long double without changing the output", "[test_csv_field_try_get_long_double]") {
    const auto text = GENERATE("9223372036854775808", "-9223372036854775809");
    CAPTURE(text);
    const auto check = [&](CSVField field) {
        long double value = 9.5L;
        CSVConversionError reason = CSVConversionError::None;
        CHECK_FALSE(field.try_get(value, reason));
        CHECK(reason == CSVConversionError::Overflow);
        CHECK(value == 9.5L);
        CHECK_FALSE(field.try_parse_decimal(value));
        CHECK(value == 9.5L);
        CHECK_FALSE(field.try_parse_decimal(value, ','));
        CHECK(value == 9.5L);
        CHECK(field.type() == DataType::CSV_BIGINT);
        CHECK(field.get_sv() == text);
#if CSV_EXCEPTIONS_ENABLED
        CHECK_THROWS_MATCHES(field.get<long double>(), std::runtime_error,
            Catch::Matchers::Message(csv_conversion_error_message(CSVConversionError::Overflow)));
#endif
#ifdef CSV_HAS_CXX17
        const std::optional<long double> optional = field;
        CHECK_FALSE(optional);
#endif
#ifdef CSV_HAS_STD_EXPECTED
        const auto result = field.as<long double>();
        REQUIRE_FALSE(result);
        CHECK(result.error() == CSVConversionError::Overflow);
#endif
    };

    SECTION("Fresh field") {
        check(CSVField(text));
    }
    SECTION("Decimal parsing first caches the bigint classification") {
        CSVField field(text);
        long double value = -3.25L;
        CHECK_FALSE(field.try_parse_decimal(value));
        CHECK(value == -3.25L);
        REQUIRE(field.type() == DataType::CSV_BIGINT);
        check(field);
    }
    SECTION("Reader fields with eager or lazy classification") {
        const bool eager = GENERATE(false, true);
        CAPTURE(eager);
        CSVFormat format;
        format.eager_field_classification(eager);
        csv_test::for_reader_sources(std::string("value\n") + text + '\n', format,
            [&](CSVReader& reader, CSVError& error) {
                CSVRow row;
                REQUIRE(reader.try_read_row(row, error));
                auto field = row.try_field(0, error);
                REQUIRE_FALSE(error);
                check(field);
            });
    }
}

TEST_CASE("CSVField converts signed 64-bit endpoints to long double", "[test_csv_field_try_get_long_double]") {
    const bool negative = GENERATE(false, true);
    CSVField field(negative ? "-9223372036854775808" : "9223372036854775807");
    const auto endpoint = negative ? (std::numeric_limits<std::int64_t>::min)()
                                   : (std::numeric_limits<std::int64_t>::max)();
    CSVConversionError reason = CSVConversionError::Overflow;
    long double value = 0;
    REQUIRE(field.try_get(value, reason));
    CHECK(reason == CSVConversionError::None);
    CHECK(value == static_cast<long double>(endpoint));
    value = 0;
    REQUIRE(field.try_parse_decimal(value, ','));
    CHECK(value == static_cast<long double>(endpoint));
    CHECK(field.type() == DataType::CSV_INT64);
}

TEST_CASE("Const CSVField reads preserve lazy conversion semantics", "[const_csv_field]") {
    // These objects are genuinely const, not just references to mutable fields.
    // All classification writes must therefore be confined to mutable caches.
    SECTION("Predicates followed by repeated numeric conversions") {
        const CSVField field("123");
        REQUIRE(field.is_num());
        REQUIRE(field.is_int());
        REQUIRE_FALSE(field.is_float());
        REQUIRE_FALSE(field.is_str());
        REQUIRE_FALSE(field.is_null());
        REQUIRE(field == 123);
        int integer = 0;
        double floating = 0;
        long double wide = 0;
        REQUIRE(field.try_get(integer));
        REQUIRE(integer == 123);
        REQUIRE(field.try_get(floating));
        REQUIRE(floating == 123.0);
        REQUIRE(field.try_get(wide));
        REQUIRE(wide == 123.0L);
        REQUIRE(field.type() == DataType::CSV_INT8);
        REQUIRE(field.get_sv() == "123");
#if CSV_EXCEPTIONS_ENABLED
        REQUIRE(field.get<int>() == 123);
        REQUIRE(field.get<double>() == 123.0);
        REQUIRE(field.get<long double>() == 123.0L);
        REQUIRE(field.get<std::string>() == "123");
        REQUIRE(field.get<csv::string_view>() == "123");
#endif
    }
    SECTION("Float, text, null and bool classification") {
        const CSVField number("2.5");
        const CSVField text("hello");
        const CSVField empty("");
        const CSVField boolean("true");
        REQUIRE(number.is_float());
        REQUIRE(text.is_str());
        REQUIRE(empty.is_null());
        REQUIRE(boolean.is_bool());
        bool value = false;
        REQUIRE(boolean.try_get(value));
        REQUIRE(value);
        std::string copied;
        csv::string_view view;
        REQUIRE(text.try_get(copied));
        REQUIRE(copied == "hello");
        REQUIRE(text.try_get(view));
        REQUIRE(view == "hello");
    }
    SECTION("Fields without a numeric value do not compare equal to zero") {
        const CSVField oversized("9223372036854775808");
        REQUIRE(oversized.type() == DataType::CSV_BIGINT);
        CHECK_FALSE(oversized == 0);
        CHECK_FALSE(CSVField("") == 0);
        CHECK_FALSE(CSVField("text") == 0);
        CHECK_FALSE(CSVField("1970-01-01T00:00:00Z") == 0);
    }
    SECTION("Conversion failures preserve outputs and interpretation") {
        const CSVField fractional("1.5");
        int integer = 99;
        CSVConversionError error;
        REQUIRE_FALSE(fractional.try_get(integer, error));
        REQUIRE(error == CSVConversionError::FloatToInt);
        REQUIRE(integer == 99);
        double floating = 0;
        REQUIRE(fractional.try_get(floating, error));
        REQUIRE(error == CSVConversionError::None);
        REQUIRE(floating == 1.5);
        REQUIRE(fractional.is_float());
        REQUIRE(fractional.get_sv() == "1.5");
#if CSV_EXCEPTIONS_ENABLED
        REQUIRE_THROWS_AS(fractional.get<int>(), std::runtime_error);
#endif
    }
    SECTION("Const timestamp and hexadecimal readers") {
        const CSVField timestamp("2024-01-31T23:59:58Z");
        REQUIRE(timestamp.is_timestamp());
        std::uint64_t milliseconds = 0;
        unsigned long long wide = 0;
        REQUIRE(timestamp.try_parse_timestamp(milliseconds));
        REQUIRE(milliseconds == 1706745598000ULL);
        REQUIRE(timestamp.try_parse_timestamp(wide));
        REQUIRE(wide == milliseconds);
        std::chrono::milliseconds duration;
        REQUIRE(timestamp.try_parse_timestamp(duration));
        REQUIRE(duration.count() == static_cast<std::int64_t>(milliseconds));
        std::chrono::time_point<std::chrono::system_clock, std::chrono::milliseconds> point;
        REQUIRE(timestamp.try_parse_timestamp(point));
        REQUIRE(point.time_since_epoch() == duration);
        REQUIRE(timestamp.try_get(duration));
        REQUIRE(timestamp.try_get(point));
        const CSVField hex("ff");
        int value = 0;
        REQUIRE(hex.try_parse_hex(value));
        REQUIRE(value == 255);
        REQUIRE(hex.is_str());
    }
    SECTION("Rejected timestamps preserve each destination") {
        const CSVField negative("-1");
        unsigned long long wide = 17;
        std::chrono::seconds duration(23);
        std::chrono::time_point<std::chrono::system_clock, std::chrono::seconds> point(
            std::chrono::seconds(31));
        // Select the template even when uint64_t aliases unsigned long long.
        CHECK_FALSE(negative.try_parse_timestamp<unsigned long long>(wide));
        CHECK(wide == 17);
        CHECK_FALSE(negative.try_parse_timestamp(duration));
        CHECK(duration.count() == 23);
        CHECK_FALSE(negative.try_parse_timestamp(point));
        CHECK(point.time_since_epoch().count() == 31);
    }
    SECTION("Decimal parsing preserves null and boolean classifications") {
        CSVField empty("");
        CSVField boolean("true");
        long double value = 9.5L;
        CHECK_FALSE(empty.try_parse_decimal(value));
        CHECK(value == 9.5L);
        CHECK(empty.is_null());
        CHECK_FALSE(empty.try_parse_decimal(value, ','));
        CHECK(value == 9.5L);
        CHECK_FALSE(boolean.try_parse_decimal(value));
        CHECK(value == 9.5L);
        CHECK(boolean.is_bool());
    }
    SECTION("A mismatched decimal separator clears the previous numeric interpretation") {
        CSVField decimal("1.25");
        REQUIRE(decimal.is_float());
        long double value = 0;
        REQUIRE_FALSE(decimal.try_parse_decimal(value, ','));
        CHECK(decimal.is_str());
        CHECK(decimal.get_sv() == "1.25");
        REQUIRE(decimal.try_parse_decimal(value, '.'));
        CHECK(value == 1.25L);
    }
    SECTION("Explicit decimal interpretation is retained in a const view") {
        CSVField decimal("1,5");
        long double value = 0;
        REQUIRE(decimal.try_parse_decimal(value, ','));
        const CSVField& field = decimal;
        REQUIRE(field.is_float());
        REQUIRE(field.try_get(value));
        REQUIRE(value == 1.5L);
        REQUIRE(field.get_sv() == "1,5");
    }
#ifdef CSV_HAS_CXX17
    SECTION("Const optional conversions") {
        const CSVField field("123");
        const CSVField text("hello");
        std::optional<int> number = field;
        std::optional<int> invalid = text;
        REQUIRE(number);
        REQUIRE(*number == 123);
        REQUIRE_FALSE(invalid);
    }
#endif
#ifdef CSV_HAS_STD_EXPECTED
    SECTION("Const expected conversions") {
        const CSVField field("123");
        const CSVField invalid("text");
        const auto number = field.as<int>();
        REQUIRE(number);
        REQUIRE(*number == 123);
        REQUIRE(invalid.as<int>().error() == CSVConversionError::NotANumber);
    }
#endif
}
