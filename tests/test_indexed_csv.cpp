#include <catch2/catch_all.hpp>
#include "csv_indexed.hpp"
#include "csv_document.hpp"
#include "indexed_data_frame.hpp"
#include "shared/binary_fixture.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#if defined(__linux__)
#include <signal.h>
#include <sys/resource.h>
#include <sys/stat.h>
#endif

static_assert(std::is_same<csv::Document, csv::IndexedDataFrame<>>::value,
    "The original DataFrame spelling must remain interchangeable with Document");
static_assert(std::is_same<csv::Document, csv::IndexedCSVEditor>::value,
    "IndexedCSVEditor must retain the Document API");

namespace {
    using csv_test::write_fixture;
    using Fields = std::vector<std::string>;
    using Values = std::vector<Fields>;

    Values values(const csv::IndexedCSV::Page& page) {
        Values rows;
        rows.reserve(page.size());
        for (const auto& row : page) rows.push_back(static_cast<Fields>(row));
        return rows;
    }

    Values values(csv::CSVReader& reader, csv::CSVError& error) {
        Values rows;
        csv::CSVRow row;
        while (reader.try_read_row(row, error)) rows.push_back(static_cast<Fields>(row));
        return rows;
    }

    void check_saved_rows(const FileGuard& saved, const csv::CSVFormat& format,
        const Values& expected) {
        csv::CSVError error;
        SECTION("Reopen the output as a mapped file") {
            auto reader = csv::CSVReader::try_open(saved.filename, error, format);
            REQUIRE(reader);
            CHECK(values(*reader, error) == expected);
            REQUIRE_FALSE(error);
        }
        SECTION("Reopen the output as a stream") {
            std::ifstream source(saved.filename, std::ios::binary);
            auto reader = csv::CSVReader::try_open(source, error, format);
            REQUIRE(reader);
            CHECK(values(*reader, error) == expected);
            REQUIRE_FALSE(error);
        }
    }

    std::string saved_bytes(const FileGuard& file) {
        std::ifstream in(file.filename, std::ios::binary);
        REQUIRE(in.good());
        return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    }
}

TEST_CASE("Checked indexed writes preserve existing destinations and reset the index on a new file") {
    FileGuard input("tests/data/indexed-checked-input.csv");
    FileGuard saved("tests/data/indexed-checked-output.csv");
    const std::string original = "a,b\n1,2\n3,4\n";
    write_fixture(input, original);
    csv::CSVFormat format;
    csv::CSVError error;
    REQUIRE(format.header_row(0).try_delimiter(',', error));
    auto file = csv::IndexedCSV::try_open(input.filename, error, format);
    REQUIRE(file);
    REQUIRE_FALSE(error);
    REQUIRE(file->try_advance(1, error) == 1);
    REQUIRE_FALSE(error);
    CHECK_FALSE(file->try_set_cell(1, 0, "outside indexed range", error));
    CHECK(error);
    REQUIRE(file->try_set_cell(0, 0, "updated", error));
    REQUIRE_FALSE(error);
    CHECK_FALSE(file->try_write(input.filename, error));
    REQUIRE(error);
    CHECK(saved_bytes(input) == original);
    auto rebased = file->try_write_and_open(saved.filename, error);
    REQUIRE(rebased);
    REQUIRE_FALSE(error);
    CHECK(rebased->complete());
    CHECK(rebased->row_count() == 2);
    CHECK(rebased->try_changed_columns(0, error).empty());
    CHECK(rebased->try_read_cell(0, 0, error) == "updated");
    CHECK(rebased->try_read_cell(1, 1, error) == "4");
    CHECK_FALSE(error);
}

TEST_CASE("Appending the first data row respects the original header terminator") {
    FileGuard input("tests/data/indexed-header-only.csv");
    FileGuard saved("tests/data/indexed-header-appended.csv");
    const auto ending = GENERATE(as<std::string>{}, "", "\r", "\n", "\r\n");
    write_fixture(input, "id,name" + ending);
    csv::CSVFormat format;
    csv::CSVError error;
    REQUIRE(format.header_row(0).try_delimiter(',', error));
    auto file = csv::IndexedCSV::try_open(input.filename, error, format);
    REQUIRE(file);
    file->try_advance(16, error);
    REQUIRE_FALSE(error);
    REQUIRE(file->complete());
    REQUIRE(file->try_insert_row(0, {"1", "sample"}, error));
    REQUIRE(file->try_write(saved.filename, error));
    CHECK(saved_bytes(saved) == "id,name" + (ending.empty() ? "\n" : ending) + "1,sample" + ending);
}

TEST_CASE("Moving an EOF record with an unclosed quote preserves the following records") {
    FileGuard input("tests/data/indexed-unclosed-eof.csv");
    FileGuard saved("tests/data/indexed-unclosed-reordered.csv");
    write_fixture(input, "first,1\nsecond,2\nthird,\"last");
    csv::CSVFormat format;
    csv::CSVError error;
    REQUIRE(format.no_header().try_delimiter(',', error));
    auto file = csv::IndexedCSV::try_open(input.filename, error, format);
    REQUIRE(file);
    REQUIRE(file->try_advance(4, error) == 3);
    REQUIRE_FALSE(error);
    REQUIRE(file->try_move_row(2, 0, error));
    const auto rebased = file->try_write_and_open(saved.filename, error);
    REQUIRE(rebased);
    REQUIRE_FALSE(error);
    const Values expected{{"third", "last"}, {"first", "1"}, {"second", "2"}};
    CHECK(values(rebased->try_read_rows(0, expected.size(), error)) == expected);
    REQUIRE_FALSE(error);

    check_saved_rows(saved, format, expected);
}

TEST_CASE("Indexed CSVRows retain names, ragged widths, and storage across edits and cache eviction") {
    FileGuard input("tests/data/indexed-row-handles.csv");
    write_fixture(input, "Name,Note\r\nfirst,\"two\r\nlines\"\r\nshort\r\nlast,plain,extra\r\n");
    csv::CSVFormat format;
    csv::CSVError error;
    format.header_row(0).column_names_policy(csv::ColumnNamePolicy::CASE_INSENSITIVE);
    REQUIRE(format.try_delimiter(',', error));
    auto file = csv::IndexedCSV::try_open(input.filename, error, format);
    REQUIRE(file);
    REQUIRE(file->try_advance(1, error) == 1);
    REQUIRE_FALSE(error);
    const auto initial = file->try_read_rows(0, 1, error);
    REQUIRE_FALSE(error);
    REQUIRE(initial.size() == 1);
    const auto first = initial.front();
    CHECK(first.raw_length() == sizeof("first,\"two\r\nlines\"") - 1);
    CHECK(first.byte_offset() == 11);
    CHECK(first.try_field("note", error).get_sv() == "two\r\nlines");
    REQUIRE_FALSE(error);

    REQUIRE(file->try_advance(3, error) == 2);
    REQUIRE_FALSE(error);
    const auto last = file->try_read_row(2, error);
    REQUIRE_FALSE(error);
    CHECK(last.size() == 3);
    CHECK(last.try_field("NAME", error).get_sv() == "last");
    REQUIRE_FALSE(error);

    // Revert just one override to its decoded multiline value.
    REQUIRE(file->try_set_cell(0, 1, "updated", error));
    REQUIRE(file->try_set_cell(0, 0, "renamed", error));
    CHECK(file->try_changed_columns(0, error) == std::vector<size_t>{0, 1});
    REQUIRE(file->try_set_cell(0, 1, "two\r\nlines", error));
    CHECK(file->try_changed_columns(0, error) == std::vector<size_t>{0});
    CHECK(static_cast<Fields>(file->try_read_row(0, error)) == Fields{"renamed", "two\r\nlines"});
    REQUIRE_FALSE(error);

    REQUIRE(file->try_set_cell(1, 2, "surplus", error));
    CHECK(file->try_field_count(1, error) == 3);
    CHECK(file->try_read_cell(1, 1, error).empty());
    CHECK(file->try_read_cell(1, 2, error) == "surplus");
    const auto edited = file->try_read_row(1, error);
    REQUIRE_FALSE(error);
    const auto original = file->try_read_original_row(1, error);
    REQUIRE_FALSE(error);
    CHECK(edited.size() == 3);
    CHECK(original.size() == 1);
    CHECK(original.raw_length() == sizeof("short") - 1);
    CHECK(edited.raw_length() == 0);
    CHECK(edited.byte_offset() == original.byte_offset());

    REQUIRE(file->try_set_cell(1, 2, "newer", error));
    REQUIRE(file->try_insert_row(0, {"inserted", "typed"}, error));
    const auto inserted = file->try_read_row(0, error);
    REQUIRE_FALSE(error);
    CHECK(file->try_read_original_row(0, error).empty());
    const auto original_page = file->try_read_original_rows(0, 4, error);
    REQUIRE_FALSE(error);
    REQUIRE(original_page.size() == 4);
    CHECK(original_page[0].empty());
    CHECK(original_page[0].get_col_names() == std::vector<std::string>{"Name", "Note"});
    CHECK(original_page[2].raw_length() == sizeof("short") - 1);
    CHECK(inserted.raw_length() == 0);
    CHECK(inserted.byte_offset() == 0);
    file.reset();

    CHECK(first.try_field("NOTE", error).get_sv() == "two\r\nlines");
    CHECK(last.try_field("nAmE", error).get_sv() == "last");
    CHECK(edited.try_field(2, error).get_sv() == "surplus");
    CHECK(edited.try_field("name", error).get_sv() == "short");
    CHECK(inserted.try_field("note", error).get_sv() == "typed");
    REQUIRE_FALSE(error);
}

#if CSV_EXCEPTIONS_ENABLED
TEST_CASE("A BOM-like field moved to byte zero survives saving and reopening") {
    FileGuard input("tests/data/indexed-bom-field.csv");
    FileGuard saved("tests/data/indexed-bom-moved.csv");
    const std::string value = "\xEF\xBB\xBFsecond";
    write_fixture(input, "first\n" + value + "\n");
    csv::CSVFormat format;
    format.no_header().delimiter(',');
    csv::IndexedCSV file(input.filename, format);
    file.advance(3);
    file.move_row(1, 0);
    const auto rebased = file.write_and_open(saved.filename);
    CHECK(rebased->read_cell(0, 0) == value);
    csv::IndexedCSV reopened(saved.filename, format);
    reopened.advance(3);
    REQUIRE_FALSE(reopened.has_bom());
    CHECK(reopened.read_cell(0, 0) == value);
    CHECK(reopened.read_cell(1, 0) == "first");
}

