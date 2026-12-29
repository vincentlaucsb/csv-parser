#include "csv.hpp"

#if CSV_EXCEPTIONS_ENABLED
#include <fstream>
#include <limits>
#include <sstream>
#include <queue>
#include <list>
#include <catch2/catch_all.hpp>
#include "csv.hpp"
#include "shared/file_guard.hpp"

using namespace csv;
using std::queue;
using std::vector;
using std::string;

TEST_CASE("Numeric Converter Tsts", "[test_convert_number]") {
    SECTION("Large Numbers") {
        // Large numbers: integer larger than uint64 capacity
        REQUIRE(csv::internals::to_string(200000000000000000000.0) == "200000000000000000000.0");
        REQUIRE(csv::internals::to_string(310000000000000000000.0) == "310000000000000000000.0");

        // Powers of 10 above 10^22 are not exact as double
        REQUIRE(csv::internals::to_string(1e23) == "99999999999999991611392.0");
        REQUIRE(csv::internals::to_string(-1e40) == "-10000000000000000303786028427003666890752.0");
        REQUIRE(csv::internals::to_string(1e60)
            == "999999999999999949387135297074018866963645011013410073083904.0");
        REQUIRE(std::stod(csv::internals::to_string(1e300)) == 1e300);
    }

    SECTION("Infinity and NaN") {
        const double infinity = std::numeric_limits<double>::infinity();
        REQUIRE(csv::internals::to_string(infinity) == "inf");
        REQUIRE(csv::internals::to_string(-infinity) == "-inf");
        REQUIRE(csv::internals::to_string(std::numeric_limits<double>::quiet_NaN()) == "nan");
    }

    SECTION("Custom Precision") {
        struct LocalDecimalGuard {
            int saved = internals::DECIMAL_PLACES;
            ~LocalDecimalGuard() { set_decimal_places(saved); }
        } precision_guard;

        // Test setting precision
        REQUIRE(csv::internals::to_string(1.234) == "1.23400");
        REQUIRE(csv::internals::to_string(20.0045) == "20.00450");

        set_decimal_places(2);
        REQUIRE(csv::internals::to_string(1.234) == "1.23");
        // At -O2 GCC could reuse pow10 for different positions in both
        // digit loops, producing non-digits such as "1.G3".
        REQUIRE(csv::internals::to_string(1.23456) == "1.23");
        REQUIRE(csv::internals::to_string(12.3456) == "12.35");
        REQUIRE(csv::internals::to_string(123.45) == "123.45");

        // Expose precision/truncation bug for non-binary-exact decimal inputs.
        // With one decimal place, these should remain .3/.8 respectively.
        set_decimal_places(1);
        REQUIRE(csv::internals::to_string(87.3) == "87.3");
        REQUIRE(csv::internals::to_string(92.8) == "92.8");

        // Regression: rounding should carry into the integral part when needed.
        REQUIRE(csv::internals::to_string(1.96) == "2.0");
        REQUIRE(csv::internals::to_string(-1.96) == "-2.0");
    }

    SECTION("Decimal Numbers x where -1 < x < 0") {
        REQUIRE(csv::internals::to_string(-0.25) == "-0.25000");
        REQUIRE(csv::internals::to_string(-0.625) == "-0.62500");
        REQUIRE(csv::internals::to_string(-0.666) == "-0.66600");
    }

    SECTION("Numbers Close to 10^n - Regression") {
        REQUIRE(csv::internals::to_string(10.0) == "10.0");
        REQUIRE(csv::internals::to_string(100.0) == "100.0");
        REQUIRE(csv::internals::to_string(1000.0) == "1000.0");
        REQUIRE(csv::internals::to_string(10000.0) == "10000.0");
        REQUIRE(csv::internals::to_string(100000.0) == "100000.0");
        REQUIRE(csv::internals::to_string(1000000.0) == "1000000.0");
    }
}

namespace {
    struct DecimalPlacesGuard {
        int previous;

        DecimalPlacesGuard()
            : previous(internals::DECIMAL_PLACES) {}

        ~DecimalPlacesGuard() {
            set_decimal_places(previous);
        }

        DecimalPlacesGuard(const DecimalPlacesGuard&) = delete;
        DecimalPlacesGuard& operator=(const DecimalPlacesGuard&) = delete;
    };

    struct StringOutput {
        std::stringstream stream;

        std::string str() const {
            return stream.str();
        }
    };

#ifndef __EMSCRIPTEN__
    struct FileOutput {
        FileGuard guard;
        std::ofstream stream;

        FileOutput() : guard([]() {
            static int counter = 0;
            return "test_write_csv_output_" + std::to_string(++counter) + ".csv";
        }()) {
            stream.open(guard.filename, std::ios::out | std::ios::trunc);
        }

        std::string str() {
            stream.flush();
            std::ifstream in(guard.filename, std::ios::in);
            std::stringstream buffer;
            buffer << in.rdbuf();
            return buffer.str();
        }
    };
#endif
}

#ifndef __EMSCRIPTEN__
TEMPLATE_TEST_CASE("Basic CSV Writing Cases", "[test_csv_write]", StringOutput, FileOutput) {
    TestType output;
    std::stringstream correct;
    auto writer = make_csv_writer(output.stream);

    SECTION("Escaped Comma") {
        writer << std::array<std::string, 1>({ "Furthermore, this should be quoted." });
        correct << "\"Furthermore, this should be quoted.\"";
    }

    SECTION("Quote Escape") {
        writer << std::array<std::string, 1>({ "\"What does it mean to be RFC 4180 compliant?\" she asked." });
        correct << "\"\"\"What does it mean to be RFC 4180 compliant?\"\" she asked.\"";
    }

    SECTION("Newline Escape") {
        writer << std::array<std::string, 1>({ "Line 1\nLine2" });
        correct << "\"Line 1\nLine2\"";
    }

    SECTION("Leading and Trailing Quote Escape") {
        writer << std::array<std::string, 1>({ "\"\"" });
        correct << "\"\"\"\"\"\"";
    }

    SECTION("Quote Minimal") {
        writer << std::array<std::string, 1>({ "This should not be quoted" });
        correct << "This should not be quoted";
    }
    
    SECTION("Single Column") {
        writer << std::array<std::string, 1>({ "Single column value" });
        correct << "Single column value";
    }

    SECTION("Single Empty Field") {
        writer << std::array<std::string, 1>({ "" });
        correct << "\"\"";
    }

    SECTION("Single Empty Field Tuple") {
        writer << std::make_tuple(std::string());
        correct << "\"\"";
    }

    correct << std::endl;
    REQUIRE(output.str() == correct.str());
}
#endif

#ifndef __EMSCRIPTEN__
TEMPLATE_TEST_CASE("CSV Quote All", "[test_csv_quote_all]", StringOutput, FileOutput) {
    TestType output;
    std::stringstream correct;
    auto writer = make_csv_writer(output.stream, false);

    writer << std::array<std::string, 1>({ "This should be quoted" });
    correct << "\"This should be quoted\"" << std::endl;

    REQUIRE(output.str() == correct.str());
}
#endif

