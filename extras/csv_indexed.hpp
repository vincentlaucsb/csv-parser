#pragma once

#include <csv.hpp>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace csv {
    namespace internals { namespace indexed { class IndexedStorage; } }

    /** Indexing and reindexing count bytes. Writing counts logical data rows.
     * Observers run inline on the saving thread and must not reenter the editor.
     * Stage completion does not imply successful publication.
     */
    enum class SaveStage { Indexing, Writing, Reindexing };
    using SaveObserver = std::function<void(SaveStage, size_t completed, size_t total)>;

    /** An incrementally indexed editor for a seekable CSV file.
     *
     * The source bytes must remain unchanged for the lifetime of the editor.
     * Operations are serialized by the caller. Row positions are zero-based
     * in the current order; column positions are physical and zero-based.
     */
    class IndexedCSV {
    public:
        using Page = std::vector<CSVRow>;

        static std::unique_ptr<IndexedCSV> try_open(
            const std::string& path, CSVError& error, CSVFormat format = CSVFormat());
        ~IndexedCSV();
        IndexedCSV(IndexedCSV&&) noexcept;
        IndexedCSV& operator=(IndexedCSV&&) noexcept;

        /** Index up to max_records additional data records. The first page
         * is cached from the sequential reader. On failure, report progress
         * already made and set error. */
        size_t try_advance(size_t max_records, CSVError& error);
        bool complete() const noexcept;
        /** Original byte offset through the last indexed record, or source_bytes()
         * at EOF. Neither query advances the scan or counts pending edits.
         */
        size_t indexed_bytes() const noexcept;
        size_t source_bytes() const noexcept;
        /** Current indexed and inserted rows, excluding deletions. Final at EOF. */
        size_t row_count() const noexcept;
        /** Original names including blanks and duplicates; no synthesized names. */
        const std::vector<std::string>& column_names() const noexcept;
        /** Widest observed row or header, including newly populated fields. */
        size_t column_count() const noexcept;
        char delimiter() const noexcept;
        /** Resolved quote character, or NUL if quoting is disabled. */
        char quote() const noexcept;
        bool has_bom() const noexcept;
        /** Preferred separator for new record boundaries. Defaults to LF. */
        const std::string& newline() const noexcept;

        size_t try_field_count(size_t row, CSVError& error) const;
        bool try_is_inserted(size_t row, CSVError& error) const;
        /** The returned row owns its backing storage. Clean rows report the original
         * source offset and length. Edited snapshots keep the offset and report
         * zero length. Inserted rows report zero for both. */
        CSVRow try_read_row(size_t row, CSVError& error) const;
        /** Read at most count currently indexed rows; offset may equal row_count(). */
        Page try_read_rows(size_t offset, size_t count, CSVError& error) const;
        /** Returns an empty row for an inserted record. */
        CSVRow try_read_original_row(size_t row, CSVError& error) const;
        /** Read original rows in the current order. Inserted rows occupy
         * their usual slots and are returned as empty rows. */
        Page try_read_original_rows(size_t offset, size_t count, CSVError& error) const;
        std::vector<size_t> try_changed_columns(size_t row, CSVError& error) const;
        /** Returns an empty string for a missing cell within column_count(). */
        std::string try_read_cell(size_t row, size_t column, CSVError& error) const;
        /** For a short row, extends its physical field count through column. */
        bool try_set_cell(size_t row, size_t column, std::string value, CSVError& error);
        /** Inserts before slot, or at the end of the indexed prefix. */
        bool try_insert_row(size_t slot, const std::vector<std::string>& values, CSVError& error);
        bool try_erase_row(size_t row, CSVError& error);
        /** Move the row at from to its final position to. */
        bool try_move_row(size_t from, size_t to, CSVError& error);
        bool try_swap_rows(size_t first, size_t second, CSVError& error);

        /** Finish indexing and write to a newly created path. The destination
         * must not exist. The caller owns any incomplete output on failure. */
        bool try_write(const std::string& destination, CSVError& error);
        /** Write and return an independently opened editor rebased onto the
         * output offsets, with a complete index and no pending edits. */
        std::unique_ptr<IndexedCSV> try_write_and_open(const std::string& destination, CSVError& error,
            const SaveObserver& progress = {});
        /** Change the path used for subsequent reads, without opening it.
         * The caller must ensure the new path contains the same source bytes. */
        void rebind_source(std::string path);

#if CSV_EXCEPTIONS_ENABLED
        explicit IndexedCSV(const std::string& path, CSVFormat format = CSVFormat());
        size_t advance(size_t max_records);
        size_t field_count(size_t row) const;
        bool is_inserted(size_t row) const;
        CSVRow read_row(size_t row) const;
        Page read_rows(size_t offset, size_t count) const;
        CSVRow read_original_row(size_t row) const;
        Page read_original_rows(size_t offset, size_t count) const;
        std::vector<size_t> changed_columns(size_t row) const;
        std::string read_cell(size_t row, size_t column) const;
        void set_cell(size_t row, size_t column, std::string value);
        void insert_row(size_t slot, const std::vector<std::string>& values);
        void erase_row(size_t row);
        void move_row(size_t from, size_t to);
        void swap_rows(size_t first, size_t second);
        void write(const std::string& destination);
        std::unique_ptr<IndexedCSV> write_and_open(const std::string& destination, const SaveObserver& progress = {});
#endif

    private:
        friend class internals::indexed::IndexedStorage;
        size_t base_field_count(size_t row) const;
        int header_row() const noexcept;
        bool finish_scan(SaveStage stage, const SaveObserver& progress, CSVError& error);
        IndexedCSV();
        struct State;
        std::unique_ptr<State> state_;
    };
}