TEST_CASE("Reverting an indexed edit restores a clean raw record") {
    FileGuard input("tests/data/indexed-revert.csv");
    FileGuard saved("tests/data/indexed-reverted.csv");
    const std::string bytes = "id,note\r\n\"001\",\"original\"\r\n";
    write_fixture(input, bytes);
    csv::CSVFormat format;
    format.header_row(0).delimiter(',');
    csv::IndexedCSV file(input.filename, format);
    file.advance(1);
    file.set_cell(0, 1, "original");
    CHECK(file.changed_columns(0).empty());
    file.set_cell(0, 1, "changed");
    file.set_cell(0, 1, "original");
    CHECK(file.changed_columns(0).empty());
    file.write(saved.filename);
    CHECK(saved_bytes(saved) == bytes);
}

TEST_CASE("Indexed pages and sparse edits preserve row identity across late wide records") {
    FileGuard input("tests/data/indexed-order-input.csv");
    FileGuard saved("tests/data/indexed-order-output.csv");
    write_fixture(input, "Column 3,Notes\r\nfirst,\"two\r\nlines\"\r\nshort\r\nlast,plain,surplus\r\n");
    csv::CSVFormat format;
    format.header_row(0).delimiter(',').variable_columns(csv::VariableColumnPolicy::KEEP);
    csv::IndexedCSV file(input.filename, format);
    file.advance(1);
    REQUIRE_FALSE(file.complete());
    REQUIRE(file.row_count() == 1);
    CHECK(file.read_cell(0, 1) == "two\r\nlines");
    file.set_cell(0, 1, "updated,\nmultiline");
    while (!file.complete()) file.advance(1);
    CHECK(file.column_names() == std::vector<std::string>{"Column 3", "Notes"});
    CHECK(file.column_count() == 3);
    CHECK(file.field_count(1) == 1);
    file.move_row(0, 2);
    file.insert_row(1, {"inserted", "extra"});
    file.erase_row(0);
    file.write(saved.filename);

    csv::CSVReader reader(saved.filename, format);
    REQUIRE(reader.get_col_names() == std::vector<std::string>{"Column 3", "Notes"});
    std::vector<std::vector<std::string>> rows;
    for (auto& row : reader) rows.emplace_back(static_cast<std::vector<std::string>>(row));
    CHECK(rows == std::vector<std::vector<std::string>>{
        {"inserted", "extra"}, {"last", "plain", "surplus"}, {"first", "updated,\nmultiline"}});
}

TEST_CASE("Indexed save preserves unchanged bytes on both sides of a sparse edit") {
    FileGuard input("tests/data/indexed-raw-input.csv");
    FileGuard saved("tests/data/indexed-raw-output.csv");
    const std::string prefix = "\xef\xbb\xbf\"A\";B\r\n\"left\";001\r\n";
    const std::string suffix = "\"right\";\"two\r\nlines\"";
    write_fixture(input, prefix + "middle;before\r\n" + suffix);
    csv::CSVFormat format;
    format.header_row(0).delimiter(';');
    csv::IndexedCSV file(input.filename, format);
    file.advance(2);
    file.set_cell(1, 1, "a;longer value");
    file.write(saved.filename);
    const auto output = saved_bytes(saved);
    REQUIRE(output.size() >= prefix.size() + suffix.size());
    CHECK(output.substr(0, prefix.size()) == prefix);
    CHECK(output.substr(output.size() - suffix.size()) == suffix);
    csv::CSVReader reader(saved.filename, format);
    csv::CSVRow row;
    REQUIRE(reader.read_row(row));
    REQUIRE(reader.read_row(row));
    CHECK(row[1].get<std::string>() == "a;longer value");
}
#endif

TEST_CASE("Relocating a partial index preserves edits, order, and paging across source windows") {
    FileGuard input("tests/data/indexed-large.csv");
    FileGuard relocated("tests/data/indexed-large-relocated.csv");
    FileGuard saved("tests/data/indexed-large-saved.csv");
    const size_t count = 500001;
    {
        std::ofstream out(input.filename, std::ios::binary);
        out << "id,note,value\n";
        for (size_t i = 0; i < count; ++i)
            out << i << ",record-number-" << i << ',' << i + 101 << '\n';
        out.close();
        REQUIRE(out.good());
    }
    csv::CSVError error;
    csv::CSVFormat format;
    format.header_row(0).threading(false).speculative_parallel_threads(1);
    REQUIRE(format.try_delimiter(',', error));
    REQUIRE(format.try_chunk_size(10000000, error));
    auto file = csv::IndexedCSV::try_open(input.filename, error, format);
    REQUIRE(file);
    REQUIRE(file->try_advance(64, error) == 64);
    REQUIRE_FALSE(error);
    REQUIRE_FALSE(file->complete());

    REQUIRE(file->try_set_cell(36, 2, "early value edit", error));
    REQUIRE(file->try_set_cell(36, 1, "early note edit", error));
    CHECK(file->try_changed_columns(36, error) == std::vector<size_t>{1, 2});
    REQUIRE(file->try_set_cell(36, 2, "137", error));
    CHECK(file->try_changed_columns(36, error) == std::vector<size_t>{1});
    REQUIRE(file->try_swap_rows(0, 36, error));
    REQUIRE(file->try_insert_row(64, {"inserted", "pending", "600000"}, error));
    REQUIRE(file->try_set_cell(64, 1, "edited insertion", error));

    // Force future scans and random reads to use the relocated pathname.
    REQUIRE(std::rename(input.filename.c_str(), relocated.filename.c_str()) == 0);
    REQUIRE_FALSE(std::ifstream(input.filename, std::ios::binary).is_open());
    SECTION("Losing the source during indexing preserves the completed prefix") {
        const auto before = file->row_count();
        const auto added = file->try_advance(count, error);
        REQUIRE(error.code == csv::CSVErrorCode::ReadFailed);
        CHECK(file->row_count() == before + added);
        CHECK(file->row_count() < count);
        file->rebind_source(relocated.filename);
        CHECK_FALSE(file->try_write(saved.filename, error));
        CHECK(error.code == csv::CSVErrorCode::ReadFailed);
    }
    SECTION("Rebind before reading the next source window") {
        file->rebind_source(relocated.filename);
        CHECK(file->row_count() == 65);
        const auto rebased = file->try_write_and_open(saved.filename, error);
        REQUIRE(rebased);
        REQUIRE_FALSE(error);
        REQUIRE(file->complete());
        REQUIRE(file->row_count() == count + 1);
        CHECK(rebased->complete());
        CHECK(rebased->row_count() == count + 1);
        CHECK(file->try_read_rows(count + 1, 2, error).empty());
        CHECK_FALSE(error);
        CHECK(file->try_read_rows(count + 2, 2, error).empty());
        CHECK(error.code == csv::CSVErrorCode::IndexOutOfBounds);
        CHECK(file->try_changed_columns(0, error) == std::vector<size_t>{1});
        CHECK(file->try_read_cell(0, 1, error) == "early note edit");
        CHECK(file->try_read_cell(36, 0, error) == "0");
        CHECK(file->try_is_inserted(64, error));
        CHECK(values(file->try_read_rows(63, 3, error)) == Values{
            {"63", "record-number-63", "164"},
            {"inserted", "edited insertion", "600000"},
            {"64", "record-number-64", "165"}});
        REQUIRE_FALSE(error);

        CHECK(values(rebased->try_read_rows(64, 2, error)) == Values{
            {"inserted", "edited insertion", "600000"},
            {"64", "record-number-64", "165"}});
        REQUIRE_FALSE(error);
        CHECK(values(rebased->try_read_rows(count, 2, error)) == Values{
            {"500000", "record-number-500000", "500101"}});
        CHECK_FALSE(error);
    }
}

TEST_CASE("A relocated blank LF record survives a lone CR separator") {
    FileGuard input("tests/data/indexed-blank-lf-input.csv");
    FileGuard saved("tests/data/indexed-blank-lf-saved.csv");
    write_fixture(input, "id\nfirst\rsecond\n\nlast\n");
    csv::CSVFormat format;
    csv::CSVError error;
    format.header_row(0).variable_columns(csv::VariableColumnPolicy::KEEP);
    REQUIRE(format.try_delimiter(',', error));
    const auto file = csv::IndexedCSV::try_open(input.filename, error, format);
    REQUIRE(file);
    REQUIRE(file->try_advance(5, error) == 4);
    REQUIRE_FALSE(error);
    REQUIRE(file->try_move_row(2, 1, error));

    const auto rebased = file->try_write_and_open(saved.filename, error);
    REQUIRE(rebased);
    REQUIRE_FALSE(error);
    CHECK(rebased->complete());
    CHECK(rebased->row_count() == 4);
    CHECK(saved_bytes(saved) == "id\nfirst\r\n\nsecond\nlast\n");
    const Values expected{{"first"}, {}, {"second"}, {"last"}};
    const auto page = rebased->try_read_rows(0, expected.size(), error);
    REQUIRE_FALSE(error);
    REQUIRE(values(page) == expected);
    CHECK(page[1].byte_offset() == 10);

    check_saved_rows(saved, format, expected);
}

TEST_CASE("Indexed saves reject fields the resolved dialect cannot represent") {
    FileGuard input("tests/data/indexed-unrepresentable-input.csv");
    FileGuard failed_write("tests/data/indexed-unrepresentable-write.csv");
    FileGuard failed_rebase("tests/data/indexed-unrepresentable-rebase.csv");
    FileGuard saved("tests/data/indexed-unrepresentable-recovery.csv");
    const std::string original = "id,note\n1,plain\n2,other\n";
    write_fixture(input, original);
    csv::CSVError error;
    csv::CSVFormat format;
    REQUIRE(format.header_row(0).try_delimiter(',', error));
    std::string unrepresentable;
    SECTION("Configured trim characters at the field boundary") {
        REQUIRE(format.try_trim({' '}, error));
        unrepresentable = GENERATE(" padded", "padded ");
    }
    SECTION("A delimiter in a field with quoting disabled") {
        format.quote(false);
        unrepresentable = "comma,inside";
    }

    auto file = csv::IndexedCSV::try_open(input.filename, error, format);
    REQUIRE(file);
    REQUIRE(file->try_advance(1, error) == 1);
    REQUIRE_FALSE(error);
    REQUIRE(file->try_set_cell(0, 1, unrepresentable, error));
    CHECK_FALSE(file->try_write(failed_write.filename, error));
    REQUIRE(error.code == csv::CSVErrorCode::InvalidFormat);
    CHECK_FALSE(file->try_write_and_open(failed_rebase.filename, error));
    CHECK(error.code == csv::CSVErrorCode::InvalidFormat);
    CHECK(saved_bytes(input) == original);
    CHECK(file->try_read_cell(0, 1, error) == unrepresentable);
    REQUIRE_FALSE(error);

    REQUIRE(file->try_set_cell(0, 1, "recovered", error));
    const auto recovered = file->try_write_and_open(saved.filename, error);
    REQUIRE(recovered);
    REQUIRE_FALSE(error);
    CHECK(saved_bytes(saved) == "id,note\n1,recovered\n2,other\n");
    CHECK(values(recovered->try_read_rows(0, 2, error)) == Values{
        {"1", "recovered"}, {"2", "other"}});
    CHECK_FALSE(error);
}