//! [CSV Writer Example]
TEMPLATE_TEST_CASE("CSV/TSV Writer - operator <<", "[test_csv_operator<<]",
    std::vector<std::string>, std::deque<std::string>, std::list<std::string>) {
    std::stringstream output, correct_comma, correct_tab;

    // Build correct strings
    correct_comma << "A,B,C" << std::endl << "\"1,1\",2,3" << std::endl;
    correct_tab << "A\tB\tC" << std::endl << "1,1\t2\t3" << std::endl;

    // Test input
    auto test_row_1 = TestType({ "A", "B", "C" }),
        test_row_2 = TestType({ "1,1", "2", "3" });

    SECTION("CSV Writer") {
        auto csv_writer = make_csv_writer(output);
        csv_writer << test_row_1 << test_row_2;

        REQUIRE(output.str() == correct_comma.str());
    }

    SECTION("TSV Writer") {
        auto tsv_writer = make_tsv_writer(output);
        tsv_writer << test_row_1 << test_row_2;

        REQUIRE(output.str() == correct_tab.str());
    }
}
//! [CSV Writer Example]

//! [CSV write_row Variadic Example]
TEST_CASE("CSV Writer - write_row() with variadic fields", "[test_csv_write_row_variadic]") {
    std::stringstream output, correct;
    auto writer = make_csv_writer(output);

    // Important! Call this or else the default will be used
    set_decimal_places(1);

    // Write rows with mixed types using write_row()
    writer.write_row("Name", "Age", "Score");
    writer.write_row("Alice", 30, 95.5);
        // Use values with binary-exact fractional parts for a stable user-facing example.
        writer.write_row("Bob", 25, 87.5);
        writer.write_row("Charlie", 35, 92.5);

    // Reset to default
    set_decimal_places(5);

    correct << "Name,Age,Score" << std::endl
        << "Alice,30,95.5" << std::endl
            << "Bob,25,87.5" << std::endl
            << "Charlie,35,92.5" << std::endl;

    REQUIRE(output.str() == correct.str());
}
//! [CSV write_row Variadic Example]

TEST_CASE("CSV Writer - auto flush control", "[test_csv_writer_auto_flush]") {
    std::stringstream output;
    auto writer = make_csv_writer(output);

    REQUIRE(writer.get_auto_flush());
    REQUIRE(&writer.set_auto_flush(false) == &writer);
    REQUIRE_FALSE(writer.get_auto_flush());
}

//! [CSV Writer Tuple Example]
struct Time {
    std::string hour;
    std::string minute;

    operator std::string() const {
        std::string ret = hour;
        ret += ":";
        ret += minute;
        
        return ret;
    }
};

#ifndef __clang__
TEST_CASE("CSV Tuple", "[test_csv_tuple]") {
    #ifdef CSV_HAS_CXX17
    Time time = { "5", "30" };
    #else
    std::string time = "5:30";
    #endif
    std::stringstream output, correct_output;
    auto csv_writer = make_csv_writer(output);

    csv_writer << std::make_tuple("One", 2, "Three", 4.0, time)
        << std::make_tuple("One", (short)2, "Three", 4.0f, time)
        << std::make_tuple(-1, -2.0)
        << std::make_tuple(20.2, -20.3, -20.123)
        << std::make_tuple(0.0, 0.0f, 0);

    correct_output << "One,2,Three,4.0,5:30" << std::endl
        << "One,2,Three,4.0,5:30" << std::endl
        << "-1,-2.0" << std::endl
        << "20.20000,-20.30000,-20.12300" << std::endl
        << "0.0,0.0,0" << std::endl;

    REQUIRE(output.str() == correct_output.str());
}
#endif
//! [CSV Writer Tuple Example]

//! [CSV Reordering Example]
TEST_CASE("CSV Writer - Reorder Columns", "[test_csv_reorder]") {
    auto rows = "A,B,C\r\n"
        "1,2,3\r\n"
        "4,5,6"_csv;

    std::stringstream output, correct;
    auto writer = make_csv_writer(output);

    writer << std::vector<std::string>({ "C", "A" });
    for (auto& row : rows) {
        writer << std::vector<std::string>({
            row[csv::string_view("C")].get<std::string>(),
            row[csv::string_view("A")].get<std::string>()
        });
    }

    correct << "C,A" << std::endl
        << "3,1" << std::endl
        << "6,4" << std::endl;

    REQUIRE(output.str() == correct.str());
}
//! [CSV Reordering Example]

//! [CSV Ranges Reordering Example]
#ifdef CSV_HAS_CXX20
#include <ranges>

TEST_CASE("CSV Writer - Reorder with Ranges", "[test_csv_reorder_ranges]") {
    auto rows = "A,B,C\r\n"
        "1,2,3\r\n"
        "4,5,6"_csv;

    std::stringstream output, correct;
    auto writer = make_csv_writer(output);

    // Write header: C, A
    writer << std::vector<std::string>({ "C", "A" });

    // Reorder columns using ranges::views::transform with string_view
    for (auto& row : rows) {
        std::vector<std::string_view> field_names = { "C", "A" };
        auto reordered = field_names
            | std::views::transform([&row](std::string_view field) {
                return row[field];
            });
        writer << reordered;
    }

    correct << "C,A" << std::endl
        << "3,1" << std::endl
        << "6,4" << std::endl;

    REQUIRE(output.str() == correct.str());
}

TEST_CASE("CSV Writer - write_rows()", "[test_csv_write_rows]") {
    SECTION("Nested string-like ranges") {
        std::stringstream output, correct;
        auto writer = make_csv_writer(output);

        std::vector<std::vector<std::string>> rows = {
            { "A", "B", "C" },
            { "1,1", "2", "3" },
            { "\"quoted\"", "line 1\nline 2", "tail" }
        };

        writer.write_rows(rows);

        correct << "A,B,C" << std::endl
            << "\"1,1\",2,3" << std::endl
            << "\"\"\"quoted\"\"\",\"line 1\nline 2\",tail" << std::endl;

        REQUIRE(output.str() == correct.str());
    }

    SECTION("Row-like records exposing to_sv_range()") {
        auto rows =
            "id,name,quote\n"
            "1,Alice,\"Hello, world\"\n"
            "2,Bob,\"Line 1\nLine 2\""_csv;

        std::stringstream output, correct;
        auto writer = make_csv_writer(output);
        writer.write_rows(rows);

        correct << "1,Alice,\"Hello, world\"" << std::endl
            << "2,Bob,\"Line 1\nLine 2\"" << std::endl;

        REQUIRE(output.str() == correct.str());
    }
}
#endif
//! [CSV Ranges Reordering Example]

#ifdef CSV_HAS_CXX20
TEST_CASE("CSV Writer - row-like operator<< and write_row()", "[test_csv_row_like_writer]") {
    SECTION("CSVRow uses the same row-like path as write_rows()") {
        auto rows =
            "id,name,quote\n"
            "1,Alice,\"Hello, world\"\n"
            "2,Bob,\"Line 1\nLine 2\""_csv;

        std::stringstream output, correct;
        auto writer = make_csv_writer(output);

        for (const auto& row : rows) {
            writer << row;
        }

        correct << "1,Alice,\"Hello, world\"" << std::endl
            << "2,Bob,\"Line 1\nLine 2\"" << std::endl;

        REQUIRE(output.str() == correct.str());
    }

    SECTION("DataFrameRow write_row() writes visible fields") {
        auto reader =
            "id,name,age\n"
            "1,Alice,30\n"
            "2,Bob,41"_csv;

        csv::DataFrame<std::string> df(reader, "id");

        std::stringstream output, correct;
        auto writer = make_csv_writer(output);

        writer.write_row(df["1"]);
        writer.write_row(df["2"]);

        correct << "1,Alice,30" << std::endl
            << "2,Bob,41" << std::endl;

        REQUIRE(output.str() == correct.str());
    }
}
#endif

