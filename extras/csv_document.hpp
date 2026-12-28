#pragma once

#include <csv_indexed.hpp>

namespace csv {
namespace internals {
namespace indexed {
    class IndexedStorage;

    /** A snapshot that retains its parsed backing independently of the page
     *  cache and the temporary row which produced it. Writes target the frame.
     */
    class Cell : public CSVField {
    public:
        Cell() : CSVField(csv::string_view()) {}
        bool try_assign(csv::string_view value, CSVError& error);
#if CSV_EXCEPTIONS_ENABLED
        Cell& operator=(csv::string_view value);
#endif

    private:
        friend class Row;
        Cell(const CSVRow& owner, CSVField field, IndexedStorage* target, size_t index, size_t column)
            : CSVField(field), owner_(owner), target_(target), index_(index), column_(column) {}

        CSVRow owner_;
        IndexedStorage* target_ = nullptr;
        size_t index_ = 0;
        size_t column_ = 0;
    };

    /** Cache eviction is safe. Structural edits and frame moves invalidate
     *  proxies. Cell assignments become visible on the next field lookup.
     */
    class Row {
    public:
        Row() = default;
        bool is_valid() const noexcept { return source_ != nullptr; }
        size_t size() const noexcept;
        Cell try_field(size_t column, CSVError& error);
        Cell try_field(size_t column, CSVError& error) const;
        Cell try_field(const std::string& name, CSVError& error);
        Cell try_field(const std::string& name, CSVError& error) const;
        bool try_erase(CSVError& error);
#if CSV_EXCEPTIONS_ENABLED
        Cell operator[](size_t column);
        Cell operator[](size_t column) const;
        Cell operator[](const std::string& name);
        Cell operator[](const std::string& name) const;
        bool erase();
#endif

    private:
        friend class IndexedStorage;
        Row(const IndexedStorage* source, IndexedStorage* target, size_t index, CSVRow row, size_t revision)
            : source_(source), target_(target), index_(index), row_(std::move(row)), revision_(revision) {}
        Cell bind(size_t column, IndexedStorage* target, CSVError& error) const;
        Cell bind(const std::string& name, IndexedStorage* target, CSVError& error) const;
        const IndexedStorage* source_ = nullptr;
        IndexedStorage* target_ = nullptr;
        size_t index_ = 0;
        mutable CSVRow row_;
        mutable size_t revision_ = 0;
    };

    class IndexedStorage {
    public:
        using row_type = Row;
        using Page = IndexedCSV::Page;

        /** Only explicit counts and operations needing the final schema
         *  complete the scan. Page reads advance through the requested range.
         */
        size_t try_advance(size_t records, CSVError& error);
        size_t available_rows() const noexcept { return editor_->row_count(); }
        bool complete() const noexcept { return editor_->complete(); }
        size_t indexed_bytes() const noexcept { return editor_->indexed_bytes(); }
        size_t source_bytes() const noexcept { return editor_->source_bytes(); }
        size_t try_n_rows(CSVError& error) const;
        bool try_empty(CSVError& error) const;
        size_t n_cols() const noexcept { return names_->size(); }
        const std::vector<std::string>& columns() const noexcept { return names_->get_col_names(); }
        int index_of(const std::string& name) const { return names_->index_of(name); }
        bool has_column(const std::string& name) const { return index_of(name) != CSV_NOT_FOUND; }
        char delimiter() const noexcept { return editor_->delimiter(); }
        char quote() const noexcept { return editor_->quote(); }
        bool has_bom() const noexcept { return editor_->has_bom(); }

        Row try_at(size_t index, CSVError& error);
        Row try_at(size_t index, CSVError& error) const;
        Page try_read_rows(size_t offset, size_t count, CSVError& error) const;
        bool try_set_cell(size_t row, size_t column, std::string value, CSVError& error);

