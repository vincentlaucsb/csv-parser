#include "csv.hpp"

#if CSV_EXCEPTIONS_ENABLED
// Tests for the CSVRow and CSVField Data Structures

#include <catch2/catch_all.hpp>
#include "csv.hpp"
using namespace csv;

// Construct a CSVRow and assert that its interface works as expected
TEST_CASE("CSVRow Test", "[test_csv_row]") {
    auto reader = "A,B,C,D\r\n"
                  "Col1,Col2,Col3,Col4"_csv;

    CSVRow row;
    reader.read_row(row);
    
    bool error_caught = false;

    SECTION("size() Check") {
        REQUIRE(row.size() == 4);
    }

    SECTION("operator[]") {
        REQUIRE(row[1] == "Col2");
        REQUIRE(row["B"] == "Col2");

        REQUIRE(row[2] == "Col3");
        REQUIRE(row["C"] == "Col3");
    }

    SECTION("operator[] Out of Bounds") {
        try {
            row[4].get<>();
        }
        catch (std::runtime_error&) {
            error_caught = true;
        }

        REQUIRE(error_caught);
    }

    SECTION("operator[] Access Non-Existent Column") {
        try {
            row["Col5"].get<>();
        }
        catch (std::runtime_error&) {
            error_caught = true;
        }

        REQUIRE(error_caught);
    }

    SECTION("Content Check") {
        REQUIRE(std::vector<std::string>(row) ==
            std::vector<std::string>({ "Col1", "Col2", "Col3", "Col4" }));
    }

    /** Allow get_sv() to be used with a const CSVField
     *  
     *  See: https://github.com/vincentlaucsb/csv-parser/issues/86
     *
     */
    SECTION("get_sv() Check") {
        std::vector<std::string> content;

        for (const auto& field : row) {
            content.push_back(std::string(field.get_sv()));
        }

        REQUIRE(std::vector<std::string>(row) ==
            std::vector<std::string>({ "Col1", "Col2", "Col3", "Col4" }));
    }
}

// Integration test for CSVRow/CSVField
TEST_CASE("CSVField operator==", "[test_csv_field_equal]") {
    auto reader = "A,B,C,D\r\n"
                  "1,2,3,3.14"_csv;

    CSVRow row;
    reader.read_row(row);

    REQUIRE(row["A"] == 1);
    REQUIRE(row["B"] == 2);
    REQUIRE(row["C"] == 3);
    REQUIRE(internals::is_equal(row["D"].get<long double>(), 3.14L));
}

#ifndef __EMSCRIPTEN__
TEST_CASE("CSVRow::to_unordered_map", "[test_csv_row]") {
    SECTION("Convert row to full map") {
        CSVReader reader("./tests/data/fake_data/ints_squared.csv");
        
        auto it = reader.begin();
        REQUIRE(it != reader.end());
        auto row_map = it->to_unordered_map();

        REQUIRE(row_map.size() == 2);
        REQUIRE(row_map.count("A") == 1);
        REQUIRE(row_map.count("B") == 1);

        // Verify values are correct
        int a_val = std::stoi(row_map["A"]);
        int b_val = std::stoi(row_map["B"]);
        REQUIRE(b_val == a_val * a_val);
    }

    SECTION("Convert row to subset map") {
        CSVReader reader("./tests/data/fake_data/ints_squared.csv");
        
        auto it = reader.begin();
        REQUIRE(it != reader.end());
        auto row_map = it->to_unordered_map({"A"});

        REQUIRE(row_map.size() == 1);
        REQUIRE(row_map.count("A") == 1);
        REQUIRE(row_map.count("B") == 0);
        REQUIRE(row_map["A"] == "1");
    }
}
#endif
#endif

#include "shared/explicit_error_helpers.hpp"

using namespace csv;