//! [DataFrame Sparse Overlay Write Example]
TEST_CASE("DataFrame - Write with Sparse Overlay", "[test_dataframe_sparse_overlay_write]") {
    auto reader = 
        "id,name,age,occupation,react_experience_years,favorite_hook,quote\n"
        "1,Chad Hooks,28,Senior React Engineer,5,useCallback,\"My useCallback has 12 dependencies and I'm scared to remove any\"\n"
        "2,Tailwind Tim,24,Frontend Architect,3,useEffect,\"I fixed the infinite loop by adding another useEffect\"\n"
        "3,Dan Abramov Disciple,31,Principal React Engineer,7,useMemo,\"If it's not memoized it's not React\"\n"
        "6,Class Component Carl,42,Legacy React Dev,12,none,\"Remember when React was fun? Pepperidge Farm remembers.\""_csv;
    
    auto options = DataFrameOptions();
    options.set_key_column("id");

    csv::DataFrame<std::string> df(reader, options);
    
    // Make sparse edits to specific cells using the overlay
    df["1"]["age"] = "29";  // Chad Hooks has a birthday
    df["3"]["react_experience_years"] = "8";  // Dan got one more year
    df["6"]["quote"] = "Everything is fine in production";  // Updated quote
    
    // Write the modified DataFrame back
    std::stringstream output;
    auto writer = csv::make_csv_writer(output);
    
    writer << df.columns();
    for (auto& row : df) {
#ifdef CSV_HAS_CXX20
        writer << row;
#else
        writer << std::vector<std::string>(row);
#endif
    }
    
    // Verify the sparse edits are in the output
    std::string result = output.str();
    REQUIRE(result.find("1,Chad Hooks,29,") != std::string::npos);  // age updated
    REQUIRE(result.find("3,Dan Abramov Disciple,31,Principal React Engineer,8,") != std::string::npos);  // experience updated
    REQUIRE(result.find("Everything is fine in production") != std::string::npos);  // quote updated
}
//! [DataFrame Sparse Overlay Write Example]

TEST_CASE("Signed integer conversion - extrema regression", "[test_convert_number][regression]") {
    SECTION("Negative integers") {
        // Negating the minimum signed value used to overflow before conversion.
        const int min_int = (std::numeric_limits<int>::min)();
        const long long min_long_long = (std::numeric_limits<long long>::min)();

        REQUIRE(csv::internals::to_string(-1) == "-1");
        REQUIRE(csv::internals::to_string(min_int) == std::to_string(min_int));
        REQUIRE(csv::internals::to_string(min_long_long) == std::to_string(min_long_long));
    }

    SECTION("Non-negative integers") {
        // Converting through size_t can truncate long long on 32-bit platforms.
        const long long max_long_long = (std::numeric_limits<long long>::max)();

        REQUIRE(csv::internals::to_string(0) == "0");
        REQUIRE(csv::internals::to_string(0LL) == "0");
        REQUIRE(csv::internals::to_string(max_long_long) == std::to_string(max_long_long));
    }
}

TEST_CASE("Floating point conversion - high precision regression", "[test_convert_number][regression]") {
    DecimalPlacesGuard precision_guard;
    set_decimal_places(30);

    REQUIRE(csv::internals::to_string(0.5) == "0.500000000000000000000000000000");
    REQUIRE(csv::internals::to_string(0.125) == "0.125000000000000000000000000000");
    REQUIRE(csv::internals::to_string(0.75) == "0.750000000000000000000000000000");
    REQUIRE(csv::internals::to_string(-3.25) == "-3.250000000000000000000000000000");
    REQUIRE(csv::internals::to_string(2.0) == "2.0");
}

TEST_CASE("CSV Writer - signed integer extrema regression", "[test_csv_tuple][regression]") {
    // Exercise the public writer API so extrema stay intact in a mixed tuple.
    const int min_int = (std::numeric_limits<int>::min)();
    const long long min_long_long = (std::numeric_limits<long long>::min)();
    const long long max_long_long = (std::numeric_limits<long long>::max)();
    std::stringstream output, correct;
    auto writer = make_csv_writer(output);

    writer << std::make_tuple(min_int, min_long_long, -1, 0, max_long_long);
    correct << min_int << ',' << min_long_long << ",-1,0," << max_long_long << '\n';

    REQUIRE(output.str() == correct.str());
}

TEST_CASE("CSV Writer: DataFrame document includes visible edits and schema", "[test_csv_writer][document_io]") {
    std::stringstream input("id,name,value\n1,Alice,10\n2,Bob,20\n3,Carol,30\n");
    CSVReader reader(input);
    DataFrame<> frame(reader, DataFrameOptions().set_key_column("id"));
    frame.at(1)["name"] = "B\"ob";
    REQUIRE(frame.column_view("value").erase());
    frame.insert_column(1, "extra", "x;y");
    frame.at(1)["extra"] = "new;value";
    const auto selected = frame.selected_rows({0, 1, 0});
    std::stringstream output;
    DelimWriter<std::stringstream, ';', '"'> writer(output);
    REQUIRE(&(writer << selected) == &writer);
    REQUIRE(output.str() == "id;extra;name\n2;\"new;value\";\"B\"\"ob\"\n");
    REQUIRE(frame["2"]["name"].get<std::string>() == "B\"ob");

#ifdef CSV_HAS_CXX20
    std::stringstream rows_only;
    auto row_writer = make_csv_writer(rows_only);
    row_writer.write_rows(selected);
    REQUIRE(rows_only.str() == "2,new;value,\"B\"\"ob\"\n");
#endif
}

TEST_CASE("CSV Writer: DataFrame header-only documents and quoting", "[test_csv_writer][document_io]") {
    std::stringstream input("first,second\n");
    CSVReader reader(input);
    const DataFrame<> frame(reader);
    REQUIRE(frame.empty());
    std::stringstream output;
    auto writer = make_csv_writer(output, false);
    writer << frame;
    REQUIRE(output.str() == "\"first\",\"second\"\n");
}

TEST_CASE("DataFrame output consumes edited text before the cell expires", "[writer][document_io]") {
    std::istringstream input("value\nold\nempty\n");
    CSVReader reader(input);
    DataFrame<> frame(reader);
    const auto prefix = std::string(128, 'x');
    frame.at(0)[0] = prefix + ",\"quoted\"\nnext";
    frame.at(1)[0] = "";
    std::ostringstream output;
    auto writer = make_csv_writer(output);
    std::string expected;
    SECTION("Document") {
        writer << frame;
        expected = "value\n";
    }
#ifdef CSV_HAS_CXX20
    SECTION("Individual rows") {
        writer.write_row(frame.at(0)).write_row(frame.at(1));
    }
    SECTION("Mutable row range") {
        writer.write_rows(frame);
    }
#endif
    REQUIRE(output.str() == expected + "\"" + prefix + ",\"\"quoted\"\"\nnext\"\n\"\"\n");
}

TEST_CASE("CSV Writer: DataFrame document obeys flush policy", "[test_csv_writer][document_io]") {
    struct CountingBuffer : std::stringbuf {
        int sync_calls = 0;
        int sync() override {
            ++sync_calls;
            return std::stringbuf::sync();
        }
    } buffer;
    std::ostream output(&buffer);
    std::stringstream input("a,b\n1,2\n3,4\n");
    CSVReader reader(input);
    const DataFrame<> frame(reader);
    auto writer = make_csv_writer(output);
    SECTION("Auto-flush once per document and support chaining") {
        writer << frame << std::vector<std::string>{"5", "6"};
        REQUIRE(buffer.sync_calls == 2);
        REQUIRE(buffer.str() == "a,b\n1,2\n3,4\n5,6\n");
    }
    SECTION("Buffered output waits for explicit flush") {
        writer.set_auto_flush(false);
        writer << frame;
        REQUIRE(buffer.sync_calls == 0);
        REQUIRE(buffer.str().empty());
        writer.flush();
        REQUIRE(buffer.sync_calls == 1);
        REQUIRE(buffer.str() == "a,b\n1,2\n3,4\n");
    }
}
#endif

