#pragma once

#include "csv_indexed.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <map>
#include <vector>

namespace csv {
namespace internals {
namespace indexed {
    class WindowStream;

    CSV_INLINE_VARIABLE constexpr size_t page_records = 500;
    CSV_INLINE_VARIABLE constexpr size_t page_bytes = 1024 * 1024;
    CSV_INLINE_VARIABLE constexpr size_t inserted_tag = size_t(1) << (std::numeric_limits<size_t>::digits - 1);

    inline bool bad_position(CSVError& error) {
        return internals::fail_static(error, CSVErrorCode::IndexOutOfBounds,
            "Indexed CSV position exceeds the available rows or columns.");
    }

    inline bool read_failed(CSVError& error) {
        return internals::fail_static(error, CSVErrorCode::ReadFailed,
            "Cannot read the indexed CSV source bytes.");
    }

    inline bool size_limit(CSVError& error) {
        return internals::fail_static(error, CSVErrorCode::SizeLimitExceeded,
            "Indexed CSV exceeds the supported file or row count.");
    }

    struct Record {
        size_t start;
        std::uint32_t length;
        std::uint32_t fields;

        size_t end() const noexcept { return start + length; }
    };

    inline bool fits_record(size_t length, size_t fields) {
        return length <= internals::CSV_CHUNK_INDEX_MAX && fields <= internals::CSV_CHUNK_INDEX_MAX;
    }

    struct Piece {
        size_t first;
        size_t count;
        size_t end;
    };

    // Each piece covers consecutive stable row IDs. Indexing an untouched
    // file extends one piece. Structural edits split at their boundaries.
    class RowOrder {
    public:
        size_t size() const noexcept {
            return pieces_.empty() ? 0 : pieces_.back().end;
        }

        size_t at(size_t position) const {
            const auto it = locate(position);
            return it->first + position - (it->end - it->count);
        }

        Piece range_at(size_t position) const {
            const auto it = locate(position);
            return {it->first + position - (it->end - it->count), it->end - position, it->end};
        }

        void append(size_t id) {
            if (!pieces_.empty() && pieces_.back().first + pieces_.back().count == id) {
                ++pieces_.back().count;
                ++pieces_.back().end;
            } else {
                pieces_.push_back({id, 1, size() + 1});
            }
        }

        void insert(size_t position, size_t id);
        void erase(size_t position);
        void swap(size_t first, size_t second);

        const std::vector<Piece>& pieces() const noexcept { return pieces_; }

    private:
        std::vector<Piece>::const_iterator locate(size_t position) const {
            return std::upper_bound(pieces_.begin(), pieces_.end(), position,
                [](size_t index, const Piece& piece) { return index < piece.end; });
        }

        size_t split(size_t position);
        size_t isolate(size_t position);
        void coalesce();

        std::vector<Piece> pieces_;
    };

    struct Edit {
        RowOverlay cells;
        size_t fields = 0;
    };
}
}

    struct IndexedCSV::State {
        std::string source_path;
        std::unique_ptr<CSVReader> reader;
        internals::indexed::WindowStream* scan_stream = nullptr;
        CSVError scan_error;
        size_t source_size = 0;
        size_t prefix_size = 0;
        CSVFormat format;
        char delimiter = ',';
        char quote = '"';
        bool quoting = true;
        bool bom = false;
        std::string newline = "\n";
        internals::ColNamesPtr names = std::make_shared<internals::ColNames>();
        CSVRow empty_original;
        size_t width = 0;
        std::vector<internals::indexed::Record> records;
        internals::indexed::RowOrder order;
        std::map<size_t, internals::indexed::Edit> edits;
        std::map<size_t, CSVRow> inserted;
        size_t next_inserted = internals::indexed::inserted_tag;
        mutable Page cache;
        mutable size_t cache_first = 0;
        mutable bool scan_cache = true;
        mutable bool scan_cache_used = false;
        size_t cached_source_bytes = 0;

        bool source_read(size_t offset, char* destination, size_t count, CSVError& error) const;
        bool set_newline(CSVError& error);
        bool load_cache(size_t first, size_t requested, CSVError& error) const;
        bool parse_window(size_t start, size_t end, std::vector<CSVRow>& rows,
            bool* open_quote, CSVError& error) const;
        CSVRow original(size_t id, CSVError& error, size_t requested = 1) const;
        CSVRow read(size_t id, CSVError& error, size_t requested = 1) const;
        Page read_page(size_t offset, size_t count, bool original_values, CSVError& error) const;

        size_t base_fields(size_t id) const {
            return id < internals::indexed::inserted_tag ? records[id].fields : inserted.find(id)->second.size();
        }

        size_t fields(size_t id) const {
            const auto edit = edits.find(id);
            return edit == edits.end() ? base_fields(id) : edit->second.fields;
        }

        CSVRow base_row(size_t id, CSVError& error, size_t requested = 1) const {
            return id < internals::indexed::inserted_tag ? original(id, error, requested) : inserted.find(id)->second;
        }

        static csv::string_view field_at(const CSVRow& row, const RowOverlay* cells,
            size_t column, CSVError& error) {
            csv::string_view changed;
            if (cells && cells->try_get_view(column, changed)) return changed;
            return column < row.size() ? row.try_field(column, error).get_sv() : csv::string_view{};
        }

        bool encode(const CSVRow& row, const internals::indexed::Edit* edit, std::string& bytes,
            bool at_file_start, CSVError& error) const;
        bool emit(const std::string& destination, State* rebased, CSVError& error,
            const SaveObserver& progress = {}) const;
    };
}
