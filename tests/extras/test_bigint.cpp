// Standalone test: Catch2 v3 would silently upgrade C++11 to C++14.
#ifdef CSV_TEST_BOOST_FIRST
#include <boost/version.hpp>
// Boost itself warns in C++11; isolate the deliberate include-order test.
#if defined(__GNUC__) && __cplusplus < 201402L && BOOST_VERSION >= 108000
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wcpp"
#pragma GCC diagnostic ignored "-Wpedantic"
#endif
#include <boost/multiprecision/cpp_int.hpp>
#if defined(__GNUC__) && __cplusplus < 201402L && BOOST_VERSION >= 108000
#pragma GCC diagnostic pop
#endif
#endif
#include "csv.hpp"
#include "../shared/file_guard.hpp"
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>

#ifndef CSV_HAS_BIGINT
#error "The bigint test requires the adapter"
#endif

using boost::multiprecision::int128_t;
using boost::multiprecision::uint128_t;
using csv::CSVConversionError;

namespace {
    int failures = 0;

    void check(bool condition, const char* what) {
        if (!condition) {
            std::cerr << what << '\n';
            ++failures;
        }
    }

    template<class T>
    void succeeds(const char* text, const T& expected) {
        const csv::CSVField field{csv::string_view(text)};
        T out = 42;
        CSVConversionError error = CSVConversionError::Overflow;
        check(field.try_get(out, error) && error == CSVConversionError::None &&
            out == expected, text);
        out = 42;
        check(field.try_get(out) && out == expected, text);
#if CSV_EXCEPTIONS_ENABLED
        check(field.get<T>() == expected, text);
#endif
    }

    template<class T>
    void rejects(const char* text, CSVConversionError expected) {
        const csv::CSVField field{csv::string_view(text)};
        T out = 42;
        CSVConversionError error = CSVConversionError::None;
        check(!field.try_get(out, error) && error == expected && out == 42, text);
        check(!field.try_get(out) && out == 42, text);
#if CSV_EXCEPTIONS_ENABLED
        bool threw = false;
        try {
            (void)field.get<T>();
        } catch (const std::runtime_error&) {
            threw = true;
        }
        check(threw, text);
#endif
    }

    void row_conversion(csv::CSVReader& reader) {
        csv::CSVError error;
        csv::CSVRow row;
        if (!reader.try_read_row(row, error)) {
            check(false, "CSV row read");
            return;
        }
        uint128_t positive = 1;
        positive <<= 64u;
        const int128_t negative = -int128_t(positive);
        uint128_t u = 0;
        int128_t s = 0;
        // The row operator is exception-only; use the checked field API in
        // no-exception builds.
        auto first = row.try_field("id", error);
        check(!error && first.try_get(u) && u == positive, "unsigned CSV row");
        auto second = row.try_field("signed_id", error);
        check(!error && second.try_get(s) && s == negative, "signed CSV row");
#if CSV_EXCEPTIONS_ENABLED
        check(row["id"].get<uint128_t>() == positive, "unsigned CSV row get");
        check(row["signed_id"].get<int128_t>() == negative, "signed CSV row get");
#endif
    }
}

int main() {
    const char* max = "340282366920938463463374607431768211455";
    const char* min = "-340282366920938463463374607431768211455";
    const char* above = "340282366920938463463374607431768211456";
    const char* below = "-340282366920938463463374607431768211456";
    uint128_t beyond64 = 1;
    beyond64 <<= 64u;
    succeeds<uint128_t>("18446744073709551616", beyond64);
    succeeds<int128_t>("18446744073709551616", int128_t(beyond64));
    succeeds<int128_t>("-18446744073709551616", -int128_t(beyond64));
    succeeds<uint128_t>(max, (std::numeric_limits<uint128_t>::max)());
    succeeds<int128_t>(max, (std::numeric_limits<int128_t>::max)());
    succeeds<int128_t>(min, (std::numeric_limits<int128_t>::min)());
    rejects<uint128_t>(above, CSVConversionError::Overflow);
    rejects<int128_t>(above, CSVConversionError::Overflow);
    rejects<int128_t>(below, CSVConversionError::Overflow);
    rejects<uint128_t>("-1", CSVConversionError::NegativeToUnsigned);
    rejects<uint128_t>(min, CSVConversionError::NegativeToUnsigned);

    succeeds<uint128_t>("00000018446744073709551616", beyond64);
    succeeds<int128_t>(" -000009 ", int128_t(-9));
    succeeds<int128_t>("+000009", int128_t(9));
    succeeds<uint128_t>("000000000000000000000000000000000000000000000000008", uint128_t(8));
    succeeds<uint128_t>("-0", uint128_t(0));
    succeeds<int128_t>("-0", int128_t(0));
    for (const char* invalid : {"", " ", "+", "-", "--1", "+-1", "abc", "12x",
        "1.2", "1e3", "0x10", "1 2", "340282366920938463463374607431768211456x"}) {
        rejects<int128_t>(invalid, CSVConversionError::NotANumber);
        rejects<uint128_t>(invalid, CSVConversionError::NotANumber);
    }
    const char* input = "id,signed_id\n18446744073709551616,-18446744073709551616\n";
    csv::CSVError error;
    std::istringstream stream(input);
    auto stream_reader = csv::CSVReader::try_open(stream, error);
    check(static_cast<bool>(stream_reader) && !error, "stream opened");
    if (stream_reader) row_conversion(*stream_reader);

#ifdef CSV_TEST_BOOST_FIRST
    FileGuard cleanup("csv_bigint_boost_first_test.csv");
#else
    FileGuard cleanup("csv_bigint_test.csv");
#endif
    {
        std::ofstream file(cleanup.filename, std::ios::binary);
        file << input;
        check(static_cast<bool>(file), "wrote mmap fixture");
    }
    auto file_reader = csv::CSVReader::try_open(cleanup.filename, error);
    check(static_cast<bool>(file_reader) && !error, "file opened");
    if (file_reader) row_conversion(*file_reader);
    return failures != 0;
}