#include "shared/explicit_error_helpers.hpp"

using namespace csv;

namespace {
    class FailingWriteBuffer : public std::streambuf {
        std::streamsize xsputn(const char*, std::streamsize) override { return 0; }
        int_type overflow(int_type) override { return traits_type::eof(); }
    };

    class FailingFlushBuffer : public std::stringbuf {
        int sync() override { return -1; }
    };

    void require_closed_writer(CSVWriter<std::ofstream>& writer) {
        CSVError error;
        REQUIRE_FALSE(writer.try_flush(error));
        REQUIRE(error.code == CSVErrorCode::InvalidArgument);
        REQUIRE_FALSE(writer.try_write_row(error, "closed", 1));
        REQUIRE(error.code == CSVErrorCode::InvalidArgument);
    }
}

TEST_CASE("Numeric formatting survives snprintf failures", "[explicit_errors][writer][convert_number]") {
    struct Case {
        long double value;
        int decimal_places;
        std::string expected;
    };

    // 0.5, 2.5, and 0.125 are exact ties, which go to the even digit
    const std::vector<Case> cases = {
        { 0.0L, 0, "0" }, { 0.0L, 3, "0.000" },
        { 0.5L, 0, "0" }, { 1.5L, 0, "2" }, { 2.5L, 0, "2" }, { 0.125L, 2, "0.12" },
        { 0.375L, 2, "0.38" }, { 999.96875L, 1, "1000.0" }, { 0.0009765625L, 2, "0.00" },
        { 0.5L, 30, "0.500000000000000000000000000000" },
        { 1e23, 0, "99999999999999991611392" },
        { 1e40, 0, "10000000000000000303786028427003666890752" }
    };

    // Results of the measuring and the writing call. -2 stands for the
    // correct length, and every failed write leaves junk behind. No case is
    // 2 characters long, so a result of 2 is always too short or too long.
    const std::vector<std::pair<int, int>> failures = {
        { -1, -1 }, { (std::numeric_limits<int>::min)(), -1 }, { 0, 0 },
        { -2, -1 }, { -2, 0 }, { -2, 2 }, { -2, 1000 }
    };

    for (const auto& test : cases) {
        for (const auto& failure : failures) {
            CAPTURE(test.expected, failure.first, failure.second);
            const auto broken_format = [&](char* buffer, size_t size, int, long double) {
                if (!buffer)
                    return failure.first == -2 ? static_cast<int>(test.expected.size()) : failure.first;
                std::fill(buffer, buffer + size, '#');
                return failure.second;
            };
            REQUIRE(internals::fixed_digits(test.value, test.decimal_places, broken_format)
                == test.expected);
        }

        // The usual path has the same digits
        REQUIRE(internals::fixed_digits(test.value, test.decimal_places) == test.expected);
    }
}

TEST_CASE("Exact digits match snprintf", "[explicit_errors][writer][convert_number]") {
    std::vector<long double> values = {
        0.1L, 1.0L / 3, 2.0L / 3, 87.3, 1234567.891, 1e19L, 1.8446744073709551616e19L, 1e300,
        (std::numeric_limits<double>::max)(), (std::numeric_limits<double>::min)(),
        std::numeric_limits<double>::denorm_min(), std::numeric_limits<long double>::epsilon()
    };
    long double value = 1.2345678901234567891e-20L;
    for (int i = 0; i < 200; ++i, value *= 1.7L) values.push_back(value);

    for (const long double number : values) {
        for (const int decimal_places : { 0, 1, 5, 19, 40 }) {
            CAPTURE(number, decimal_places);
            REQUIRE(internals::exact_fixed_digits(number, decimal_places)
                == internals::fixed_digits(number, decimal_places));
        }
    }
}

TEST_CASE("Checked writers format integers and floating-point numbers", "[explicit_errors][writer][convert_number]") {
    struct PrecisionGuard {
        int previous = internals::DECIMAL_PLACES;
        ~PrecisionGuard() { set_decimal_places(previous); }
    } precision_guard;

    CSVError error;
    std::ostringstream output;
    auto writer = make_csv_writer(output);
    REQUIRE(writer.try_write_row(error, 0, 0.0, 99.0, 100.0));
    REQUIRE_FALSE(error);
    REQUIRE(writer.try_write_row(error, 1e23, -200000000000000000000.0, 1.5));
    REQUIRE_FALSE(error);

    set_decimal_places(30);
    REQUIRE(writer.try_write_row(error, 0.5, -3.25, 7));
    REQUIRE_FALSE(error);
    REQUIRE(output.str() ==
        "0,0.0,99.0,100.0\n"
        "99999999999999991611392.0,-200000000000000000000.0,1.50000\n"
        "0.500000000000000000000000000000,-3.250000000000000000000000000000,7\n");
}

TEST_CASE("Explicit writers report write flush and file-opening failures", "[explicit_errors][writer]") {
    CSVError error;
    SECTION("Write failure") {
        FailingWriteBuffer buffer;
        std::ostream output(&buffer);
        CSVWriter<std::ostream> writer(output);
        REQUIRE_FALSE(writer.try_write_row(error, "left", 23));
        REQUIRE(error.code == CSVErrorCode::WriteFailed);
    }
#ifdef CSV_HAS_CXX20
    SECTION("A failed batch drain leaves the next input row unread") {
        // The first row exceeds the writer's 64 KiB batch threshold.
        std::istringstream input(std::string(70000, 'x') + " next");
        auto rows = std::ranges::istream_view<std::string>(input)
            | std::views::transform([](const std::string& value) {
                return std::array<csv::string_view, 1>{value};
            });
        FailingWriteBuffer buffer;
        std::ostream output(&buffer);
        CSVWriter<std::ostream> writer(output);
        REQUIRE_FALSE(writer.try_write_rows(rows, error));
        REQUIRE(error.code == CSVErrorCode::WriteFailed);
        std::string remaining;
        input >> remaining;
        REQUIRE(remaining == "next");
    }
#endif
    SECTION("Flush failure") {
        FailingFlushBuffer buffer;
        std::ostream output(&buffer);
        CSVWriter<std::ostream> writer(output);
        writer.set_auto_flush(false);
        REQUIRE(writer.try_write_row(error, "left", 23));
        REQUIRE_FALSE(error);
        REQUIRE_FALSE(writer.try_flush(error));
        REQUIRE(error.code == CSVErrorCode::WriteFailed);
    }
    SECTION("Missing output directory") {
        auto writer = CSVWriter<std::ofstream>::try_open(
            "tests/data/fake_data/explicit_errors_missing_directory/out.csv", error);
        REQUIRE_FALSE(writer);
        REQUIRE(error.code == CSVErrorCode::OpenFailed);
    }
    SECTION("Borrowed stream exception settings are preserved") {
        FailingWriteBuffer buffer;
        std::ostream output(&buffer);
        output.exceptions(std::ios::badbit);
        CSVWriter<std::ostream> writer(output);
        REQUIRE_FALSE(writer.try_write_row(error, "left", 23));
#if CSV_EXCEPTIONS_ENABLED
        REQUIRE(error.code == CSVErrorCode::WriteFailed);
#else
        REQUIRE(error.code == CSVErrorCode::InvalidArgument);
#endif
        REQUIRE(output.exceptions() == std::ios::badbit);
    }
    SECTION("Owned output can be explicitly completed") {
        FileGuard file("tests/data/fake_data/explicit_errors_output.csv");
        auto writer = CSVWriter<std::ofstream>::try_open(file.filename, error);
        REQUIRE(writer);
        REQUIRE(writer->try_write_row(error, "a,b", "quoted\"value"));
        REQUIRE(writer->try_close(error));
        REQUIRE_FALSE(error);
        std::ifstream input(file.filename);
        std::stringstream content;
        content << input.rdbuf();
        REQUIRE(content.str() == "\"a,b\",\"quoted\"\"value\"\n");
    }
}