TEST_CASE("Appending to a headerless file uses its original record separator") {
    FileGuard input("tests/data/indexed-headerless-append-source.csv");
    FileGuard saved("tests/data/indexed-headerless-append-saved.csv");
    const std::string separator = GENERATE(as<std::string>{}, "\r", "\r\n");
    write_fixture(input, "old|literal\"quote" + separator + "tail|untouched");
    csv::CSVFormat format;
    csv::CSVError error;
    format.no_header().quote(false);
    REQUIRE(format.try_delimiter('|', error));
    auto file = csv::IndexedCSV::try_open(input.filename, error, format);
    REQUIRE(file);
    REQUIRE(file->try_advance(3, error) == 2);
    REQUIRE_FALSE(error);
    CHECK(file->newline() == separator);
    CHECK(file->quote() == '\0');
    REQUIRE(file->try_insert_row(2, {"new", "literal\"quote"}, error));
    REQUIRE(file->try_write(saved.filename, error));
    CHECK(saved_bytes(saved) == "old|literal\"quote" + separator +
        "tail|untouched" + separator + "new|literal\"quote");
    check_saved_rows(saved, format, {{"old", "literal\"quote"}, {"tail", "untouched"},
        {"new", "literal\"quote"}});
}

TEST_CASE("Deleting the last row and rebasing preserves the header and resets the width") {
    FileGuard input("tests/data/indexed-clear-input.csv");
    FileGuard cleared("tests/data/indexed-clear-header.csv");
    FileGuard saved("tests/data/indexed-clear-repopulated.csv");
    const std::string header = "\xef\xbb\xbf" "id;note\r";
    write_fixture(input, header + "11;original;extra\r");
    csv::CSVFormat format;
    csv::CSVError error;
    format.header_row(0).variable_columns(csv::VariableColumnPolicy::KEEP);
    REQUIRE(format.try_delimiter(';', error));
    auto file = csv::IndexedCSV::try_open(input.filename, error, format);
    REQUIRE(file);
    REQUIRE(file->try_advance(2, error) == 1);
    REQUIRE(file->try_erase_row(0, error));
    CHECK(file->column_count() == 3);
    auto empty = file->try_write_and_open(cleared.filename, error);
    REQUIRE(empty);
    CHECK(saved_bytes(cleared) == header);
    CHECK(empty->row_count() == 0);
    CHECK(empty->column_count() == 2);
    CHECK(empty->newline() == "\r");
    REQUIRE(empty->try_insert_row(0, {"22", "new"}, error));
    REQUIRE(empty->try_write(saved.filename, error));
    CHECK(saved_bytes(saved) == header + "22;new\r");
    check_saved_rows(saved, format, {{"22", "new"}});
}

TEST_CASE("An empty headerless file can be saved and then populated") {
    FileGuard input("tests/data/indexed-empty-source.csv");
    FileGuard empty("tests/data/indexed-empty-saved.csv");
    FileGuard populated("tests/data/indexed-empty-populated.csv");
    write_fixture(input, "");
    csv::CSVFormat format;
    csv::CSVError error;
    REQUIRE(format.no_header().try_delimiter(',', error));
    auto file = csv::IndexedCSV::try_open(input.filename, error, format);
    REQUIRE(file);
    auto rebased = file->try_write_and_open(empty.filename, error);
    REQUIRE(rebased);
    REQUIRE_FALSE(error);
    CHECK(rebased->complete());
    CHECK(rebased->row_count() == 0);
    CHECK(saved_bytes(empty).empty());
    REQUIRE(rebased->try_insert_row(0, {"first", "value"}, error));
    REQUIRE(rebased->try_write(populated.filename, error));
    check_saved_rows(populated, format, {{"first", "value"}});
}

TEST_CASE("An indexed editor distinguishes missing input from an unsupported encoding") {
    FileGuard input("tests/data/indexed-open-errors.csv");
    csv::CSVError error;
    CHECK_FALSE(csv::IndexedCSV::try_open(input.filename, error));
    CHECK(error.code == csv::CSVErrorCode::OpenFailed);
#if CSV_EXCEPTIONS_ENABLED
    REQUIRE_THROWS_WITH(csv::IndexedCSV{input.filename}, std::string(error.context));
#endif

    write_fixture(input, std::string("\xff\xfe", 2) + "a");
    CHECK_FALSE(csv::IndexedCSV::try_open(input.filename, error));
    CHECK(error.code == csv::CSVErrorCode::UnsupportedEncoding);
}

TEST_CASE("A single indexed record uses its separator or defaults to LF at EOF") {
    FileGuard input("tests/data/indexed-single-record.csv");
    const auto ending = GENERATE(as<std::string>{}, "", "\n", "\r", "\r\n");
    const bool header = GENERATE(false, true);
    write_fixture(input, "11,\"left\nright\"" + ending);
    csv::CSVError error;
    csv::CSVFormat format;
    REQUIRE(format.header_row(header ? 0 : -1).try_delimiter(',', error));
    auto file = csv::IndexedCSV::try_open(input.filename, error, format);
    REQUIRE(file);
    REQUIRE(file->try_advance(2, error) == (header ? 0u : 1u));
    REQUIRE_FALSE(error);
    CHECK(file->complete());
    CHECK(file->newline() == (ending.empty() ? "\n" : ending));
    if (header) CHECK(file->column_names() == Fields{"11", "left\nright"});
    else CHECK(file->try_read_cell(0, 1, error) == "left\nright");
    CHECK_FALSE(error);
}

TEST_CASE("An indexed newline read failure preserves progress and prevents a partial save") {
    FileGuard input("tests/data/indexed-newline-source.csv");
    FileGuard relocated("tests/data/indexed-newline-moved.csv");
    FileGuard saved("tests/data/indexed-newline-output.csv");
    csv::CSVError error;
    csv::CSVFormat format;
    format.threading(false).header_row(0);
    REQUIRE(format.try_delimiter(',', error));
    size_t expected_rows = 1;
    SECTION("Only the header was buffered") {
        write_fixture(input, "id,note\r\n");
        expected_rows = 0;
    }
    SECTION("The first row follows a header") {
        write_fixture(input, "id,note\r\n1,first\r\n");
    }
    SECTION("The first row supplies the separator") {
        format.no_header();
        write_fixture(input, "2,second\r\n");
    }

    auto file = csv::IndexedCSV::try_open(input.filename, error, format);
    REQUIRE(file);
    // The preview can supply rows after relocation. Detecting the
    // original separator still needs a separate read from the source.
    REQUIRE(std::rename(input.filename.c_str(), relocated.filename.c_str()) == 0);
    CHECK(file->try_advance(2, error) == expected_rows);
    REQUIRE(error.code == csv::CSVErrorCode::ReadFailed);
    CHECK(file->row_count() == expected_rows);
    CHECK_FALSE(file->complete());

    file->rebind_source(relocated.filename);
    CHECK(file->try_advance(2, error) == 0);
    CHECK(error.code == csv::CSVErrorCode::ReadFailed);
    CHECK_FALSE(file->try_write(saved.filename, error));
    CHECK(error.code == csv::CSVErrorCode::ReadFailed);
    CHECK_FALSE(std::ifstream(saved.filename, std::ios::binary).is_open());
}

TEST_CASE("Stale indexed positions report errors and leave the remaining row intact") {
    FileGuard input("tests/data/indexed-stale-position.csv");
    write_fixture(input, "id,note\n11,left\n22,right\n");
    csv::CSVError error;
    auto file = csv::IndexedCSV::try_open(input.filename, error);
    REQUIRE(file);
    REQUIRE(file->try_advance(3, error) == 2);
    REQUIRE(file->try_erase_row(0, error));
    const size_t stale = 1;
    const auto check_stale = [&] { REQUIRE(error.code == csv::CSVErrorCode::IndexOutOfBounds); };

    // A client can still be displaying the old last row after a deletion.
    CHECK(file->try_read_row(stale, error).empty());
    check_stale();
    CHECK(file->try_read_original_row(stale, error).empty());
    check_stale();
    CHECK(file->try_field_count(stale, error) == 0);
    check_stale();
    CHECK_FALSE(file->try_is_inserted(stale, error));
    check_stale();
    CHECK(file->try_changed_columns(stale, error).empty());
    check_stale();
    CHECK(file->try_read_cell(stale, 0, error).empty());
    check_stale();
    CHECK(file->try_read_cell(0, file->column_count(), error).empty());
    check_stale();
    CHECK_FALSE(file->try_erase_row(stale, error));
    check_stale();
    CHECK_FALSE(file->try_insert_row(stale + 1, {"outside"}, error));
    check_stale();
    CHECK_FALSE(file->try_move_row(0, stale, error));
    check_stale();
    CHECK_FALSE(file->try_move_row(stale, 0, error));
    check_stale();
    CHECK_FALSE(file->try_swap_rows(0, stale, error));
    check_stale();
    CHECK_FALSE(file->try_swap_rows(stale, 0, error));
    check_stale();
    CHECK_FALSE(file->try_set_cell(0, (std::numeric_limits<size_t>::max)(), "outside", error));
    CHECK(error.code == csv::CSVErrorCode::SizeLimitExceeded);
#if CSV_EXCEPTIONS_ENABLED
    REQUIRE_THROWS_AS(file->set_cell(0, (std::numeric_limits<size_t>::max)(), "outside"), std::length_error);
#endif
    REQUIRE(file->try_move_row(0, 0, error));
    REQUIRE(file->try_swap_rows(0, 0, error));
    CHECK(file->column_count() == 2);
    CHECK(values(file->try_read_rows(0, 2, error)) == Values{{"22", "right"}});
    CHECK_FALSE(error);
}