TEST_CASE("Checked map serialization preserves explicit empty subsets", "[explicit_errors]") {
    // Full-map and explicit-subset overloads must keep their distinct empty-subset semantics.
    //! [Checked string input]
    CSVError error;
    auto reader = try_parse("left,right\n3,7\n", error);
    REQUIRE(reader);
    CSVRow row;
    REQUIRE(reader->try_read_row(row, error));
    //! [Checked string input]
    REQUIRE(row.try_to_unordered_map(error).size() == 2);
    REQUIRE_FALSE(error);
    REQUIRE(row.try_to_unordered_map(error, {}).empty());
    REQUIRE_FALSE(error);
    REQUIRE(CSVRow().try_to_unordered_map(error).empty());
    REQUIRE_FALSE(error);
#if CSV_EXCEPTIONS_ENABLED
    REQUIRE(row.to_unordered_map({}).empty());
#endif
}

TEST_CASE("CSVRow value iterators preserve navigation and lifetimes", "[test_csv_row_iter]") {
    // Pure row-view regression: no parser path or large fixture is needed here.
    csv::CSVError storage_error;
    auto row = csv::internals::data_frame::RowStorageBuilder::make_row({"123", "234", "345"}, {}, storage_error);

    SECTION("Dereference and indexing return independent field values") {
        auto it = row.begin();
        auto first = *it;
        auto indexed = it[1];
        ++it;
        REQUIRE(first.get_sv() == "123");
        REQUIRE(indexed.get_sv() == "234");
        REQUIRE(it[-1].get_sv() == "123");
        REQUIRE((2 + row.begin())->get_sv() == "345");
        auto arrow = it.operator->();
        ++it;
        REQUIRE(arrow->get_sv() == "234");
        const auto const_arrow = it.operator->();
        REQUIRE(const_arrow->get_sv() == "345");
    }

    SECTION("Forward arithmetic and ordering") {
        auto it = row.begin();
        REQUIRE((it++)->get_sv() == "123");
        REQUIRE((it--)->get_sv() == "234");
        REQUIRE((++it)->get_sv() == "234");
        REQUIRE((--it)->get_sv() == "123");
        REQUIRE(&(it += 3) == &it);
        REQUIRE(it == row.end());
        REQUIRE(&(it -= 2) == &it);
        REQUIRE(it - row.begin() == 1);
        REQUIRE(row.begin() - it == -1);
        REQUIRE(row.begin() < it);
        REQUIRE(it > row.begin());
        REQUIRE(it <= it);
        REQUIRE(it >= it);
        REQUIRE_FALSE(it < row.begin());
        REQUIRE_FALSE(it > row.end());
        REQUIRE_FALSE(it <= row.begin());
        REQUIRE_FALSE(it >= row.end());
        REQUIRE(std::distance(row.begin(), row.end()) == 3);
    }

    SECTION("Reverse navigation, indexing and ordering") {
        auto it = 1 + row.rbegin();
        REQUIRE(it[0].get_sv() == "234");
        REQUIRE(it[-1].get_sv() == "345");
        REQUIRE(it.base() == row.begin() + 2);
        auto middle = *it;
        REQUIRE((it--)->get_sv() == "234");
        REQUIRE(it->get_sv() == "345");
        REQUIRE((++it)->get_sv() == "234");
        it += 2;
        REQUIRE(it == row.rend());
        REQUIRE((--it)->get_sv() == "123");
        it -= 2;
        REQUIRE(it == row.rbegin());
        REQUIRE(middle.get_sv() == "234");
        REQUIRE(row.rbegin() - row.rend() == -3);
        REQUIRE(row.rbegin() < row.rend());
        REQUIRE(row.rend() > row.rbegin());
        REQUIRE(it <= it);
        REQUIRE(it >= it);
        REQUIRE_FALSE(row.rend() < it);
        REQUIRE_FALSE(it > row.rend());
        REQUIRE_FALSE(row.rend() <= it);
        REQUIRE_FALSE(it >= row.rend());
    }

    SECTION("Copied iterators and standard input algorithms") {
        auto it = row.rbegin();
        auto copy = it;
        ++it;
        REQUIRE(copy->get_sv() == "345");
        REQUIRE(it->get_sv() == "234");
        std::vector<CSVField> fields;
        std::copy(row.rbegin(), row.rend(), std::back_inserter(fields));
        REQUIRE(fields.size() == 3);
        REQUIRE(fields[0].get_sv() == "345");
        REQUIRE(fields[1].get_sv() == "234");
        REQUIRE(fields[2].get_sv() == "123");
        REQUIRE(std::find_if(row.begin(), row.end(), [](CSVField field) {
            return field.get_sv() == "234";
        }) == row.begin() + 1);
    }

    SECTION("The original row can be reassigned and destroyed") {
        auto it = row.begin();
        auto reverse = row.rbegin();
        row = CSVRow();
        REQUIRE((*it).get_sv() == "123");
        REQUIRE((++it)->get_sv() == "234");
        REQUIRE(it[1].get_sv() == "345");
        REQUIRE((*reverse).get_sv() == "345");
        REQUIRE((++reverse)->get_sv() == "234");
    }

    SECTION("Default, empty, single-field and distinct-row iterators") {
        REQUIRE(CSVRow::iterator() == CSVRow::iterator());
        REQUIRE(CSVRow::reverse_iterator() == CSVRow::reverse_iterator());
        CSVRow empty;
        REQUIRE(empty.begin() == empty.end());
        REQUIRE(empty.rbegin() == empty.rend());
        REQUIRE(empty.rend() - empty.rbegin() == 0);
        auto single = internals::data_frame::RowStorageBuilder::make_row({"345"}, {}, storage_error);
        REQUIRE(single.begin() != row.begin());
        auto it = single.rbegin();
        REQUIRE(it[0].get_sv() == "345");
        REQUIRE(++it == single.rend());
        REQUIRE((--it)->get_sv() == "345");
        auto other = internals::data_frame::RowStorageBuilder::make_row({"123", "234", "345"}, {}, storage_error);
        REQUIRE(other.begin() != row.begin());
    }
}