TEST_CASE("Checked DataFrame writing reports short native rows", "[explicit_errors][writer][data_frame]") {
    // KEEP intentionally retains a row shorter than the visible schema. The
    // checked writer must report it rather than asserting in a row view.
    std::istringstream input("a,b\n1\n");
    CSVFormat format;
    format.header_row(0).variable_columns(VariableColumnPolicy::KEEP);
    CSVError error;
    auto reader = CSVReader::try_open(input, error, format);
    REQUIRE(reader);
    auto frame = DataFrame<>::try_create(*reader, error);
    REQUIRE(frame);
    std::ostringstream output;
    CSVWriter<std::ostringstream> writer(output);
#if CSV_EXCEPTIONS_ENABLED
    SECTION("Throwing document writer retains only completed rows") {
        REQUIRE_THROWS_AS(writer << *frame, std::runtime_error);
        writer.flush();
        REQUIRE(output.str() == "a,b\n");
    }
#endif
    SECTION("Complete frame including header") {
        REQUIRE_FALSE(writer.try_write_frame(*frame, error));
        REQUIRE(error.code == CSVErrorCode::IndexOutOfBounds);
    }
#ifdef CSV_HAS_CXX20
    SECTION("Bulk visible rows") {
        REQUIRE_FALSE(writer.try_write_rows(*frame, error));
        REQUIRE(error.code == CSVErrorCode::IndexOutOfBounds);
    }
#endif
}

TEST_CASE("Move assignment preserves buffered rows on their original streams", "[writer]") {
    CSVError error;
    SECTION("Borrowed streams") {
        std::ostringstream first, second;
        {
            CSVWriter<std::ostringstream> target(first), source(second);
            target.set_auto_flush(false);
            source.set_auto_flush(false);
            REQUIRE(target.try_write_row(error, std::make_tuple(11)));
            REQUIRE(source.try_write_row(error, std::make_tuple(22)));
            target = std::move(source);
            REQUIRE(first.str() == "11\n");
            REQUIRE(second.str().empty());
        }
        REQUIRE(first.str() == "11\n");
        REQUIRE(second.str() == "22\n");
    }
    SECTION("Owned files") {
        FileGuard first("tests/data/fake_data/move_assign_first.csv");
        FileGuard second("tests/data/fake_data/move_assign_second.csv");
        {
            auto target = CSVWriter<std::ofstream>::try_open(first.filename, error);
            auto source = CSVWriter<std::ofstream>::try_open(second.filename, error);
            REQUIRE(target);
            REQUIRE(source);
            target->set_auto_flush(false);
            source->set_auto_flush(false);
            REQUIRE(target->try_write_row(error, std::make_tuple(11)));
            REQUIRE(source->try_write_row(error, std::make_tuple(22)));
            *target = std::move(*source);
        }
        std::ifstream first_input(first.filename), second_input(second.filename);
        std::string first_row, second_row;
        REQUIRE(std::getline(first_input, first_row));
        REQUIRE(std::getline(second_input, second_row));
        REQUIRE(first_row == "11");
        REQUIRE(second_row == "22");
        REQUIRE_FALSE(std::getline(first_input, first_row));
        REQUIRE_FALSE(std::getline(second_input, second_row));
    }
}

TEST_CASE("Moving an open writer transfers its buffered output", "[explicit_errors][writer]") {
    FileGuard file("tests/data/fake_data/move_open_writer.csv");
    CSVError error;
    auto writer = CSVWriter<std::ofstream>::try_open(file.filename, error);
    REQUIRE(writer);
    writer->set_auto_flush(false);
    REQUIRE(writer->try_write_row(error, "buffered", 17));
    CSVWriter<std::ofstream> moved(std::move(*writer));
    require_closed_writer(*writer);
    REQUIRE(moved.try_close(error));
    require_closed_writer(moved);

    std::ifstream input(file.filename);
    std::string row;
    REQUIRE(std::getline(input, row));
    CHECK(row == "buffered,17");
    CHECK_FALSE(std::getline(input, row));
}

TEST_CASE("Closing an owned output preserves the first failure", "[explicit_errors][writer]") {
    const bool flushed = GENERATE(false, true);
    CSVError error;
    if (!flushed) error = CSVError(CSVErrorCode::WriteFailed, "flush failed");
    size_t calls = 0;
    SECTION("Close returns a status") {
        const bool closed = GENERATE(false, true);
        const bool success = internals::close_owned_output(flushed, error, [&] {
            ++calls;
            return closed;
        });
        CHECK(success == (flushed && closed));
        if (success) CHECK_FALSE(error);
        if (flushed && !closed) {
            CHECK(error.code == CSVErrorCode::WriteFailed);
            CHECK(error.context == "Failed to close CSV output.");
        }
    }
#if CSV_EXCEPTIONS_ENABLED
    SECTION("Close throws a stream error") {
        const std::ios_base::failure failure("close failed");
        CHECK_FALSE(internals::close_owned_output(flushed, error, [&]() -> bool {
            ++calls;
            throw failure;
        }));
        if (flushed) {
            CHECK(error.code == CSVErrorCode::WriteFailed);
            CHECK(error.context == failure.what());
        }
    }
#endif
    CHECK(calls == 1);
    if (!flushed) CHECK(error.context == "flush failed");
}

TEST_CASE("Moving a closed writer does not reopen its output", "[explicit_errors][writer]") {
    FileGuard first("tests/data/fake_data/explicit_errors_closed_first.csv");
    FileGuard second("tests/data/fake_data/explicit_errors_closed_second.csv");
    CSVError error;
    auto writer = CSVWriter<std::ofstream>::try_open(first.filename, error);
    REQUIRE(writer);
    REQUIRE(writer->try_close(error));
    CSVWriter<std::ofstream> moved(std::move(*writer));
    require_closed_writer(moved);
    auto assigned = CSVWriter<std::ofstream>::try_open(second.filename, error);
    REQUIRE(assigned);
    *assigned = std::move(moved);
    require_closed_writer(*assigned);
}

#ifdef __linux__
TEST_CASE("Moving a writer after failed close keeps it closed", "[explicit_errors][writer]") {
    // /dev/full provides a deterministic owned-file write failure on Linux.
    CSVError error;
    auto writer = CSVWriter<std::ofstream>::try_open("/dev/full", error);
    REQUIRE(writer);
    writer->set_auto_flush(false);
    REQUIRE(writer->try_write_row(error, "buffered", 1));
    REQUIRE_FALSE(writer->try_close(error));
    REQUIRE(error.code == CSVErrorCode::WriteFailed);
    CSVWriter<std::ofstream> moved(std::move(*writer));
    require_closed_writer(moved);
    FileGuard file("tests/data/fake_data/explicit_errors_closed_after_failure.csv");
    auto assigned = CSVWriter<std::ofstream>::try_open(file.filename, error);
    REQUIRE(assigned);
    *assigned = std::move(moved);
    require_closed_writer(*assigned);
}
#endif