TEST_CASE("An in-progress index can transfer ownership between page requests") {
    FileGuard input("tests/data/indexed-page-handoff.csv");
    std::string source = "day,note\n";
    for (size_t day = 1; day <= 730; ++day)
        source += std::to_string(day) + ",entry " + std::to_string(day) + "\n";
    write_fixture(input, source);
    csv::CSVError error;
    auto initial = csv::IndexedCSV::try_open(input.filename, error);
    REQUIRE(initial);
    REQUIRE(initial->try_advance(365, error) == 365);
    REQUIRE_FALSE(error);
    csv::IndexedCSV next(std::move(*initial));
    initial.reset();
    REQUIRE(next.try_advance(365, error) == 365);
    REQUIRE_FALSE(error);
    CHECK(values(next.try_read_rows(364, 2, error)) ==
        Values{{"365", "entry 365"}, {"366", "entry 366"}});
    CHECK_FALSE(error);
    CHECK(next.try_read_cell(729, 0, error) == "730");
    CHECK_FALSE(error);
}

TEST_CASE("An uncached indexed page rejects inconsistent source bytes and can retry") {
    FileGuard input("tests/data/indexed-reload.csv");
    const std::string header = "id,note\n";
    const std::string original = header + "11,left\n22,right\r\n";
    write_fixture(input, original);
    csv::CSVError error;
    auto file = csv::IndexedCSV::try_open(input.filename, error);
    REQUIRE(file);
    // A full index scan skips the startup cache. The next read must
    // reopen the source and check the page against the stored boundaries.
    REQUIRE(file->try_advance((std::numeric_limits<size_t>::max)(), error) == 2);
    REQUIRE_FALSE(error);
    REQUIRE(file->complete());
    const auto replacement = GENERATE(as<std::string>{},
        "11,left\n22",             // Truncated source
        "11,left-22,right\r\n",    // Two records became one
        "11,le,t\n22,right\r\n",   // Extra field with unchanged byte length
        "11,le\nft22,right\r\n",   // Shorter first record
        "11,left\r\n22,right\n");  // Only the second offset changed
    CAPTURE(replacement);
    write_fixture(input, header + replacement);
    CHECK(file->try_read_rows(0, 2, error).empty());
    CHECK(error.code == csv::CSVErrorCode::ReadFailed);
    CHECK(file->row_count() == 2);

    write_fixture(input, original);
    CHECK(values(file->try_read_rows(0, 2, error)) == Values{{"11", "left"}, {"22", "right"}});
    CHECK_FALSE(error);
}

TEST_CASE("A rebased editor can recover when its saved file is relocated") {
    FileGuard input("tests/data/indexed-recover-source.csv");
    FileGuard saved("tests/data/indexed-recover-saved.csv");
    FileGuard relocated("tests/data/indexed-recover-relocated.csv");
    FileGuard published("tests/data/indexed-recover-published.csv");
    write_fixture(input, "id,note\n11,first\n22,second\n");
    csv::CSVError error;
    auto file = csv::IndexedCSV::try_open(input.filename, error);
    REQUIRE(file);
    auto output = file->try_write_and_open(saved.filename, error);
    REQUIRE(output);

    // Install the rebased editor while a view still owns a row from the old source.
    const auto retained = file->try_read_row(0, error);
    REQUIRE_FALSE(error);
    *file = std::move(*output);
    // A publishing application moves the saved file before rebinding its editor.
    REQUIRE(std::rename(saved.filename.c_str(), relocated.filename.c_str()) == 0);
    REQUIRE(file->try_insert_row(0, {"added", "available offline"}, error));
    CHECK(file->try_read_rows(0, 2, error).empty());
    CHECK(error.code == csv::CSVErrorCode::ReadFailed);
    CHECK(file->try_read_cell(1, 1, error).empty());
    CHECK(error.code == csv::CSVErrorCode::ReadFailed);
    CHECK_FALSE(file->try_set_cell(1, 1, "uncommitted", error));
    CHECK(error.code == csv::CSVErrorCode::ReadFailed);
    CHECK_FALSE(file->try_write(published.filename, error));
    CHECK(error.code == csv::CSVErrorCode::ReadFailed);

    file->rebind_source(relocated.filename);
    REQUIRE(file->try_write(published.filename, error));
    CHECK_FALSE(error);
    CHECK(saved_bytes(published) == "id,note\nadded,available offline\n11,first\n22,second\n");
    CHECK(static_cast<Fields>(retained) == Fields{"11", "first"});
}

#if defined(__linux__)
TEST_CASE("An indexed source must be seekable even when it opens successfully") {
    FileGuard pipe("tests/data/indexed-nonseekable.csv");
    REQUIRE(mkfifo(pipe.filename.c_str(), 0600) == 0);
    // On Linux a read/write opener keeps the FIFO open without waiting
    // for a peer. The editor can open the path but cannot seek to EOF.
    std::fstream peer(pipe.filename, std::ios::in | std::ios::out);
    REQUIRE(peer.is_open());
    csv::CSVError error;
    CHECK_FALSE(csv::IndexedCSV::try_open(pipe.filename, error));
    CHECK(error.code == csv::CSVErrorCode::OpenFailed);
    CHECK(std::string(error.context).find(pipe.filename) != std::string::npos);
}

namespace {
    template<typename Save>
    void with_limited_output(const Save& save) {
        // Restore the process limit and signal disposition before Catch
        // reports the result or gcov writes coverage data.
        struct rlimit previous;
        REQUIRE(getrlimit(RLIMIT_FSIZE, &previous) == 0);
        struct sigaction ignore = {};
        ignore.sa_handler = SIG_IGN;
        sigemptyset(&ignore.sa_mask);
        struct sigaction previous_signal;
        REQUIRE(sigaction(SIGXFSZ, &ignore, &previous_signal) == 0);
        struct Restore {
            struct rlimit size;
            struct sigaction signal;
            ~Restore() {
                setrlimit(RLIMIT_FSIZE, &size);
                sigaction(SIGXFSZ, &signal, nullptr);
            }
        } restore{previous, previous_signal};
        struct rlimit limited = previous;
        limited.rlim_cur = 32;
        if (setrlimit(RLIMIT_FSIZE, &limited) != 0) FAIL("Could not limit output size");
        save();
    }
}

TEST_CASE("A failed destination write preserves the editor and permits saving elsewhere") {
    FileGuard input("tests/data/indexed-file-limit-input.csv");
    FileGuard partial("tests/data/indexed-file-limit-partial.csv");
    FileGuard retry("tests/data/indexed-file-limit-retry.csv");
    std::string original_field = "original";
    std::string edit;
    SECTION("Small buffered edit") { edit.assign(128, 'x'); }
    SECTION("Large edited record") { edit.assign(128 * 1024, 'x'); }
    SECTION("Unchanged source range") { original_field.assign(128 * 1024, 'y'); }
    const std::string original = "id,note\n1," + original_field + "\n";
    write_fixture(input, original);
    csv::CSVError error;
    csv::CSVFormat format;
    format.threading(false);
    auto file = csv::IndexedCSV::try_open(input.filename, error, std::move(format));
    REQUIRE(file);
    REQUIRE(file->try_advance(2, error) == 1);
    if (!edit.empty()) REQUIRE(file->try_set_cell(0, 1, edit, error));

    std::unique_ptr<csv::IndexedCSV> result;
    with_limited_output([&] { result = file->try_write_and_open(partial.filename, error); });
    REQUIRE_FALSE(result);
    REQUIRE(error.code == csv::CSVErrorCode::WriteFailed);
    CHECK(saved_bytes(input) == original);
    REQUIRE(file->try_write(retry.filename, error));
    CHECK(saved_bytes(retry) == (edit.empty() ? original : "id,note\n1," + edit + "\n"));
}

TEST_CASE("A full destination cannot publish a partially projected document") {
    FileGuard input("tests/data/document-limit.csv");
    FileGuard partial("tests/data/document-limit-partial.csv");
    FileGuard retry("tests/data/document-limit-retry.csv");
    write_fixture(input, "id,name\n1,Ada\n");
    csv::CSVError error;
    auto doc = csv::Document::try_create(input.filename, error);
    REQUIRE(doc);
    std::string label = "note";
    std::string value = "ok";
    SECTION("Buffered output fails on close") { value.assign(128, 'x'); }
    SECTION("A large column label fails during header output") { label.assign(128 * 1024, 'y'); }
    SECTION("A large default fails during row output") { value.assign(128 * 1024, 'z'); }
    REQUIRE(doc->try_append_column(label, value, error));
    std::unique_ptr<csv::Document> result;
    with_limited_output([&] { result = doc->try_write_and_open(partial.filename, error); });
    CHECK_FALSE(result);
    REQUIRE(error.code == csv::CSVErrorCode::WriteFailed);
    CHECK(saved_bytes(input) == "id,name\n1,Ada\n");
    REQUIRE(doc->try_write(retry.filename, error));
    CHECK(saved_bytes(retry) == "id,name," + label + "\n1,Ada," + value + "\n");
}
#endif

TEST_CASE("Indexed pages retain rows across the record and byte cache limits") {
    FileGuard input("tests/data/indexed-page-limits.csv");
    const bool wide = GENERATE(false, true);
    const std::string first = wide ? std::string(1024 * 1024, 'x') : "first";
    std::string bytes = "id,note\n0," + first + "\n";
    for (int i = 1; i <= 500; ++i) bytes += std::to_string(i) + ",item\n";
    write_fixture(input, bytes);
    csv::CSVError error;
    auto file = csv::IndexedCSV::try_open(input.filename, error);
    REQUIRE(file);
    REQUIRE(file->try_advance(0, error) == 0);
    CHECK(file->row_count() == 0);
    const size_t prefix = wide ? 2 : 500;
    REQUIRE(file->try_advance(prefix, error) == prefix);
    REQUIRE(file->try_advance(500, error) == 501 - prefix);
    REQUIRE_FALSE(error);
    const auto page = file->try_read_rows(0, 501, error);
    REQUIRE(page.size() == 501);
    CHECK(page.front().try_field(1, error).get_sv() == first);
    CHECK(page.back().try_field(0, error).get_sv() == "500");
    CHECK_FALSE(error);
}

TEST_CASE("An interrupted source copy cannot publish a partial index") {
    FileGuard input("tests/data/indexed-copy-input.csv");
    FileGuard partial("tests/data/indexed-copy-partial.csv");
    FileGuard retry("tests/data/indexed-copy-retry.csv");
    std::string original = "id,note\n1,one\n2,two";
    std::string truncated;
    csv::CSVFormat format;
    csv::CSVError error;
    REQUIRE(format.header_row(0).try_delimiter(',', error));
    bool move_last = false;
    SECTION("Reading the last byte of a header-only file") { original = "id,note"; }
    SECTION("Copying the header") { truncated = "id,"; }
    SECTION("Copying a clean run") { truncated = "id,note\n1,one\n"; }
    SECTION("Checking for a BOM when a later row becomes the first") {
        format.no_header();
        move_last = true;
    }
    SECTION("Inspecting the unterminated final record before moving it") {
        truncated = "id,note\n1,one\n";
        move_last = true;
    }
    write_fixture(input, original);
    auto file = csv::IndexedCSV::try_open(input.filename, error, format);
    REQUIRE(file);
    const auto count = file->try_advance(10, error);
    REQUIRE_FALSE(error);
    REQUIRE(file->complete());
    if (move_last) REQUIRE(file->try_move_row(count - 1, 0, error));
    write_fixture(input, truncated);
    CHECK_FALSE(file->try_write_and_open(partial.filename, error));
    CHECK(error.code == csv::CSVErrorCode::ReadFailed);
    CHECK(file->row_count() == count);
    write_fixture(input, original);
    auto restored = file->try_write_and_open(retry.filename, error);
    REQUIRE(restored);
    CHECK(restored->row_count() == count);
    if (move_last) CHECK(restored->try_read_cell(0, 0, error) == "2");
    else CHECK(saved_bytes(retry) == original);
    CHECK_FALSE(error);
}

