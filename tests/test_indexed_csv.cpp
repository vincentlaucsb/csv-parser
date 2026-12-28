#include <catch2/catch_all.hpp>
#include "csv_indexed.hpp"
#include "shared/file_guard.hpp"

#include <cstdio>
#include <fstream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#if defined(__linux__)
#include <signal.h>
#include <sys/resource.h>
#include <sys/stat.h>
#endif

namespace {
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

    void write_fixture(const FileGuard& file, const std::string& bytes) {
        std::ofstream out(file.filename, std::ios::binary);
        out << bytes;
        out.close();
        REQUIRE(out.good());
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

TEST_CASE("Appending data to an unterminated header creates a record boundary") {
    FileGuard input("tests/data/indexed-header-only.csv");
    FileGuard saved("tests/data/indexed-header-appended.csv");
    write_fixture(input, "id,name");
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
    CHECK(saved_bytes(saved) == "id,name\n1,sample");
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

    REQUIRE(file->try_set_cell(1, 2, "surplus", error));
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
        unrepresentable = " padded";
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
    bool limit_applied = false;
    {
        // Limit only this test process during the synchronous save. Restore its
        // signal disposition and limit before Catch reports or gcov writes data.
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
        limit_applied = setrlimit(RLIMIT_FSIZE, &limited) == 0;
        if (limit_applied) result = file->try_write_and_open(partial.filename, error);
    }
    REQUIRE(limit_applied);
    REQUIRE_FALSE(result);
    REQUIRE(error.code == csv::CSVErrorCode::WriteFailed);
    CHECK(saved_bytes(input) == original);
    REQUIRE(file->try_write(retry.filename, error));
    CHECK(saved_bytes(retry) == (edit.empty() ? original : "id,note\n1," + edit + "\n"));
}
#endif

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