TEST_CASE("Checked DataFrame writing retains edits and escapes every record", "[explicit_errors][writer][data_frame]") {
    CSVError error;
    auto reader = try_parse("id,value\n1,17\n2,29\n", error);
    REQUIRE(reader);
    auto frame = DataFrame<>::try_create(*reader, error);
    REQUIRE(frame);
    auto row = frame->try_at(0, error);
    auto cell = row.try_field("value", error);
    REQUIRE(cell.try_assign("x,y", error));
    auto column = frame->try_column_view("value", error);
    std::ostringstream output;
    CSVWriter<std::ostringstream> writer(output);
    writer.set_auto_flush(false);
    REQUIRE(writer.try_write_frame(*frame, error));
    REQUIRE(writer.try_write_row(error, row));
    REQUIRE(writer.try_write_row(error, column));
    REQUIRE(writer.try_flush(error));
    REQUIRE_FALSE(error);
    REQUIRE(output.str() == "id,value\n1,\"x,y\"\n2,29\n1,\"x,y\"\n\"x,y\",29\n");
}

TEST_CASE("Writing owning strings preserves embedded nulls", "[writer][explicit_errors]") {
    const std::string value = std::string(80, 'v') + std::string("\0,\"x", 4);
    std::ostringstream output;
    auto writer = make_csv_writer(output);
    CSVError error;
    REQUIRE(writer.try_write_row(error, std::array<std::string, 1>{{value}}));
    REQUIRE(writer.try_write_row(error, std::tie(value)));
    const std::string escaped = "\"" + std::string(80, 'v') + std::string("\0,\"\"x\"\n", 7);
    REQUIRE(output.str() == escaped + escaped);
}

TEST_CASE("Checked writers preserve a lone empty field", "[explicit_errors][writer][lone_empty_field]") {
    // A one-field row must stay distinct from a zero-field row in every writer API.
    // Construct storage directly: this regression exercises serialization only.
    CSVError storage_error;
    auto row = internals::data_frame::RowStorageBuilder::make_row({""},
        std::make_shared<internals::ColNames>(std::vector<std::string>{"value"}), storage_error);
    const DataFrame<> frame(std::vector<CSVRow>{row});
    const bool quote_minimal = GENERATE(true, false);
    const bool auto_flush = GENERATE(true, false);
    CSVError error;
    std::ostringstream output;
    CSVWriter<std::ostringstream> writer(output, quote_minimal);
    writer.set_auto_flush(auto_flush);
    REQUIRE(writer.try_write_row(error, std::array<std::string, 1>{{"prefix"}}));
    std::string expected = quote_minimal ? "prefix\n" : "\"prefix\"\n";

    SECTION("CSVRow") {
        REQUIRE(writer.try_write_row(error, row));
    }
    SECTION("DataFrame row proxy") {
        REQUIRE(writer.try_write_row(error, *frame.begin()));
    }
    SECTION("Complete DataFrame") {
        REQUIRE(writer.try_write_frame(frame, error));
        expected += quote_minimal ? "value\n" : "\"value\"\n";
    }
#ifdef CSV_HAS_CXX20
    SECTION("Bulk CSVRows") {
        REQUIRE(writer.try_write_rows(std::vector<CSVRow>{row}, error));
    }
    SECTION("Bulk DataFrame rows") {
        REQUIRE(writer.try_write_rows(frame, error));
    }
#endif
    REQUIRE(writer.try_flush(error));
    REQUIRE_FALSE(error);
    REQUIRE(output.str() == expected + "\"\"\n");
}

TEST_CASE("Checked empty-field quoting preserves row width", "[explicit_errors][writer][lone_empty_field]") {
    CSVError storage_error;
    const auto empty_fields = [&](size_t count) {
        return internals::data_frame::RowStorageBuilder::make_row(std::vector<std::string>(count), {}, storage_error);
    };
    CSVError error;
    std::ostringstream output;
    DelimWriter<std::ostringstream, '\t', '\''> writer(output);
    SECTION("Zero fields stay a blank line") {
        REQUIRE(writer.try_write_row(error, empty_fields(0)));
        REQUIRE(output.str() == "\n");
    }
    SECTION("Two empty fields retain their delimiter") {
        REQUIRE(writer.try_write_row(error, empty_fields(2)));
        REQUIRE(output.str() == "\t\n");
    }
    SECTION("A lone empty field uses the configured quote") {
        REQUIRE(writer.try_write_row(error, empty_fields(1)));
        REQUIRE(output.str() == "''\n");
    }
    REQUIRE_FALSE(error);
}

TEST_CASE("Checked writes stop on failure and roll back only their row", "[explicit_errors][writer][checked_range]") {
    struct TestRow {
        struct Field {
            std::string text;
            size_t* invalid_reads;

            csv::string_view get_sv() const {
                if (invalid_reads) ++*invalid_reads;
                return text;
            }
        };

        explicit TestRow(size_t failure) : failure(failure) {}
        size_t size() const { return 3; }
        Field try_field(size_t index, CSVError& error) const {
            error.clear();
            ++accesses;
            if (index == failure) {
                internals::fail_static(error, CSVErrorCode::IndexOutOfBounds, "first field failure");
                return {"unreadable", &invalid_reads};
            }
            return {std::to_string(index), nullptr};
        }

        size_t failure;
        mutable size_t accesses = 0;
        mutable size_t invalid_reads = 0;
    };
    // Each position catches a different tentative prefix/delimiter rollback.
    const size_t failure = GENERATE(size_t{0}, size_t{1}, size_t{2});
    TestRow rows[] = {TestRow(failure), TestRow(3)};
    auto& row = rows[0];
    CSVError error;
    std::ostringstream output;
    CSVWriter<std::ostringstream> writer(output);
    writer.set_auto_flush(false);
    REQUIRE(writer.try_write_row(error, std::array<std::string, 1>{{"prefix"}}));
    SECTION("Single row") {
        REQUIRE_FALSE(writer.try_write_row(error, row));
    }
#ifdef CSV_HAS_CXX20
    SECTION("Batch stops before the next row") {
        REQUIRE_FALSE(writer.try_write_rows(rows, error));
        REQUIRE(rows[1].accesses == 0);
    }
#endif
    REQUIRE(error.code == CSVErrorCode::IndexOutOfBounds);
    REQUIRE(error.message() == "first field failure");
    REQUIRE(row.accesses == failure + 1);
    REQUIRE(row.invalid_reads == 0);
    REQUIRE(output.str().empty());
    REQUIRE(writer.try_write_row(error, std::array<std::string, 1>{{"suffix"}}));
    REQUIRE(writer.try_flush(error));
    REQUIRE(output.str() == "prefix\nsuffix\n");
}

TEST_CASE("Checked writes reject unbound zero-width proxies", "[explicit_errors][writer][checked_range]") {
    CSVError error;
    std::ostringstream output;
    CSVWriter<std::ostringstream> writer(output);
    writer.set_auto_flush(false);
    REQUIRE(writer.try_write_row(error, std::array<std::string, 1>{{"prefix"}}));
    SECTION("Validation precedes size access") {
        struct InvalidRow {
            bool is_valid() const { return false; }
            size_t size() const { ++size_calls; return 0; }
            struct Field { csv::string_view get_sv() const { return {}; } };
            Field try_field(size_t, CSVError&) const { return {}; }
            mutable size_t size_calls = 0;
        } row;
        REQUIRE_FALSE(writer.try_write_row(error, row));
        REQUIRE(row.size_calls == 0);
    }
    SECTION("Unbound DataFrame row") {
        const DataFrameRow<std::string> row;
        REQUIRE_FALSE(writer.try_write_row(error, row));
    }
    SECTION("Unbound DataFrame column") {
        const DataFrameColumn<std::string> column;
        REQUIRE_FALSE(writer.try_write_row(error, column));
    }
    REQUIRE(error.code == CSVErrorCode::InvalidProxy);
    REQUIRE(writer.try_flush(error));
    REQUIRE(output.str() == "prefix\n");
}