TEST_CASE("Indexed reads distinguish a full final window from an oversized record") {
    FileGuard input("tests/data/indexed-final-window-input.csv");
    FileGuard saved("tests/data/indexed-final-window-output.csv");
    const size_t window_bytes = 512 * 1024;
    const std::string final_field(window_bytes - std::string("third,").size(), 'x');
    const auto prefix = "id,note\nfirst,short\nsecond,also short\nthird," + final_field;
    const bool oversized = GENERATE(false, true);
    write_fixture(input, oversized ? prefix + "\nfourth,unreachable\n" : prefix);
    csv::CSVError error;
    csv::CSVFormat format;
    format.header_row(0).threading(false).speculative_parallel_threads(1);
    REQUIRE(format.try_delimiter(',', error));
    REQUIRE(format.try_chunk_size(window_bytes, error));
    auto file = csv::IndexedCSV::try_open(input.filename, error, format);
    REQUIRE(file);

    const auto indexed = file->try_advance(4, error);
    if (!oversized) {
        REQUIRE_FALSE(error);
        CHECK(indexed == 3);
        CHECK(file->complete());
        CHECK(file->row_count() == 3);
        CHECK(file->try_read_cell(2, 0, error) == "third");
        CHECK(file->try_read_cell(2, 1, error) == final_field);
        CHECK_FALSE(error);
    } else {
        CHECK(indexed == 2);
        REQUIRE(error.code == csv::CSVErrorCode::RowTooLarge);
        CHECK(file->row_count() == 2);
        CHECK_FALSE(file->complete());
        CHECK(values(file->try_read_rows(0, 4, error)) == Values{
            {"first", "short"}, {"second", "also short"}});
        REQUIRE_FALSE(error);
        CHECK(file->try_advance(1, error) == 0);
        CHECK(error.code == csv::CSVErrorCode::RowTooLarge);
        CHECK_FALSE(file->try_write(saved.filename, error));
        CHECK(error.code == csv::CSVErrorCode::RowTooLarge);
        CHECK_FALSE(file->try_write_and_open(saved.filename, error));
        CHECK(error.code == csv::CSVErrorCode::RowTooLarge);
        CHECK_FALSE(file->try_write_and_open(saved.filename, error,
            [](csv::SaveStage, size_t, size_t) {}));
        CHECK(error.code == csv::CSVErrorCode::RowTooLarge);
        CHECK_FALSE(std::ifstream(saved.filename, std::ios::binary).is_open());
    }
}

TEST_CASE("Indexed saves keep custom dialect and record boundaries through rebasing") {
    FileGuard input("tests/data/indexed-custom-input.csv");
    FileGuard saved("tests/data/indexed-custom-first-save.csv");
    FileGuard resaved("tests/data/indexed-custom-second-save.csv");
    const std::string prefix = "\xef\xbb\xbf" "Report;2026\n'Name'\n";
    write_fixture(input, prefix + "left\rright\n'comma;literal';tail\nfinal");
    csv::CSVFormat format;
    csv::CSVError error;
    format.header_row(1).variable_columns(csv::VariableColumnPolicy::KEEP);
    REQUIRE(format.try_delimiter(';', error));
    REQUIRE(format.try_quote('\'', error));
    const auto file = csv::IndexedCSV::try_open(input.filename, error, format);
    REQUIRE(file);
    REQUIRE(file->try_advance(5, error) == 4);
    REQUIRE_FALSE(error);
    REQUIRE(file->try_insert_row(1, {}, error));
    REQUIRE(file->try_move_row(4, 2, error));
    REQUIRE(file->try_set_cell(3, 0, "", error));

    const auto rebased = file->try_write_and_open(saved.filename, error);
    REQUIRE(rebased);
    REQUIRE_FALSE(error);
    CHECK(rebased->has_bom());
    CHECK(rebased->column_names() == Fields{"Name"});
    CHECK(rebased->delimiter() == ';');
    CHECK(rebased->quote() == '\'');
    CHECK(rebased->newline() == "\n");
    CHECK(saved_bytes(saved) == prefix + "left\r\n\nfinal\n''\n'comma;literal';tail");
    const Values expected{{"left"}, {}, {"final"}, {""}, {"comma;literal", "tail"}};
    CHECK(values(rebased->try_read_rows(0, expected.size(), error)) == expected);
    REQUIRE_FALSE(error);

    REQUIRE(rebased->try_set_cell(2, 0, "O'Brien;note", error));
    REQUIRE(rebased->try_write(resaved.filename, error));
    CHECK(saved_bytes(resaved) ==
        prefix + "left\r\n\n'O''Brien;note'\n''\n'comma;literal';tail");
    auto edited = expected;
    edited[2][0] = "O'Brien;note";
    check_saved_rows(resaved, format, edited);
}

#if CSV_EXCEPTIONS_ENABLED
TEST_CASE("Throwing indexed reads preview current and original rows after reordering") {
    FileGuard input("tests/data/indexed-throwing-preview.csv");
    write_fixture(input, "id,note\n1,first\n2,before\n3,third\n4,last\n");
    csv::CSVFormat format;
    format.header_row(0).delimiter(',');
    csv::IndexedCSV file(input.filename, format);
    REQUIRE(file.advance(5) == 4);

    file.move_row(1, 3);
    file.set_cell(3, 1, "edited");
    const auto moved_original = file.read_original_row(3);
    const auto moved_current = file.read_row(3);
    CHECK(static_cast<Fields>(moved_original) == Fields{"2", "before"});
    CHECK(static_cast<Fields>(moved_current) == Fields{"2", "edited"});
    CHECK(moved_current.byte_offset() == moved_original.byte_offset());

    // Undo the move, keeping the cell edit on the same record.
    file.move_row(3, 1);
    file.insert_row(1, {"5", "added"});
    file.swap_rows(2, 1);
    CHECK(file.is_inserted(2));
    CHECK(file.field_count(2) == 2);
    CHECK(file.read_original_row(2).empty());
    REQUIRE_THROWS_AS(file.read_original_row(file.row_count()), std::runtime_error);
    CHECK(values(file.read_original_rows(0, 5)) == Values{
        {"1", "first"}, {"2", "before"}, {}, {"3", "third"}, {"4", "last"}});
    CHECK(values(file.read_rows(0, 5)) == Values{
        {"1", "first"}, {"2", "edited"}, {"5", "added"}, {"3", "third"}, {"4", "last"}});
}
#endif

namespace {
    template<typename Frame>
    void exercise_dataframe(Frame& frame) {
        csv::CSVError error;
        auto row = frame.try_at(0, error);
        REQUIRE_FALSE(error);
        auto cell = row.try_field("name", error);
        REQUIRE_FALSE(error);
        REQUIRE(cell.try_assign("alpha", error));
        CHECK(cell.get_sv() == "alpha");
        CHECK(row.try_field("name", error).get_sv() == "alpha");
        REQUIRE(frame.try_insert_column(1, "status", "pending", error));
        REQUIRE(frame.try_insert_row(1, {"Bob", "active", "2"}, error));
        CHECK(frame.try_n_rows(error) == 3);
        CHECK_FALSE(error);
        CHECK(frame.try_at(2, error).try_field(1, error).get_sv() == "pending");
        REQUIRE_FALSE(error);
        std::ostringstream out;
        auto writer = csv::make_csv_writer(out);
        REQUIRE(writer.try_write_frame(frame, error));
        REQUIRE(writer.try_flush(error));
        CHECK(out.str() == "name,status,id\nalpha,pending,1\nBob,active,2\nSue,pending,3\n");
        const Frame& read_only = frame;
        auto borrowed = read_only.try_at(1, error).try_field(0, error);
        REQUIRE_FALSE(error);
        CHECK_FALSE(borrowed.try_assign("no change", error));
        CHECK(error.code == csv::CSVErrorCode::ReadOnlyProxy);
    }
}

TEST_CASE("Eager and indexed frames share checked positional operations and CSVWriter") {
    FileGuard input("tests/data/frame-conformance.csv");
    write_fixture(input, "name,id\nAnn,1\nSue,3\n");
    csv::CSVError error;
    SECTION("Memory") {
        auto frame = csv::DataFrame<>::try_create(input.filename, error);
        REQUIRE(frame);
        exercise_dataframe(*frame);
    }
    SECTION("File") {
        auto frame = csv::Document::try_create(input.filename, error);
        REQUIRE(frame);
        exercise_dataframe(*frame);
    }
}

TEST_CASE("Indexed frame reads only requested rows and retains evicted fields independently") {
    FileGuard input("tests/data/frame-pages.csv");
    {
        std::ofstream out(input.filename, std::ios::binary);
        out << "id,label\n";
        for (size_t i = 0; i < 500000; ++i)
            out << i << ",distinct value " << i << '\n';
        REQUIRE(out.good());
    }
    csv::CSVError error;
    auto frame = csv::Document::try_create(input.filename, error);
    REQUIRE(frame);
    CHECK(frame->available_rows() == 0);
    CHECK_FALSE(frame->try_empty(error));
    CHECK(frame->available_rows() == 1);
    auto row = frame->try_at(12, error);
    auto cell = frame->try_at(42, error).try_field("label", error);
    REQUIRE_FALSE(error);
    CHECK(frame->available_rows() == 43);
    REQUIRE(frame->try_read_rows(5000, 10, error).size() == 10);
    CHECK(frame->available_rows() == 5010);
    CHECK_FALSE(frame->complete());
    CHECK(frame->try_n_rows(error) == 500000);
    CHECK(frame->complete());
    REQUIRE(frame->try_read_rows(499999, 10, error).size() == 1);
    CHECK(cell.get_sv() == "distinct value 42");
    CHECK(row.try_field(1, error).get_sv() == "distinct value 12");
    REQUIRE(cell.try_assign("late edit", error));
    CHECK(frame->try_at(42, error).try_field(1, error).get_sv() == "late edit");
    CHECK_FALSE(error);
    CHECK_FALSE(frame->try_at(500000, error).is_valid());
    CHECK(error.code == csv::CSVErrorCode::IndexOutOfBounds);
}

