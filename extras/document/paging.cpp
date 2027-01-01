#include "state.hpp"
#include "io.hpp"

#include <internal/data_frame/row_storage.hpp>
#include <internal/parser/core.hpp>
#include <utility>

namespace csv {
    namespace indexed = internals::indexed;

    bool IndexedCSV::State::source_read(size_t offset, char* destination, size_t count, CSVError& error) const {
        if (count == 0) return true;
        auto source = indexed::open_source(source_path);
        return (source && indexed::seek(source.get(), offset) &&
            std::fread(destination, 1, count, source.get()) == count) || indexed::read_failed(error);
    }

    bool IndexedCSV::State::load_cache(size_t first, size_t requested, CSVError& error) const {
        const size_t start = records[first].start;
        size_t last = first;
        const size_t limit = first + (std::min)(requested, indexed::page_records);
        while (last + 1 < records.size() && last + 1 < limit &&
            records[last + 1].end() - start <= indexed::page_bytes) {
            ++last;
        }
        const size_t end = last + 1 < records.size() ? records[last + 1].start :
            records[last].end() + (std::min)(source_size - records[last].end(), size_t(2));
        std::vector<CSVRow> rows;
        if (!parse_window(start, end, rows, nullptr, error)) return false;
        const size_t count = last - first + 1;
        if (rows.size() < count) return indexed::read_failed(error);
        for (size_t i = 0; i < count; ++i) {
            const auto& row = rows[i];
            const auto& expected = records[first + i];
            if (row.byte_offset() != expected.start || row.size() != expected.fields ||
                row.raw_length() != expected.length) return indexed::read_failed(error);
        }
        rows.resize(count);
        cache = std::move(rows);
        cache_first = first;
        scan_cache = false;
        return true;
    }

    bool IndexedCSV::State::parse_window(size_t start, size_t end, std::vector<CSVRow>& rows,
        bool* open_quote, CSVError& error) const {
        auto bytes = std::make_shared<std::string>(end - start, '\0');
        if (!source_read(start, &(*bytes)[0], bytes->size(), error)) return false;
        const auto trim = format.get_trim_chars();
        const auto flags = quoting ? internals::make_parse_flags(delimiter, quote)
                                   : internals::make_parse_flags(delimiter);
        internals::CSVParserCore<Page> core(
            flags, internals::make_ws_flags(trim.data(), trim.size()), names);
        const auto result = core.parse_chunk(csv::string_view(*bytes), bytes, rows,
            internals::ParserChunkOptions({}, start));
        if (open_quote) *open_quote = result.ending_state.quote_escape && !result.ending_state.pending_quote;
        if (end == source_size) core.end_feed();
        return true;
    }

    CSVRow IndexedCSV::State::original(size_t id, CSVError& error, size_t requested) const {
        if (id >= indexed::inserted_tag) return empty_original;
        if (id < cache_first || id - cache_first >= cache.size()) {
            // Sequential single-row reads, including CSVWriter exports,
            // can reuse a bounded page of already indexed records.
            if (requested == 1 && !cache.empty() && id == cache_first + cache.size()) {
                requested = indexed::page_records;
            }
            if (!load_cache(id, requested, error)) return {};
        }
        if (scan_cache) scan_cache_used = true;
        return cache[id - cache_first];
    }

    CSVRow IndexedCSV::State::read(size_t id, CSVError& error, size_t requested) const {
        auto row = base_row(id, error, requested);
        if (error) return {};
        const auto edit = edits.find(id);
        if (edit == edits.end()) return row;
        internals::data_frame::RowStorageBuilder builder(names);
        builder.begin_row(edit->second.fields);
        size_t bytes = 0;
        for (size_t column = 0; column < edit->second.fields; ++column) {
            const auto value = field_at(row, &edit->second.cells, column, error);
            if (value.size() > internals::CSV_CHUNK_INDEX_MAX - bytes) {
                indexed::size_limit(error);
                return {};
            }
            builder.append_field(value);
            bytes += value.size();
        }
        return builder.finish_row(error, row.byte_offset());
    }

    IndexedCSV::Page IndexedCSV::State::read_page(size_t offset, size_t count, bool original_values, CSVError& error) const {
        error.clear();
        if (offset > order.size()) {
            indexed::bad_position(error);
            return {};
        }
        count = (std::min)(count, order.size() - offset);
        Page rows;
        rows.reserve(count);
        const size_t end = offset + count;
        while (offset < end) {
            const auto piece = order.range_at(offset);
            const auto length = (std::min)(piece.count, end - offset);
            for (size_t i = 0; i < length; ++i) {
                const size_t id = piece.first + i;
                rows.push_back(original_values ? original(id, error, length - i)
                                               : read(id, error, length - i));
                if (error) return {};
            }
            offset += length;
        }
        return rows;
    }

    CSVRow IndexedCSV::try_read_row(size_t row, CSVError& error) const {
        error.clear();
        if (row >= row_count()) {
            indexed::bad_position(error);
            return {};
        }
        return state_->read(state_->order.at(row), error);
    }

    IndexedCSV::Page IndexedCSV::try_read_rows(size_t offset, size_t count, CSVError& error) const {
        return state_->read_page(offset, count, false, error);
    }

    IndexedCSV::Page IndexedCSV::try_read_original_rows(size_t offset, size_t count, CSVError& error) const {
        return state_->read_page(offset, count, true, error);
    }

    CSVRow IndexedCSV::try_read_original_row(size_t row, CSVError& error) const {
        error.clear();
        if (row >= row_count()) {
            indexed::bad_position(error);
            return {};
        }
        return state_->original(state_->order.at(row), error);
    }

    std::string IndexedCSV::try_read_cell(size_t row, size_t column, CSVError& error) const {
        error.clear();
        if (row >= row_count() || column >= column_count()) {
            indexed::bad_position(error);
            return {};
        }
        const auto id = state_->order.at(row);
        const auto edit = state_->edits.find(id);
        std::string value;
        if (edit != state_->edits.end() && edit->second.cells.try_get_copy(column, value)) return value;
        if (column >= state_->base_fields(id)) return {};
        const auto base = state_->base_row(id, error);
        if (error) return {};
        return std::string(base.try_field(column, error).get_sv());
    }

#if CSV_EXCEPTIONS_ENABLED
    CSVRow IndexedCSV::read_row(size_t row) const {
        return internals::checked_call([&](CSVError& error) { return try_read_row(row, error); });
    }

    IndexedCSV::Page IndexedCSV::read_rows(size_t offset, size_t count) const {
        return internals::checked_call([&](CSVError& error) { return try_read_rows(offset, count, error); });
    }

    CSVRow IndexedCSV::read_original_row(size_t row) const {
        return internals::checked_call([&](CSVError& error) { return try_read_original_row(row, error); });
    }

    IndexedCSV::Page IndexedCSV::read_original_rows(size_t offset, size_t count) const {
        return internals::checked_call([&](CSVError& error) {
            return try_read_original_rows(offset, count, error);
        });
    }

    std::string IndexedCSV::read_cell(size_t row, size_t column) const {
        return internals::checked_call([&](CSVError& error) { return try_read_cell(row, column, error); });
    }
#endif
}