        /** Insert before slot in the current logical order. Inserting at
         *  available_rows() precedes any unindexed records.
         */
        bool try_insert_row(size_t slot, const std::vector<std::string>& values, CSVError& error);
        bool try_erase_row(size_t row, CSVError& error);
        bool try_move_row(size_t from, size_t to, CSVError& error);
        bool try_swap_rows(size_t first, size_t second, CSVError& error);
        bool try_insert_column(size_t column, const std::string& name,
            const std::string& value, CSVError& error);
        bool try_insert_column(size_t column, const std::string& name, CSVError& error) {
            return try_insert_column(column, name, {}, error);
        }
        bool try_append_column(const std::string& name, const std::string& value, CSVError& error);
        bool try_append_column(const std::string& name, CSVError& error) {
            return try_append_column(name, {}, error);
        }
        bool try_rename_column(size_t column, const std::string& name, CSVError& error);
        bool try_erase_column(size_t column, CSVError& error);
        /** Save to a new path. The source and pending edits remain intact. */
        bool try_write(const std::string& path, CSVError& error);
        void rebind_source(std::string path) { editor_->rebind_source(std::move(path)); }

#if CSV_EXCEPTIONS_ENABLED
        explicit IndexedStorage(const std::string& path, CSVFormat format = CSVFormat());
        size_t advance(size_t records);
        Page read_rows(size_t offset, size_t count) const;
        void set_cell(size_t row, size_t column, std::string value);
        void erase_row(size_t row);
        void move_row(size_t from, size_t to);
        void swap_rows(size_t first, size_t second);
        void rename_column(size_t column, const std::string& name);
        void erase_column(size_t column);
        void write(const std::string& path);
#endif

    protected:
        IndexedStorage(std::unique_ptr<IndexedCSV> editor, CSVFormat format);
        std::unique_ptr<IndexedCSV> save_and_reopen(const std::string& path, CSVError& error,
            const SaveObserver& progress);
        CSVFormat format_;

    private:
        friend class Row;
        struct Column {
            size_t physical;
            std::string default_value;
            bool added;
            bool generated;
        };

        bool ensure(size_t count, CSVError& error) const;
        bool require_row(size_t index, CSVError& error) const;
        void widen() const;
        CSVRow snapshot(size_t index, CSVError& error) const;
        CSVRow project(const CSVRow& row, size_t index, data_frame::RowStorageBuilder& output,
            CSVError& error) const;
        bool write_projected(const std::string& path, CSVError& error, const SaveObserver& progress = {}) const;
        bool valid_name(const std::string& name, CSVError& error) const;

        std::unique_ptr<IndexedCSV> editor_;
        mutable ConstColNamesPtr names_;
        mutable std::vector<Column> layout_;
        mutable size_t physical_width_ = 0;
        size_t revision_ = 0;
        bool projected_ = false;
    };

    template<typename Key>
    class Provider : public IndexedStorage {
        using Frame = DataFrame<Key, Provider>;
    public:
        using IndexedStorage::IndexedStorage;

        static std::unique_ptr<Frame> try_create(const std::string& path, CSVError& error,
            CSVFormat format = CSVFormat()) {
            auto editor = IndexedCSV::try_open(path, error, format);
            return editor ? std::unique_ptr<Frame>(new Frame(Provider(std::move(editor), format))) : nullptr;
        }

        /** The returned clean frame is independent. Adopt it only after
         *  confirming publication of the new file.
         */
        std::unique_ptr<Frame> try_write_and_open(const std::string& path, CSVError& error,
            const SaveObserver& progress = {}) {
            auto editor = save_and_reopen(path, error, progress);
            return editor ? std::unique_ptr<Frame>(new Frame(Provider(std::move(editor), format_))) : nullptr;
        }

#if CSV_EXCEPTIONS_ENABLED
        std::unique_ptr<Frame> write_and_open(const std::string& path, const SaveObserver& progress = {}) {
            return checked_call([&](CSVError& error) { return try_write_and_open(path, error, progress); });
        }
#endif
    };
}
}

    /** A file-backed table for positional editing. Keep the source bytes
     *  stable and serialize access. Keyed operations remain eager-only.
     */
    using Document = DataFrame<std::string, internals::indexed::Provider<std::string>>;

    // Keep both the old default spelling and explicit template arguments.
    template<typename Key = std::string>
    using IndexedDataFrame = DataFrame<Key, internals::indexed::Provider<Key>>;
    using IndexedCSVEditor = Document;
}