TEST_CASE("Document progress observes long clean runs without changing the saved bytes") {
    FileGuard input("tests/data/progress-source.csv");
    FileGuard saved("tests/data/progress-output.csv");
    std::string bytes = "id,note\r\n";
    for (size_t i = 0; i < 500000; ++i)
        bytes += std::to_string(i) + ",\"two\nlines and a comma,\"\r\n";
    bytes += "500000,last";
    write_fixture(input, bytes);
    csv::CSVError error;
    auto frame = csv::Document::try_create(input.filename, error);
    REQUIRE(frame);
    CHECK(frame->source_bytes() == bytes.size());
    CHECK(frame->indexed_bytes() == 0);
    REQUIRE(frame->try_advance(1, error) == 1);
    CHECK(frame->indexed_bytes() == bytes.find("\r\n1,"));
    CHECK(frame->available_rows() == 1);
    using Stage = csv::SaveStage;
    size_t indexed = 0, written = 0;
    bool partial_scan = false, partial_write = false;
    auto result = frame->try_write_and_open(saved.filename, error, [&](Stage stage, size_t done, size_t total) {
        REQUIRE(done <= total);
        if (stage == Stage::Indexing) {
            CHECK(written == 0);
            CHECK(total == bytes.size());
            CHECK(done >= indexed);
            partial_scan |= indexed > 0 && done < total;
            indexed = done;
        } else {
            CHECK(stage == Stage::Writing);
            CHECK(indexed == bytes.size());
            CHECK(total == 500001);
            CHECK(done >= written);
            partial_write |= done > 0 && done < total;
            written = done;
        }
    });
    REQUIRE(result);
    CHECK(partial_scan);
    CHECK(partial_write);
    CHECK(written == 500001);
    CHECK(result->indexed_bytes() == bytes.size());
    CHECK(saved_bytes(saved) == bytes);
}

TEST_CASE("Save progress includes a sparse edit between clean runs") {
    FileGuard input("tests/data/indexed-progress-sparse.csv");
    FileGuard saved("tests/data/indexed-progress-sparse-out.csv");
    std::string bytes = "id,note\n";
    for (size_t i = 0; i < 4098; ++i) bytes += std::to_string(i) + ",original\n";
    write_fixture(input, bytes);
    csv::CSVError error;
    auto file = csv::IndexedCSV::try_open(input.filename, error);
    REQUIRE(file);
    REQUIRE(file->try_advance(4098, error) == 4098);
    REQUIRE(file->try_set_cell(4096, 1, "edited", error));
    std::vector<size_t> positions;
    auto saved_file = file->try_write_and_open(saved.filename, error,
        [&](csv::SaveStage stage, size_t done, size_t) {
            if (stage == csv::SaveStage::Writing) positions.push_back(done);
        });
    REQUIRE(saved_file);
    REQUIRE(positions.size() >= 3);
    CHECK(positions.front() == 0);
    CHECK(positions.back() == 4098);
    CHECK(std::is_sorted(positions.begin(), positions.end()));
    bytes.replace(bytes.find("4096,original"), sizeof("4096,original") - 1, "4096,edited");
    CHECK(saved_bytes(saved) == bytes);
    CHECK(saved_file->try_read_cell(4097, 0, error) == "4097");
    CHECK_FALSE(error);
}

TEST_CASE("A failed projected save preserves the layout and permits a corrected export") {
    FileGuard input("tests/data/projected-unrepresentable.csv");
    FileGuard failed("tests/data/projected-rejected.csv");
    FileGuard saved("tests/data/projected-retry.csv");
    write_fixture(input, "id,name\n1,Ada\n");
    csv::CSVError error;
    csv::CSVFormat format;
    format.header_row(0).quote(false);
    auto doc = csv::Document::try_create(input.filename, error, format);
    REQUIRE(doc);
    const bool header = GENERATE(false, true);
    REQUIRE(doc->try_append_column(header ? "a,b" : "note", header ? "ok" : "a,b", error));
    CHECK_FALSE(doc->try_write_and_open(failed.filename, error));
    CHECK(error.code == csv::CSVErrorCode::InvalidFormat);
    CHECK(doc->n_cols() == 3);
    if (header) REQUIRE(doc->try_rename_column(2, "note", error));
    else REQUIRE(doc->try_set_cell(0, 2, "ok", error));
    REQUIRE(doc->try_write(saved.filename, error));
    CHECK(saved_bytes(saved) == "id,name,note\n1,Ada,ok\n");
}

TEST_CASE("A projected save aborts when the source vanishes after indexing") {
    FileGuard input("tests/data/projected-offline.csv");
    FileGuard moved("tests/data/projected-relocated.csv");
    FileGuard partial("tests/data/projected-incomplete.csv");
    FileGuard saved("tests/data/projected-complete.csv");
    write_fixture(input, "id,name\n1,Ada\n");
    csv::CSVError error;
    auto doc = csv::Document::try_create(input.filename, error);
    REQUIRE(doc);
    REQUIRE(doc->try_append_column("status", "ok", error));
    REQUIRE(std::rename(input.filename.c_str(), moved.filename.c_str()) == 0);
    CHECK_FALSE(doc->try_write(partial.filename, error));
    CHECK(error.code == csv::CSVErrorCode::ReadFailed);
    doc->rebind_source(moved.filename);
    REQUIRE(doc->try_write(saved.filename, error));
    CHECK(saved_bytes(saved) == "id,name,status\n1,Ada,ok\n");
}

TEST_CASE("Indexed frame saves projected columns and ragged rows without materializing defaults") {
    FileGuard input("tests/data/frame-source.csv");
    FileGuard saved("tests/data/frame-output.csv");
    write_fixture(input, "\xEF\xBB\xBFname;id\r\nAnn;001\r\nSue\r\nEve;003;extra");
    csv::CSVFormat format;
    csv::CSVError error;
    REQUIRE(format.header_row(0).try_delimiter(';', error));
    auto frame = csv::Document::try_create(input.filename, error, format);
    REQUIRE(frame);
    CHECK(frame->try_advance(1, error) == 1);
    CHECK(frame->n_cols() == 2);
    REQUIRE(frame->try_insert_column(1, "state", "A;B", error));
    CHECK(frame->complete());
    CHECK(frame->n_cols() == 4);
    REQUIRE(frame->try_rename_column(3, "note", error));
    REQUIRE(frame->try_set_cell(1, 1, "quoted \"text\"", error));
    REQUIRE(frame->try_insert_row(1, {"New", "manually set", "002", ""}, error));
    REQUIRE(frame->try_move_row(1, 3, error));
    REQUIRE(frame->try_swap_rows(2, 3, error));
    REQUIRE(frame->try_erase_row(2, error));
    REQUIRE(frame->try_insert_column(0, "drop", "x", error));
    REQUIRE(frame->try_erase_column(0, error));
    const Values expected{{"Ann", "A;B", "001"}, {"Sue", "quoted \"text\""}, {"Eve", "A;B", "003", "extra"}};
    CHECK(values(frame->try_read_rows(0, 10, error)) == expected);
    std::vector<csv::SaveStage> stages;
    size_t reindexed = 0;
    auto rebased = frame->try_write_and_open(saved.filename, error,
        [&](csv::SaveStage phase, size_t done, size_t total) {
            if (stages.empty() || stages.back() != phase) stages.push_back(phase);
            CHECK(done <= total);
            if (phase == csv::SaveStage::Writing) CHECK(total == expected.size());
            if (phase == csv::SaveStage::Reindexing) reindexed = done;
        });
    REQUIRE(rebased);
    const std::vector<csv::SaveStage> expected_stages{csv::SaveStage::Writing, csv::SaveStage::Reindexing};
    CHECK(stages == expected_stages);
    CHECK(reindexed == saved_bytes(saved).size());
    CHECK(rebased->complete());
    CHECK(values(rebased->try_read_rows(0, 10, error)) == expected);
    CHECK(saved_bytes(saved) == "\xEF\xBB\xBFname;state;id;note\r\nAnn;\"A;B\";001\r\nSue;\"quoted \"\"text\"\"\"\r\nEve;\"A;B\";003;extra");
    CHECK_FALSE(frame->try_write(saved.filename, error));
    CHECK(error.code == csv::CSVErrorCode::OpenFailed);
    format.variable_columns(csv::VariableColumnPolicy::KEEP);
    check_saved_rows(saved, format, expected);
}

#if CSV_EXCEPTIONS_ENABLED
TEST_CASE("Shared DataFrame operators keep indexing incremental and preserve clean source bytes") {
    FileGuard input("tests/data/frame-sparse.csv");
    FileGuard saved("tests/data/frame-sparse-output.csv");
    write_fixture(input, "id,name\n01,\"Ann\"\n02,Bob\n03,Cam");
    csv::Document frame(input.filename);
    CHECK_FALSE(frame.empty());
    frame[1]["name"] = "B, B";
    CHECK_FALSE(frame.complete());
    CHECK(frame.available_rows() == 2);
    CHECK(frame.n_rows() == 3);
    CHECK(frame.complete());
    frame.write(saved.filename);
    CHECK(saved_bytes(saved) == "id,name\n01,\"Ann\"\n02,\"B, B\"\n03,Cam");
    // [Document Example]
    csv::Document document(input.filename);
    document[1]["name"] = "updated";
    document.insert_column(1, "status", "pending");
    document.insert_row(0, {"00", "active", "added"});
    // [Document Example]
    CHECK(document[2]["name"].get_sv() == "updated");
    CHECK(document[0][1].get_sv() == "active");
    CHECK(document.at(1)["status"].get_sv() == "pending");
    std::ostringstream out;
    auto writer = csv::make_csv_writer(out);
    writer << document;
    writer.flush();
    CHECK(out.str() == "id,status,name\n00,active,added\n01,pending,Ann\n02,pending,updated\n03,pending,Cam\n");
}
#endif