TEST_CASE("CSVRow iterator fields keep lazy parsing state local", "[test_csv_row_iter]") {
    CSVError error;
    auto row = internals::data_frame::RowStorageBuilder::make_row({"1,5"}, {}, error);
    auto field = *row.begin();
    long double value = 0;
    REQUIRE(field.try_parse_decimal(value, ','));
    REQUIRE(value == 1.5L);
    REQUIRE(field.is_float());
    // A fresh dereference must not inherit the previous wrapper's decimal policy.
    REQUIRE((*row.begin()).is_str());
    REQUIRE((*row.rbegin()).is_str());
}

TEST_CASE("CSVRow iterator snapshots preserve decoding and scalar slots", "[test_csv_row_iter]") {
    std::vector<CSVRow> rows;
    {
        auto input = std::make_shared<std::string>("111,222\n333,444\n\"  a\"\"b  \"\n");
        internals::CSVParserCore<std::vector<CSVRow>, true> parser(
            internals::make_parse_flags(',', '"'), internals::make_ws_flags({' '}));
        parser.parse_chunk(*input, input, rows);
    }
    REQUIRE(rows.size() == 3);
    SECTION("Different row offsets and eager scalar positions in the same chunk") {
        auto& first = rows[0];
        auto& second = rows[1];
        auto it = second.begin();
        auto reverse = second.rbegin();
        second = first;
        int value = 0;
        auto third = *it;
        REQUIRE(third.get_sv() == "333");
        REQUIRE(third.try_get(value));
        REQUIRE(value == 333);
        REQUIRE(it[1].try_get(value));
        REQUIRE(value == 444);
        REQUIRE(reverse[1].try_get(value));
        REQUIRE(value == 333);
        REQUIRE((++it)->get_sv() == "444");
        REQUIRE((*reverse).try_get(value));
        REQUIRE(value == 444);
        REQUIRE((++reverse)->get_sv() == "333");
    }
    SECTION("Realized quoted text and whitespace trimming") {
        const auto& row = rows[2];
        REQUIRE(row.begin()->get_sv() == "a\"b");
        REQUIRE((*row.rbegin()).get_sv() == "a\"b");
    }
}

