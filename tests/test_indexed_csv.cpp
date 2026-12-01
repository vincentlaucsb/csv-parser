#include <catch2/catch_all.hpp>
#include "csv_indexed.hpp"
#include "shared/file_guard.hpp"

#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {
    using Fields = std::vector<std::string>;
    using Values = std::vector<Fields>;

    Values values(const csv::IndexedCSV::Page& page) {
        Values rows;
        rows.reserve(page.size());
        for (const auto& row : page) rows.push_back(static_cast<Fields>(row));
        return rows;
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

    const auto check_saved = [&](csv::CSVReader& reader) {
        Values rows;
        csv::CSVRow row;
        while (reader.try_read_row(row, error)) rows.push_back(static_cast<Fields>(row));
        REQUIRE_FALSE(error);
        CHECK(rows == expected);
    };
    SECTION("Reopen the output as a mapped file") {
        auto reader = csv::CSVReader::try_open(saved.filename, error, format);
        REQUIRE(reader);
        check_saved(*reader);
    }
    SECTION("Reopen the output as a stream") {
        std::ifstream source(saved.filename, std::ios::binary);
        auto reader = csv::CSVReader::try_open(source, error, format);
        REQUIRE(reader);
        check_saved(*reader);
    }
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
    CHECK(first.raw_str() == "first,\"two\r\nlines\"");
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
    CHECK(original.raw_str() == "short");
    CHECK(edited.raw_str().empty());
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
    CHECK(original_page[2].raw_str() == "short");
    CHECK(inserted.raw_str().empty());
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

TEST_CASE("Incremental indexed paging reaches records beyond the first parser chunk") {
    FileGuard input("tests/data/indexed-large.csv");
    const size_t count = 500001;
    {
        std::ofstream out(input.filename, std::ios::binary);
        out << "id,note,value\n";
        for (size_t i = 0; i < count; ++i)
            out << i << ",record-number-" << i << ',' << i + 101 << '\n';
        out.close();
        REQUIRE(out.good());
    }
    csv::CSVFormat format;
    format.header_row(0).delimiter(',');
    csv::IndexedCSV file(input.filename, format);
    file.advance(64);
    REQUIRE(file.row_count() == 64);
    REQUIRE_FALSE(file.complete());
    file.set_cell(36, 1, "early edit");
    file.swap_rows(0, 36);
    while (!file.complete()) file.advance(4096);
    CHECK(file.row_count() == count);
    CHECK(file.read_cell(0, 1) == "early edit");
    CHECK(file.read_cell(36, 0) == "0");
    CHECK(values(file.read_rows(count - 1, 2)) == Values{
        {"500000", "record-number-500000", "500101"}});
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