TEST_CASE("Indexed column edits honor the original header boundary") {
    FileGuard input("tests/data/frame-header.csv");
    FileGuard output("tests/data/frame-header-out.csv");
    csv::CSVError error;
    csv::CSVFormat format;
    REQUIRE(format.try_delimiter(',', error));
    SECTION("Generated suffix names leave explicit trailing blanks alone") {
        write_fixture(input, "item,\na,1\nb,2,c\n");
        auto frame = csv::Document::try_create(input.filename, error, format);
        REQUIRE(frame);
        REQUIRE(frame->try_insert_column(0, "status", "pending", error));
        REQUIRE(frame->try_write(output.filename, error));
        CHECK(saved_bytes(output) == "status,item,\npending,a,1\npending,b,2,c\n");
    }
    SECTION("Appending a column discovers all source fields first") {
        write_fixture(input, "item,id\na,1\nb,2,c\n");
        auto frame = csv::Document::try_create(input.filename, error, format);
        REQUIRE(frame);
        REQUIRE(frame->try_append_column("status", "pending", error));
        REQUIRE(frame->try_write(output.filename, error));
        CHECK(saved_bytes(output) == "item,id,,status\na,1,,pending\nb,2,c,pending\n");
    }
    SECTION("A headerless document saves no synthetic names") {
        write_fixture(input, "a,1\nb,2\n");
        auto frame = csv::Document::try_create(input.filename, error, format.no_header());
        REQUIRE(frame);
        REQUIRE(frame->try_insert_column(1, "status", "pending", error));
        auto clean = frame->try_write_and_open(output.filename, error);
        REQUIRE(clean);
        CHECK(clean->available_rows() == 2);
        CHECK(values(clean->try_read_rows(0, 2, error)) == Values{{"a", "pending", "1"}, {"b", "pending", "2"}});
        CHECK_FALSE(error);
        CHECK(saved_bytes(output) == "a,pending,1\nb,pending,2\n");
    }
    SECTION("Widening the first data row cannot turn it into a header on rebase") {
        write_fixture(input, "id,name\n1,A\n2,B,C\n");
        auto frame = csv::Document::try_create(input.filename, error);
        REQUIRE(frame);
        REQUIRE(frame->try_n_rows(error) == 2);
        REQUIRE(frame->try_rename_column(0, "item", error));
        REQUIRE(frame->try_set_cell(0, 2, "D", error));
        auto clean = frame->try_write_and_open(output.filename, error);
        REQUIRE(clean);
        CHECK(saved_bytes(output) == "item,name\n1,A,D\n2,B,C\n");
        CHECK(clean->columns() == Fields{"item", "name", ""});
        CHECK(clean->available_rows() == 2);
        const Values expected{{"1", "A", "D"}, {"2", "B", "C"}};
        CHECK(values(clean->try_read_rows(0, 2, error)) == expected);
        REQUIRE_FALSE(error);
        check_saved_rows(output, format.header_row(0).variable_columns(csv::VariableColumnPolicy::KEEP), expected);
    }
    SECTION("Reject transformations which would silently remove a preamble") {
        write_fixture(input, "metadata\nitem,id\na,1\nb,2\n");
        auto frame = csv::Document::try_create(input.filename, error, format.header_row(1));
        REQUIRE(frame);
        REQUIRE(frame->try_insert_column(1, "status", "pending", error));
        CHECK_FALSE(frame->try_write(output.filename, error));
        CHECK(error.code == csv::CSVErrorCode::UnsupportedOperation);
        CHECK_FALSE(std::ifstream(output.filename).good());
    }
    SECTION("Externally assigned labels are not a physical header") {
        write_fixture(input, "1,Ada\n");
        auto doc = csv::Document::try_create(input.filename, error, format.column_names({"id", "name"}));
        REQUIRE(doc);
        REQUIRE(doc->try_rename_column(1, "label", error));
        CHECK_FALSE(doc->try_write(output.filename, error));
        CHECK(error.code == csv::CSVErrorCode::UnsupportedOperation);
        CHECK_FALSE(std::ifstream(output.filename).good());
    }
    SECTION("A header-only file keeps its modified schema") {
        write_fixture(input, "id,name\r\n");
        auto doc = csv::Document::try_create(input.filename, error, format.header_row(0));
        REQUIRE(doc);
        REQUIRE(doc->try_append_column("status", error));
        auto saved = doc->try_write_and_open(output.filename, error);
        REQUIRE(saved);
        CHECK(saved->columns() == Fields{"id", "name", "status"});
        CHECK(saved->available_rows() == 0);
        CHECK(saved_bytes(output) == "id,name,status\r\n");
    }
}

TEST_CASE("Document export preserves sparse edits and pads short rows across pages") {
    FileGuard input("tests/data/document-export-pages.csv");
    std::string bytes = "id,label\n";
    std::string expected = bytes;
    for (size_t i = 0; i < 1200; ++i) {
        const auto id = std::to_string(i);
        const auto label = "value" + std::to_string(17 * i);
        bytes += id + (i == 500 ? "" : "," + label) + "\n";
        expected += id + "," + (i == 500 ? "" : i == 1001 ? "edited" : label) + "\n";
    }
    write_fixture(input, bytes);
    csv::CSVError error;
    auto doc = csv::Document::try_create(input.filename, error);
    REQUIRE(doc);
    REQUIRE(doc->try_set_cell(1001, 1, "edited", error));
    std::ostringstream out;
    auto writer = csv::make_csv_writer(out);
    REQUIRE(writer.try_write_frame(*doc, error));
    REQUIRE(writer.try_flush(error));
    CHECK(out.str() == expected);
}

TEST_CASE("Projected Document pages retain each original row's byte offset") {
    FileGuard input("tests/data/projected-source-offsets.csv");
    const std::string bytes = "id,name\r\n1,short\r\n2,\"two\nlines\"\r\n";
    write_fixture(input, bytes);
    csv::CSVError error;
    auto doc = csv::Document::try_create(input.filename, error);
    REQUIRE(doc);
    REQUIRE(doc->try_rename_column(1, "label", error));
    REQUIRE(doc->try_swap_rows(0, 1, error));
    REQUIRE(doc->try_insert_row(1, {"3", "new"}, error));
    REQUIRE(doc->try_set_cell(2, 1, "edited", error));

    const auto page = doc->try_read_rows(0, 3, error);
    REQUIRE_FALSE(error);
    REQUIRE(page.size() == 3);
    CHECK(page[0].byte_offset() == bytes.find("2,"));
    CHECK(page[1].byte_offset() == 0);
    CHECK(page[2].byte_offset() == bytes.find("1,"));
    for (const auto& row : page) CHECK(row.raw_length() == 0);
}

TEST_CASE("Document keeps column defaults across sparse edits to inserted rows") {
    FileGuard input("tests/data/frame-defaults.csv");
    FileGuard output("tests/data/frame-defaults-out.csv");
    write_fixture(input, "id,name\n1,A\n");
    csv::CSVError error;
    auto frame = csv::Document::try_create(input.filename, error);
    REQUIRE(frame);
    REQUIRE(frame->try_insert_row(1, {"2", "B"}, error));
    REQUIRE(frame->try_insert_row(2, {"3", "C"}, error));
    REQUIRE(frame->try_append_column("status", "pending", error));
    REQUIRE(frame->try_append_column("city", "Boston", error));
    REQUIRE(frame->try_set_cell(1, 3, "NYC", error));
    REQUIRE(frame->try_set_cell(2, 2, "", error));
    REQUIRE(frame->try_set_cell(2, 3, "LA", error));
    REQUIRE(frame->try_insert_row(3, {"4", "D", "confirmed", "Miami"}, error));
    const Values expected{{"1", "A", "pending", "Boston"}, {"2", "B", "pending", "NYC"},
        {"3", "C", "", "LA"}, {"4", "D", "confirmed", "Miami"}};
    CHECK(values(frame->try_read_rows(0, 4, error)) == expected);
    REQUIRE_FALSE(error);
    std::ostringstream out;
    auto writer = csv::make_csv_writer(out);
    REQUIRE(writer.try_write_frame(*frame, error));
    REQUIRE(writer.try_flush(error));
    CHECK(out.str() == "id,name,status,city\n1,A,pending,Boston\n2,B,pending,NYC\n3,C,,LA\n4,D,confirmed,Miami\n");
    auto saved = frame->try_write_and_open(output.filename, error);
    REQUIRE(saved);
    CHECK(values(saved->try_read_rows(0, 4, error)) == expected);
    REQUIRE_FALSE(error);
    check_saved_rows(output, csv::CSVFormat(), expected);
}

TEST_CASE("Document accepts borrowed column names when a scan discovers wider rows") {
    FileGuard input("tests/data/frame-borrowed-names.csv");
    FileGuard output("tests/data/frame-borrowed-names-out.csv");
    write_fixture(input, output.filename + ",id\nAnn,1\nBob,2,extra\n");
    csv::CSVError error;
    csv::CSVFormat format;
    REQUIRE(format.header_row(0).try_delimiter(',', error));
    auto frame = csv::Document::try_create(input.filename, error, format);
    REQUIRE(frame);
    REQUIRE(frame->n_cols() == 2);
    SECTION("Column defaults survive widening") {
        const bool append = GENERATE(false, true);
        if (append) REQUIRE(frame->try_append_column("copy", frame->columns()[0], error));
        else REQUIRE(frame->try_insert_column(1, "copy", frame->columns()[0], error));
        REQUIRE(frame->n_cols() == 4);
        CHECK(frame->try_at(0, error).try_field("copy", error).get_sv() == output.filename);
        REQUIRE_FALSE(error);
    }
    SECTION("Row insertion validates the original values against the wider schema") {
        CHECK_FALSE(frame->try_insert_row(2, frame->columns(), error));
        CHECK(error.code == csv::CSVErrorCode::InvalidArgument);
        CHECK(frame->available_rows() == 2);
        CHECK(frame->n_cols() == 3);
    }
    SECTION("A save destination can be a borrowed name") {
        REQUIRE(frame->try_write(frame->columns()[0], error));
        CHECK(saved_bytes(output) == saved_bytes(input));
    }
    SECTION("Rebasing a renamed column can use another name as the destination") {
        REQUIRE(frame->try_rename_column(1, "code", error));
        auto saved = frame->try_write_and_open(frame->columns()[0], error);
        REQUIRE(saved);
        CHECK(saved_bytes(output) == output.filename + ",code\nAnn,1\nBob,2,extra\n");
    }
}

