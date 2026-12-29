#include <csv_indexed.hpp>
#include <emscripten/bind.h>
#include <algorithm>
#include <cstdint>

namespace {
    using emscripten::val;
    using csv::CSVError;

    // One module per worker. The browser supplies the original file on
    // demand, so the only long-lived data here are the index and edits.
    std::unique_ptr<csv::IndexedCSV> editor;

    val failure(const CSVError& error) {
        return val::global("Error").new_(error.message());
    }

    // A page crosses the bridge once. Decode the length-delimited fields
    // before the row owners go away, including embedded NULs and BOMs.
    struct Page {
        std::vector<uint32_t> spans;

        void append(csv::string_view field) {
            spans.push_back(reinterpret_cast<uintptr_t>(field.data()));
            spans.push_back(field.size());
        }

        val decode(const val& decoder) const {
            return decoder(emscripten::typed_memory_view(spans.size(), spans.data()));
        }
    };

    val open_editor(int delimiter, int header, const val& decoder) {
        CSVError error;
        csv::CSVFormat format;
        format.threading(false);
        if (header >= -1) format.header_row(header);
        if (delimiter) {
            if (!format.try_delimiter(static_cast<char>(delimiter), error)) return failure(error);
        } else if (!format.try_delimiter({',', '\t', ';', '|'}, error)) {
            return failure(error);
        }
        editor = csv::IndexedCSV::try_open("/input/data", error, format);
        if (!editor) return failure(error);
        Page header_page;
        header_page.spans.push_back(editor->column_names().size());
        for (const auto& name : editor->column_names()) header_page.append(name);
        return header_page.decode(decoder);
    }

    val advance(size_t count) {
        CSVError error;
        editor->try_advance(count, error);
        if (error) return failure(error);
        auto progress = val::object();
        progress.set("rows", editor->row_count());
        progress.set("columns", editor->column_count());
        progress.set("bytes", editor->indexed_bytes());
        progress.set("size", editor->source_bytes());
        progress.set("complete", editor->complete());
        progress.set("delimiter", std::string(1, editor->delimiter()));
        return progress;
    }

    val read_rows(size_t offset, size_t count, size_t first, size_t limit, const val& decoder) {
        CSVError error;
        const auto rows = editor->try_read_rows(offset, count, error);
        if (error) return failure(error);
        Page page;
        for (const auto& row : rows) {
            const size_t width = first < row.size() ? std::min(limit, row.size() - first) : 0;
            page.spans.push_back(width);
            for (size_t i = 0; i < width; ++i) {
                const auto field = row.try_field(first + i, error);
                if (error) return failure(error);
                page.append(field.get_sv());
            }
        }
        return page.decode(decoder);
    }

    val set_cell(size_t row, size_t column, std::string value) {
        CSVError error;
        if (!editor->try_set_cell(row, column, std::move(value), error)) return failure(error);
        const auto changes = editor->try_changed_columns(row, error);
        if (error) return failure(error);
        auto edit = val::object();
        edit.set("changed", std::binary_search(changes.begin(), changes.end(), column));
        if (!changes.empty()) {
            const auto source = editor->try_read_original_row(row, error);
            if (error) return failure(error);
            edit.set("width", source.size());
            edit.set("start", source.byte_offset());
            edit.set("end", source.byte_offset() + source.raw_length());
        }
        return edit;
    }

    EMSCRIPTEN_BINDINGS(quail_viewer) {
        emscripten::function("openEditor", &open_editor);
        emscripten::function("advance", &advance);
        emscripten::function("readRows", &read_rows);
        emscripten::function("setCell", &set_cell);
    }
}