TEST_CASE("CSVRow iterators retain their span across chunk transitions", "[test_csv_row_iter]") {
    using namespace csv_test::explicit_errors;
    const auto& filename = large_csv(false);
    auto validate = [](CSVReader& reader) {
        CSVError error;
        CSVRow row;
        REQUIRE(reader.try_read_row(row, error));
        auto first = row.begin();
        auto last = row.rbegin();
        size_t count = 1;
        while (reader.try_read_row(row, error)) ++count;
        REQUIRE_FALSE(error);
        REQUIRE(count == large_row_count);
        row = CSVRow();
        REQUIRE(first[0].get_sv() == "0");
        REQUIRE(first[3].get_sv() == "3");
        REQUIRE(last[3].get_sv() == "1");
        REQUIRE(last.base() - first == 5);
        REQUIRE((last + 2).base() == 3 + first);
        REQUIRE((++first)->get_sv() == "1");
        REQUIRE(last[0].get_sv() == "4");
        REQUIRE((++last)->get_sv() == "3");
    };
    CSVError error;
    SECTION("Memory-mapped path") {
        auto reader = CSVReader::try_open(filename, error);
        REQUIRE(reader);
        validate(*reader);
    }
    SECTION("Stream path") {
        std::ifstream input(filename, std::ios::binary);
        auto reader = CSVReader::try_open(input, error);
        REQUIRE(reader);
        validate(*reader);
    }
}