TEST_CASE("Document rejects invalid ranges and edits without losing rows or columns") {
    FileGuard input("tests/data/document-rejected-edits.csv");
    write_fixture(input, "id,name\n1,Ada\n2,Bob\n");
    csv::CSVError error;
    auto doc = csv::Document::try_create(input.filename, error);
    REQUIRE(doc);
    const auto limit = (std::numeric_limits<size_t>::max)();
    CHECK(doc->try_read_rows(1, limit, error).empty());
    CHECK(error.code == csv::CSVErrorCode::IndexOutOfBounds);
    CHECK_FALSE(doc->try_at(limit, error).is_valid());
    CHECK(error.code == csv::CSVErrorCode::IndexOutOfBounds);
    CHECK(doc->available_rows() == 0);

    const csv::Document& read_only = *doc;
    auto row = read_only.try_at(0, error);
    REQUIRE_FALSE(error);
    CHECK_FALSE(row.try_erase(error));
    CHECK(error.code == csv::CSVErrorCode::ReadOnlyProxy);
    const auto& view = row;
    CHECK(view.try_field("missing", error).get_sv().empty());
    CHECK(error.code == csv::CSVErrorCode::ColumnNotFound);
    CHECK(view.try_field(2, error).get_sv().empty());
    CHECK(error.code == csv::CSVErrorCode::IndexOutOfBounds);
    CHECK(view.try_field("name", error).get_sv() == "Ada");
    REQUIRE_FALSE(error);

    CHECK_FALSE(doc->try_rename_column(1, "", error));
    CHECK(error.code == csv::CSVErrorCode::InvalidArgument);
    CHECK_FALSE(doc->try_append_column("id", error));
    CHECK(error.code == csv::CSVErrorCode::InvalidArgument);
    CHECK(doc->columns() == Fields{"id", "name"});
    REQUIRE(doc->try_erase_column(1, error));
    CHECK_FALSE(doc->try_erase_column(0, error));
    CHECK(error.code == csv::CSVErrorCode::InvalidArgument);
    CHECK(doc->columns() == Fields{"id"});
    CHECK(values(doc->try_read_rows(0, 2, error)) == Values{{"1"}, {"2"}});
    REQUIRE_FALSE(error);
    REQUIRE(doc->try_at(0, error).try_erase(error));
    CHECK(values(doc->try_read_rows(0, 2, error)) == Values{{"2"}});
    CHECK_FALSE(error);
}

#if CSV_EXCEPTIONS_ENABLED
TEST_CASE("Document keeps cell edits attached to reordered rows through export") {
    FileGuard input("tests/data/document-reorder.csv");
    FileGuard output("tests/data/document-reorder-out.csv");
    write_fixture(input, "id,name,tag\n1,A,x\n2,B,y\n3,C,z\n4,D,w\n");
    csv::Document doc(input.filename);
    REQUIRE(doc.advance(2) == 2);
    doc.set_cell(1, 1, "B, edited");
    doc.move_row(1, 3);
    doc.swap_rows(0, 2);
    doc.erase_row(1);
    REQUIRE(doc[1].erase());
    doc.erase_column(2);
    const auto row = doc.at(1);
    CHECK(row[0].get_sv() == "2");
    CHECK(row["name"].get_sv() == "B, edited");
    const Values expected{{"4", "D"}, {"2", "B, edited"}};
    CHECK(values(doc.read_rows(0, 4)) == expected);
    doc.write(output.filename);
    check_saved_rows(output, csv::CSVFormat(), expected);
}

TEST_CASE("Document keeps newly discovered columns when a save observer throws") {
    FileGuard input("tests/data/frame-observer.csv");
    FileGuard output("tests/data/frame-observer-output.csv");
    write_fixture(input, "id,name\n1,A\n2,B,C\n");
    csv::Document frame(input.filename);
    if (GENERATE(false, true)) frame.rename_column(0, "item");
    REQUIRE(frame.n_cols() == 2);
    const auto interrupt = [](csv::SaveStage stage, size_t done, size_t total) {
        if (stage == csv::SaveStage::Indexing && done == total) throw std::runtime_error("interrupted");
    };
    REQUIRE_THROWS_WITH(frame.write_and_open(output.filename, interrupt), "interrupted");
    CHECK_FALSE(std::ifstream(output.filename).good());
    REQUIRE(frame.n_cols() == 3);
    frame.append_column("status", "current");
    const auto saved = frame.write_and_open(output.filename);
    REQUIRE(saved->n_cols() == 4);
    CHECK((*saved)[1][2].get_sv() == "C");
    CHECK((*saved)[1]["status"].get_sv() == "current");
}
#endif

TEST_CASE("Document distinguishes insertion slots from existing row and column positions") {
    FileGuard input("tests/data/document-edit-bounds.csv");
    write_fixture(input, "id,name\n1,Ada\n2,Bob\n");
    csv::CSVError error;
    auto doc = csv::Document::try_create(input.filename, error);
    REQUIRE(doc);
    REQUIRE(doc->try_set_cell(0, 1, "kept", error));
    const auto missing = doc->try_at(2, error);
    CHECK(error.code == csv::CSVErrorCode::IndexOutOfBounds);
    CHECK(missing.size() == 0);
    CHECK(missing.try_field("name", error).get_sv().empty());
    CHECK(error.code == csv::CSVErrorCode::ColumnNotFound);

    CHECK_FALSE(doc->try_set_cell(2, 0, "bad row", error));
    CHECK(error.code == csv::CSVErrorCode::IndexOutOfBounds);
    CHECK_FALSE(doc->try_set_cell(0, 2, "bad column", error));
    CHECK(error.code == csv::CSVErrorCode::IndexOutOfBounds);
    CHECK_FALSE(doc->try_move_row(0, 2, error));
    CHECK(error.code == csv::CSVErrorCode::IndexOutOfBounds);
    CHECK_FALSE(doc->try_swap_rows(2, 1, error));
    CHECK(error.code == csv::CSVErrorCode::IndexOutOfBounds);
    CHECK_FALSE(doc->try_erase_row(2, error));
    CHECK(error.code == csv::CSVErrorCode::IndexOutOfBounds);
    CHECK_FALSE(doc->try_erase_column(2, error));
    CHECK(error.code == csv::CSVErrorCode::IndexOutOfBounds);
    CHECK_FALSE(doc->try_rename_column(2, "bad", error));
    CHECK(error.code == csv::CSVErrorCode::IndexOutOfBounds);
    CHECK_FALSE(doc->try_insert_column(3, "gap", error));
    CHECK(error.code == csv::CSVErrorCode::IndexOutOfBounds);
    CHECK_FALSE(doc->try_insert_row(3, {"3", "gap"}, error));
    CHECK(error.code == csv::CSVErrorCode::IndexOutOfBounds);

    REQUIRE(doc->try_rename_column(1, "name", error));
    REQUIRE_FALSE(error);
    REQUIRE(doc->try_insert_row(2, {"3", "Cam"}, error));
    REQUIRE(doc->try_insert_column(2, "status", "new", error));
    CHECK(doc->columns() == Fields{"id", "name", "status"});
    CHECK(values(doc->try_read_rows(0, 3, error)) == Values{
        {"1", "kept", "new"}, {"2", "Bob", "new"}, {"3", "Cam", "new"}});
    CHECK_FALSE(error);
}

TEST_CASE("Document rejects structural edits that require indexing past an oversized record") {
    FileGuard input("tests/data/document-incomplete.csv");
    FileGuard output("tests/data/document-incomplete-output.csv");
    const size_t window = 512 * 1024;
    write_fixture(input, "id,name\n1,Ada\n2,Bob\n3," + std::string(window, 'x') + "\n4,Cam\n");
    csv::CSVError error;
    csv::CSVFormat format;
    format.header_row(0).threading(false).speculative_parallel_threads(1);
    REQUIRE(format.try_chunk_size(window, error));
    auto doc = csv::Document::try_create(input.filename, error, format);
    REQUIRE(doc);
    CHECK(doc->try_n_rows(error) == 0);
    REQUIRE(error.code == csv::CSVErrorCode::RowTooLarge);
    CHECK_FALSE(doc->try_insert_row(3, {"5", "Eve"}, error));
    CHECK(error.code == csv::CSVErrorCode::RowTooLarge);
    CHECK_FALSE(doc->try_insert_column(0, "first", error));
    CHECK(error.code == csv::CSVErrorCode::RowTooLarge);
    CHECK_FALSE(doc->try_append_column("last", error));
    CHECK(error.code == csv::CSVErrorCode::RowTooLarge);
    CHECK_FALSE(doc->try_erase_column(0, error));
    CHECK(error.code == csv::CSVErrorCode::RowTooLarge);
    CHECK(doc->try_read_rows(0, 4, error).empty());
    CHECK(error.code == csv::CSVErrorCode::RowTooLarge);
    CHECK_FALSE(doc->try_write(output.filename, error));
    CHECK(error.code == csv::CSVErrorCode::RowTooLarge);
    CHECK_FALSE(doc->try_write_and_open(output.filename, error));
    CHECK(error.code == csv::CSVErrorCode::RowTooLarge);
    CHECK_FALSE(std::ifstream(output.filename).good());
    CHECK_FALSE(doc->complete());
    CHECK(doc->available_rows() == 2);
    CHECK(doc->columns() == Fields{"id", "name"});
    CHECK(values(doc->try_read_rows(0, 2, error)) == Values{{"1", "Ada"}, {"2", "Bob"}});
    CHECK_FALSE(error);
}

TEST_CASE("Document cell assignment reports whether the edit was committed after source relocation") {
    FileGuard input("tests/data/document-cell-source.csv");
    FileGuard moved("tests/data/document-cell-moved.csv");
    const bool missing = GENERATE(false, true);
    write_fixture(input, missing ? "id,name\n1,Ada\n2\n" : "id,name\n1,Ada\n2,Bob\n");
    csv::CSVError error;
    auto doc = csv::Document::try_create(input.filename, error);
    REQUIRE(doc);
    REQUIRE(doc->try_n_rows(error) == 2);
    auto row = doc->try_at(1, error);
    auto cell = row.try_field("name", error);
    REQUIRE_FALSE(error);
    // Editing the first record evicts the second from the page cache.
    REQUIRE(doc->try_set_cell(0, 1, "kept", error));
    REQUIRE(std::rename(input.filename.c_str(), moved.filename.c_str()) == 0);
    if (missing) {
        // No original field needs to be read before extending a short row.
        REQUIRE(cell.try_assign("new", error));
        CHECK_FALSE(error);
        CHECK(cell.get_sv() == "new");
    } else {
        CHECK_FALSE(cell.try_assign("new", error));
        CHECK(error.code == csv::CSVErrorCode::ReadFailed);
        CHECK(cell.get_sv() == "Bob");
    }
    CHECK(row.try_field("name", error).get_sv().empty());
    CHECK(error.code == csv::CSVErrorCode::ReadFailed);
    doc->rebind_source(moved.filename);
    CHECK(row.try_field("name", error).get_sv() == (missing ? "new" : "Bob"));
    REQUIRE_FALSE(error);
    REQUIRE(cell.try_assign("revised", error));
    CHECK(cell.get_sv() == "revised");
    CHECK(values(doc->try_read_rows(0, 2, error)) == Values{{"1", "kept"}, {"2", "revised"}});
    CHECK_FALSE(error);
}