TEST_CASE("Checked writes preserve owning access results", "[explicit_errors][writer][checked_range]") {
    struct TestRow {
        struct Field {
            // Keep a temporary owning string alive until the writer consumes it.
            std::string get_sv() const { return "a,\"" + std::string(128, 'x'); }
        };
        size_t size() const { return 1; }
        Field try_field(size_t, CSVError& error) const {
            error.clear();
            return {};
        }
    };
    TestRow row;
    CSVError error;
    std::ostringstream output;
    CSVWriter<std::ostringstream> writer(output);
    REQUIRE(writer.try_write_row(error, row));
    REQUIRE_FALSE(error);
    REQUIRE(output.str() == "\"a,\"\"" + std::string(128, 'x') + "\"\n");
}

#ifdef CSV_HAS_CXX17
TEST_CASE("Checked writes accept immovable field results", "[explicit_errors][writer][checked_range]") {
    struct TestRow {
        struct Field {
            Field() = default;
            Field(const Field&) = delete;
            Field(Field&&) = delete;
            csv::string_view get_sv() const { return "kept"; }
        };
        size_t size() const { return 1; }
        Field try_field(size_t, CSVError& error) const {
            error.clear();
            return Field();
        }
    };
    TestRow row;
    CSVError error;
    std::ostringstream output;
    CSVWriter<std::ostringstream> writer(output);
    REQUIRE(writer.try_write_row(error, row));
    REQUIRE(output.str() == "kept\n");
}
#endif

TEST_CASE("Checked writes retain edited cell storage while writing", "[explicit_errors][writer][checked_range]") {
    CSVError storage_error;
    auto source = internals::data_frame::RowStorageBuilder::make_row({"", ""},
        std::make_shared<internals::ColNames>(std::vector<std::string>{"left", "right"}), storage_error);
    DataFrame<> frame(std::vector<CSVRow>{source});
    CSVError error;
    auto row = frame.try_at(0, error);
    REQUIRE_FALSE(error);
    const std::string edited = "before," + std::string(128, 'x') + "\"after";
    REQUIRE(row.try_field(size_t{0}, error).try_assign(edited, error));
    REQUIRE(row.try_field(size_t{1}, error).try_assign("tail", error));
    const std::string quoted = "\"before," + std::string(128, 'x') + "\"\"after\"";
    std::ostringstream output;
    CSVWriter<std::ostringstream> writer(output);
    std::string expected;
    SECTION("DataFrame row") {
        REQUIRE(writer.try_write_row(error, row));
        expected = quoted + ",tail\n";
    }
    SECTION("DataFrame column") {
        const auto column = frame.try_column_view("left", error);
        REQUIRE_FALSE(error);
        REQUIRE(writer.try_write_row(error, column));
        expected = quoted + "\n";
    }
    SECTION("Complete DataFrame") {
        REQUIRE(writer.try_write_frame(frame, error));
        expected = "left,right\n" + quoted + ",tail\n";
    }
    REQUIRE_FALSE(error);
    REQUIRE(output.str() == expected);
}

TEST_CASE("Checked writers reject failed and borrowed close operations", "[explicit_errors][writer]") {
    CSVError error;
    SECTION("Already failed output") {
        std::ostringstream output;
        output.setstate(std::ios::badbit);
        CSVWriter<std::ostringstream> writer(output);
        REQUIRE_FALSE(writer.try_write_row(error, "left", 23));
        REQUIRE(error.code == CSVErrorCode::WriteFailed);
        REQUIRE(output.str().empty());
    }
    SECTION("Borrowed file and repeated close") {
        FileGuard file("tests/data/fake_data/explicit_errors_borrowed_close.csv");
        std::ofstream output(file.filename);
        CSVWriter<std::ofstream> writer(output);
        REQUIRE_FALSE(writer.try_close(error));
        REQUIRE(error.code == CSVErrorCode::InvalidArgument);
        REQUIRE(output.is_open());
        REQUIRE(writer.try_write_row(error, "left", 23));
        FileGuard owned_file("tests/data/fake_data/explicit_errors_repeated_close.csv");
        auto owned = CSVWriter<std::ofstream>::try_open(owned_file.filename, error);
        REQUIRE(owned);
        REQUIRE(owned->try_close(error));
        REQUIRE_FALSE(owned->try_close(error));
        REQUIRE(error.code == CSVErrorCode::InvalidArgument);
    }
#if CSV_EXCEPTIONS_ENABLED
    SECTION("Destructor contains a buffered stream exception") {
        FailingWriteBuffer buffer;
        std::ostream output(&buffer);
        output.exceptions(std::ios::badbit);
        {
            CSVWriter<std::ostream> writer(output);
            writer.set_auto_flush(false);
            REQUIRE(writer.try_write_row(error, "buffered", 23));
        }
        REQUIRE(output.bad());
    }
#endif
}

// ---- Typed record serialization: the inverse of csv::deserialize ----

namespace {
    struct WriteTrade {
        std::string symbol;
        int quantity;
    };

    struct IndexedTrade { int quantity, price; };
    struct MixedTrade { int quantity, price; };

#if CSV_EXCEPTIONS_ENABLED
    // Factory record: owns its field production and supplies a static header.
    struct WriteWrapped {
        std::string name;
        int score;

        std::vector<std::string> to_csv_fields() const {
            return { name, csv::internals::to_string(score) };
        }
        static std::vector<std::string> csv_header() { return { "name", "score" }; }
    };
#endif
}

template<>
struct csv::record_traits<WriteTrade> {
    template<class Bind>
    static void columns(Bind bind) {
        bind(csv::column("ticker", &WriteTrade::symbol),
            csv::column("quantity", &WriteTrade::quantity));
    }
};

template<>
struct csv::record_traits<IndexedTrade> {
    template<class Bind>
    static void columns(Bind bind) {
        bind(csv::column(1, &IndexedTrade::price), csv::column(0, &IndexedTrade::quantity));
    }
};

template<>
struct csv::record_traits<MixedTrade> {
    template<class Bind>
    static void columns(Bind bind) {
        bind(csv::column("price", &MixedTrade::price), csv::column(0, &MixedTrade::quantity));
    }
};

TEMPLATE_TEST_CASE("Record headers reject positional columns before writing",
    "[serialize][writer]", IndexedTrade, MixedTrade) {
    std::ostringstream output;
    auto writer = csv::make_csv_writer(output);
    writer.set_auto_flush(false);
    writer.write_row("prior", 9);
    CSVError error;
    SECTION("Checked header") {
        REQUIRE_FALSE(writer.write_record_header<TestType>(error));
        REQUIRE(error.code == CSVErrorCode::InvalidArgument);
    }
#if CSV_EXCEPTIONS_ENABLED
    SECTION("Throwing header") {
        REQUIRE_THROWS_AS(writer.write_record_header<TestType>(), std::invalid_argument);
    }
#endif
    // A failed mixed header must leave no prefix in the pending batch.
    REQUIRE(output.str().empty());
    writer.write_record(TestType{12, 47});
    REQUIRE(writer.write_record_header<WriteTrade>(error));
    REQUIRE_FALSE(error);
    REQUIRE(writer.try_flush(error));
    REQUIRE(output.str() == "prior,9\n47,12\nticker,quantity\n");
}