TEST_CASE("Packed records survive relocation, source reuse and reader destruction", "[csv_row][packed]") {
    // A large ragged record forces both header growth and payload relocation.
    // The smaller rows cycle through blocks and cross multiple input windows.
    using namespace csv_test::explicit_errors;
    static csv_test::GeneratedFile file("tests/data/fake_data/packed_rows.csv");
    const std::string big(300000, 'q');
    const std::string tail = "|~a|b~~c\nx~||" + std::string("n\0l", 3) + "|  end  ";
    const std::string wide = "1|" + big + "|2|3|4|5|6|7|8|9" + tail;
    const auto& path = file.path([&](std::ostream& out) {
        out << "id|text\r\n0|first\r\n" << wide << "\r\n";
        for (size_t i = 2; i < large_row_count; ++i) out << i << tail << "\r\n";
    });

    const bool eager = GENERATE(false, true);
    CSVFormat format;
    CSVError error;
    REQUIRE(format.try_delimiter('|', error));
    REQUIRE(format.try_quote('~', error));
    REQUIRE(format.try_trim({' '}, error));
    REQUIRE(format.try_chunk_size(1024 * 1024, error));
    format.header_row(0).variable_columns(VariableColumnPolicy::KEEP)
        .threading(eager).speculative_parallel_threads(4).speculative_parallel_min_bytes(1)
        .eager_field_classification(eager);

    CSVRow saved;
    CSVRow::iterator early;
    CSVRow::reverse_iterator last;
    auto validate = [&](CSVReader& reader) {
        CSVRow row;
        size_t count = 0;
        while (reader.try_read_row(row, error)) {
            size_t id = 0;
            if (!row.try_field(0, error).try_get(id) || id != count)
                FAIL("Out-of-order record at " << count);
            if (!count) early = row.begin();
            else if (count == 1) saved = row;
            else if (row.size() != 5 || row.try_field(1, error).get_sv() != "a|b~c\nx"
                || !row.try_field(2, error).get_sv().empty()
                || row.try_field(3, error).get_sv() != csv::string_view("n\0l", 3))
                FAIL("Corrupt decoded data at " << count);
            ++count;
        }
        REQUIRE_FALSE(error);
        REQUIRE(count == large_row_count);
        last = row.rbegin();
#if CSV_ENABLE_THREADS
        if (eager) CHECK(reader.speculative_diagnostics().chunks > 0);
#endif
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

    CHECK(early[1].get_sv() == "first");
    CHECK(last[0].get_sv() == "end");
    CHECK(last[1].get_sv() == csv::string_view("n\0l", 3));
    CHECK(saved.byte_offset() == sizeof("id|text\r\n0|first\r\n") - 1);
    CHECK(saved.raw_length() == wide.size());
    REQUIRE(saved.size() == 14);
    int retained = -1;
    REQUIRE(early[0].try_get(retained));
    CHECK(retained == 0);
    REQUIRE(saved.try_field(9, error).try_get(retained));
    CHECK(retained == 9);
    CHECK(saved.try_field("text", error).get_sv() == big);
    CHECK(saved.try_field(10, error).get_sv() == "a|b~c\nx");
    CHECK(saved.try_field(13, error).get_sv() == "end");
}

namespace {
    template<class Writer>
    void append_packed_field(Writer& writer, size_t i, csv::string_view text) {
        auto* at = writer.prepare(i, text.size());
        REQUIRE(at);
        std::memcpy(at, text.data(), text.size());
        writer.commit(i, text.size());
    }
}

TEST_CASE("Finishing a large eager field keeps its fresh block", "[csv_row][packed]") {
    using namespace csv::internals;
    const size_t width = GENERATE(1, 2);
    const std::string large(300000, 'x');
    PackedWriter<true> writer;
    writer.reset({}, 0, large.size());
    writer.expect(width);
    // Force an oversized allocation at either the first or a later field.
    if (width == 2) append_packed_field(writer, 0, "13");
    append_packed_field(writer, width - 1, large);
    const auto owner = writer.owner();
    const auto* record = writer.finish(width);
    REQUIRE(record);
    REQUIRE(writer.owner() == owner);
    CHECK(Packed::field(record, width, width - 1) == large);
    CHECK(Packed::scalar(record, width - 1).type == DataType::CSV_STRING);
}

TEST_CASE("Packed scalar reservation stops at the text offset limit", "[csv_row][packed]") {
    using namespace csv::internals;
    const CSVChunkIndex max_offset = 8192;
    const size_t width = GENERATE(1, 2);
    const bool extra_byte = GENERATE(false, true);
    CAPTURE(width, extra_byte);
    PackedWriter<true, max_offset> writer;
    writer.reset({}, 0, 4096);
    writer.expect(1);
    // An empty first field forces header growth with no text to copy.
    if (width == 2) append_packed_field(writer, 0, "");
    const size_t overhead = Packed::header(width) + width * sizeof(CSVFieldScalar);
    std::string value = "37";
    value.resize(max_offset - overhead + extra_byte, ' ');
    append_packed_field(writer, width - 1, value);
    const auto owner = writer.owner();
    const auto* record = writer.finish(width);
    REQUIRE(record);
    CHECK((writer.owner() != owner) == extra_byte);
    if (width == 2) {
        CHECK(Packed::field(record, width, 0).empty());
        CHECK(Packed::scalar(record, 0).type == DataType::CSV_NULL);
    }
    CHECK(Packed::field(record, width, width - 1) == value);
    REQUIRE(Packed::scalar(record, width - 1).type == DataType::CSV_INT8);
    CHECK(Packed::scalar(record, width - 1).integer == 37);
}

TEST_CASE("Packed span overflow releases the block and permits another record", "[csv_row][packed]") {
    using namespace csv::internals;
    const std::ptrdiff_t max_span = 64;
    PackedWriter<true, CSV_CHUNK_INDEX_MAX, max_span> writer;
    writer.reset({}, 0, 4096);
    writer.expect(1);
    std::string fitting = "17";
    fitting.resize(max_span - Packed::header(1) - sizeof(CSVFieldScalar), ' ');

    SECTION("Text fits but the scalar extends one byte past the block limit") {
        append_packed_field(writer, 0, fitting + 'x');
        REQUIRE(writer.owner());
        REQUIRE_FALSE(writer.finish(1));
    }
    SECTION("Growing the header displaces one byte of existing text") {
        append_packed_field(writer, 0, std::string(max_span - Packed::header(2) + 1, 'x'));
        REQUIRE_FALSE(writer.prepare(1, 0));
    }
    SECTION("A reserved field exceeds the remaining block space") {
        writer.expect(2);
        append_packed_field(writer, 0, "13");
        REQUIRE_FALSE(writer.prepare(1, max_span - Packed::header(2) - 1));
    }
    SECTION("The header alone fills the block") {
        const size_t width = (max_span - Packed::header(0)) / sizeof(CSVChunkIndex);
        writer.expect(width);
        for (size_t i = 0; i < width; ++i) append_packed_field(writer, i, "");
        REQUIRE_FALSE(writer.prepare(width, 0));
    }
    REQUIRE_FALSE(writer.owner());
    writer.expect(1);
    append_packed_field(writer, 0, fitting);
    const auto* record = writer.finish(1);
    REQUIRE(record);
    CHECK(Packed::field(record, 1, 0) == fitting);
    REQUIRE(Packed::scalar(record, 0).type == DataType::CSV_INT8);
    CHECK(Packed::scalar(record, 0).integer == 17);
}

TEST_CASE("Packed scalar bytes survive a block change at record completion", "[csv_row][packed]") {
    using namespace csv::internals;
    PackedWriter<true> writer;
    writer.reset({}, 0, 4096);
    writer.expect(2);
    append_packed_field(writer, 0, "7");
    append_packed_field(writer, 1, "true");
    const auto* first = writer.finish(2);
    REQUIRE(first);
    auto owner = writer.owner();
    REQUIRE(Packed::load(first) == Packed::header(2) + 5);
    // Leave one byte after the second row's text. Its scalars require a
    // new block, but the first record and its cached values must stay put.
    const size_t used = Packed::load(first) + 2 * sizeof(CSVFieldScalar);
    const std::string padding(4096 - used - Packed::header(2) - 5, 'x');
    append_packed_field(writer, 0, padding);
    append_packed_field(writer, 1, "-4.5");
    REQUIRE(writer.owner() == owner);
    const auto* second = writer.finish(2);
    REQUIRE(second);
    CHECK(writer.owner() != owner);
    CHECK(Packed::field(second, 2, 0) == padding);
    REQUIRE(Packed::scalar(second, 1).type == DataType::CSV_DOUBLE);
    CHECK(Packed::scalar(second, 1).floating == -4.5);
    REQUIRE(Packed::scalar(first, 0).type == DataType::CSV_INT8);
    CHECK(Packed::scalar(first, 0).integer == 7);
    REQUIRE(Packed::scalar(first, 1).type == DataType::CSV_BOOL);
    CHECK(Packed::scalar(first, 1).boolean);
}

TEST_CASE("Packed writer checks sizes before allocation or narrowing", "[csv_row][packed]") {
    internals::PackedWriter<false> writer;
    writer.reset({}, 0, 4096);
    const auto huge = (std::numeric_limits<size_t>::max)();
    CHECK_FALSE(writer.prepare(0, huge));
    CHECK_FALSE(writer.prepare(1, 2));
    CHECK_FALSE(writer.finish(2));
    REQUIRE(writer.prepare(0, 0));
    writer.commit(0, 0);
    CHECK_FALSE(writer.prepare(1, huge));
    CHECK_FALSE(writer.finish(2));
    REQUIRE(writer.prepare(0, 0));
    writer.commit(0, 0);
    const auto* lazy = writer.finish(1);
    REQUIRE(lazy);
    CHECK(internals::Packed::load(lazy) == 0);
    CHECK(internals::Packed::scalar(lazy, 0).type == DataType::UNKNOWN);
    internals::data_frame::RowStorageBuilder builder(nullptr);
    builder.begin_row(huge);
    builder.append_field("x");
    CSVError error;
    CHECK(builder.finish_row(error).empty());
    CHECK(error.code == CSVErrorCode::RowTooLarge);
}

TEST_CASE("Custom quote decoding stays local to each field", "[csv_row][packed]") {
    // Exercise the scalar fallback across unescaped fields, consecutive
    // custom escapes and multiple fields. Include trimming and NULs.
    using namespace csv_test::explicit_errors;
    static csv_test::GeneratedFile file("tests/data/fake_data/escape_runs.csv");
    const std::string values[] = {
        "no escapes", "~", "~~", "~a~b~", "~~x~~", "~~~y~~", "a~b~~c~~~d",
        std::string("zero\0~end", 9), "a|b~c\nx", "", "a~~~~", "~~~~b"
    };
    const size_t variants = sizeof(values) / sizeof(values[0]);
    const auto& path = file.path([&](std::ostream& out) {
        out << "id|value|next|last\r\n";
        for (size_t i = 0; i < large_row_count; ++i) {
            out << i << "|~  ";
            for (char ch : values[i % variants]) {
                if (ch == '~') out << ch;
                out << ch;
            }
            out << "  ~|~x~~y~|end\r\n";
        }
    });

    const bool parallel = GENERATE(false, true);
    CSVFormat format;
    CSVError error;
    REQUIRE(format.try_delimiter('|', error));
    REQUIRE(format.try_quote('~', error));
    REQUIRE(format.try_trim({' '}, error));
    REQUIRE(format.try_chunk_size(1048576, error));
    format.header_row(0).threading(parallel).speculative_parallel_threads(4)
        .speculative_parallel_min_bytes(0).eager_field_classification(parallel);

    auto validate = [&](CSVReader& reader) {
        CSVRow row;
        size_t count = 0;
        while (reader.try_read_row(row, error)) {
            size_t id = 0;
            if (row.size() != 4 || !row.try_field(0, error).try_get(id) || id != count ||
                row.try_field(1, error).get_sv() != csv::string_view(values[count % variants]) ||
                row.try_field(2, error).get_sv() != "x~y" || row.try_field(3, error).get_sv() != "end")
                FAIL("Incorrect quote compaction at record " << count);
            ++count;
        }
        REQUIRE_FALSE(error);
        REQUIRE(count == large_row_count);
#if CSV_ENABLE_THREADS
        if (parallel) CHECK(reader.speculative_diagnostics().chunks > 0);
#endif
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

TEST_CASE("Decoded quote pairs at copy boundaries", "[csv_row][packed]") {
    // Exercise overlapping loads, adjacent pairs and scalar fallback lengths.
    using namespace csv_test::explicit_errors;
    static csv_test::GeneratedFile file("tests/data/fake_data/quote_boundaries.csv");
    std::vector<std::string> values;
    for (size_t length : { 15, 16, 17, 31, 32, 33, 47, 48, 49, 63, 64, 65, 257, 258, 259 }) {
        for (size_t k = 0; k + 2 <= length; ++k)
            values.push_back(std::string(k, 'a') + '"' + std::string(length - k - 2, 'b'));
    }
    for (size_t n = 1; n <= 34; ++n) {
        values.push_back(std::string(n, '"'));
        values.push_back(std::string("x\0y,", 4) + std::string(n, '"') + "\nend");
    }
    values.push_back("1\"2\"3\"4\"5\"6\"7\"8\"9\"");
    const auto& path = file.path([&](std::ostream& out) {
        out << "id,left,right\r\n";
        auto write = [&](const std::string& value) {
            out << '"';
            for (char ch : value) {
                if (ch == '"') out << '"';
                out << ch;
            }
            out << '"';
        };
        for (size_t i = 0; i < large_row_count; ++i) {
            out << i << ',';
            write(values[i % values.size()]);
            out << ',';
            write(i + 1 == large_row_count ? "last\"pair" : "another\"field");
            if (i + 1 != large_row_count) out << "\r\n";
        }
    });

    const bool parallel = GENERATE(false, true);
    CSVFormat format;
    CSVError error;
    REQUIRE(format.try_delimiter(',', error));
    REQUIRE(format.try_chunk_size(1048576, error));
    format.header_row(0).threading(parallel).speculative_parallel_threads(4)
        .speculative_parallel_min_bytes(0).eager_field_classification(parallel);

    auto validate = [&](CSVReader& reader) {
        CSVRow row;
        size_t count = 0;
        while (reader.try_read_row(row, error)) {
            size_t id = 0;
            const char* right = count + 1 == large_row_count ? "last\"pair" : "another\"field";
            if (row.size() != 3 || !row.try_field(0, error).try_get(id) || id != count ||
                row.try_field(1, error).get_sv() != csv::string_view(values[count % values.size()]) ||
                row.try_field(2, error).get_sv() != right)
                FAIL("Incorrect boundary decode at record " << count);
            ++count;
        }
        REQUIRE_FALSE(error);
        REQUIRE(count == large_row_count);
#if CSV_ENABLE_THREADS
        if (parallel) CHECK(reader.speculative_diagnostics().chunks > 0);
#endif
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