TEST_CASE("Checked record headers report stream failures", "[serialize][writer]") {
    FailingWriteBuffer buffer;
    std::ostream output(&buffer);
#if CSV_EXCEPTIONS_ENABLED
    output.exceptions(GENERATE(std::ios::goodbit, std::ios::badbit));
#endif
    auto writer = csv::make_csv_writer(output);
    CSVError error;
    REQUIRE_FALSE(writer.write_record_header<WriteTrade>(error));
    REQUIRE(error.code == CSVErrorCode::WriteFailed);
}

#if CSV_EXCEPTIONS_ENABLED
TEMPLATE_TEST_CASE("serialize requires names only when generating a header",
    "[serialize]", IndexedTrade, MixedTrade) {
    const std::vector<TestType> rows{{12, 47}, {30, 51}};
    std::ostringstream output;
    REQUIRE_THROWS_AS(csv::serialize(output, rows), std::invalid_argument);
    REQUIRE(output.str().empty());
    REQUIRE(csv::serialize<TestType>(rows, false) == "47,12\n51,30\n");
}

TEST_CASE("serialize writes record_traits records with a header", "[serialize]") {
    std::vector<WriteTrade> trades{ {"GLD", 12}, {"SLV", 30} };
    //! [Serialize example]
    const std::string csv = csv::serialize<WriteTrade>(trades);
    //! [Serialize example]
    REQUIRE(csv == "ticker,quantity\nGLD,12\nSLV,30\n");
}

TEST_CASE("serialize batches whole records and drains the tail", "[serialize]") {
    struct BatchBuffer : std::stringbuf {
        std::vector<std::streamsize> sizes;
        int syncs = 0;
        bool fail_tail = false;

        std::streamsize xsputn(const char* data, std::streamsize size) override {
            sizes.push_back(size);
            if (fail_tail && sizes.size() == 2) size = 1;
            return std::stringbuf::xsputn(data, size);
        }
        int sync() override { ++syncs; return 0; }
    } buffer;
    std::ostream output(&buffer);
    // Two 32 KiB records reach the batch threshold exactly.
    const std::string symbol(32765, 'x');
    const std::vector<WriteTrade> rows{{symbol, 1}, {symbol, 2}, {"last", 3}};
    const auto batch = symbol + ",1\n" + symbol + ",2\n";
    SECTION("Complete range") {
        csv::serialize(output, rows, false);
        REQUIRE(buffer.str() == batch + "last,3\n");
        REQUIRE(buffer.syncs >= 1);
        REQUIRE(buffer.syncs <= 2);
    }
    SECTION("Partial final write is never retried") {
        output.exceptions(std::ios::badbit);
        buffer.fail_tail = true;
        REQUIRE_THROWS_AS(csv::serialize(output, rows, false), std::ios_base::failure);
        REQUIRE(buffer.str() == batch + "l");
    }
    REQUIRE(buffer.sizes == std::vector<std::streamsize>{65536, 7});
}

namespace {
    template<class Record, class Rows, class = void>
    struct accepts_explicit_serialize_record : std::false_type {};

    template<class Record, class Rows>
    struct accepts_explicit_serialize_record<Record, Rows, csv::void_t<
        decltype(csv::serialize<Record>(std::declval<const Rows&>()))>> : std::true_type {};
}

TEST_CASE("serialize requires the explicit record type to match the range", "[serialize]") {
    using Rows = std::vector<WriteWrapped>;
    static_assert(accepts_explicit_serialize_record<WriteWrapped, Rows>::value,
        "A matching explicit record type must be accepted.");
    static_assert(!accepts_explicit_serialize_record<WriteTrade, Rows>::value,
        "An unrelated explicit record type must be rejected.");
    REQUIRE(csv::serialize<WriteWrapped>(Rows{{"alice", 1}}) == "name,score\nalice,1\n");
}

TEST_CASE("serialize can omit the header row", "[serialize]") {
    std::vector<WriteTrade> trades{ {"GLD", 12} };
    REQUIRE(csv::serialize<WriteTrade>(trades, /*write_header=*/false) == "GLD,12\n");
}

TEST_CASE("serialize writes factory records via to_csv_fields and csv_header", "[serialize]") {
    std::vector<WriteWrapped> rows{ {"alice", 1}, {"bob", 2} };
    REQUIRE(csv::serialize<WriteWrapped>(rows) == "name,score\nalice,1\nbob,2\n");
}

TEST_CASE("serialize round-trips with deserialize", "[serialize][deserialize]") {
    std::vector<WriteTrade> original{ {"GLD", 12}, {"SLV", 30}, {"GC", 7} };
    const std::string document = csv::serialize<WriteTrade>(original);
    auto restored = csv::deserialize<WriteTrade>(document);
    REQUIRE(restored.size() == original.size());
    for (size_t i = 0; i < original.size(); ++i) {
        CHECK(restored[i].symbol == original[i].symbol);
        CHECK(restored[i].quantity == original[i].quantity);
    }
}

#ifdef CSV_HAS_REFLECTION
namespace {
    struct WriteReflected {
        [[=csv::Rename("ticker")]] std::string symbol;
        int quantity;
        [[=csv::Transient]] std::string scratch = "ignored";
    };
}

TEST_CASE("serialize honors Rename and Transient on reflected records", "[serialize][reflection]") {
    std::vector<WriteReflected> rows{ {"GLD", 12, "x"}, {"SLV", 30, "y"} };
    // symbol serializes under its renamed header; scratch is omitted entirely.
    REQUIRE(csv::serialize<WriteReflected>(rows) == "ticker,quantity\nGLD,12\nSLV,30\n");
}

namespace {
    // A record with a private field and no opt-in: must not be serialized by default.
    class PrivateWrite {
        std::string symbol_;
        int quantity_ = 0;
    public:
        PrivateWrite() = default;
        PrivateWrite(std::string symbol, int quantity)
            : symbol_(std::move(symbol)), quantity_(quantity) {}
    };
}

TEST_CASE("serialize writes public members only by default", "[serialize][reflection]") {
    // Changing a private/internal field must not silently alter serialization.
    static_assert(!csv::internals::supports_record_write<PrivateWrite>(),
        "A private-field record must not be serializable by default.");
    static_assert(csv::internals::supports_record_write<PrivateWrite, /*ForcePrivate=*/true>(),
        "ForcePrivate=true opts a private-field record into serialization.");
}

TEST_CASE("serialize with ForcePrivate serializes private members", "[serialize][reflection]") {
    std::vector<PrivateWrite> rows{ {"GLD", 12}, {"SLV", 30} };
    const std::string out = csv::serialize<PrivateWrite, /*ForcePrivate=*/true>(rows);
    REQUIRE(out == "symbol_,quantity_\nGLD,12\nSLV,30\n");
}
#endif

namespace {
    // MSVC parses `Index < ...` as a template-id when any class template
    // named Index is visible, including OpenCV FLANN's cvflann::Index.
    template<typename T>
    class Index {};
}

TEST_CASE("CSV Writer compiles when Index is a class template", "[test_csv_tuple][msvc][regression]") {
    std::stringstream output;
    auto writer = make_csv_writer(output);
    writer << std::vector<std::string>{"alpha", "beta"};
    writer << std::make_tuple(std::string("gamma"), 4);
    REQUIRE(output.str() == "alpha,beta\ngamma,4\n");
}
#endif
