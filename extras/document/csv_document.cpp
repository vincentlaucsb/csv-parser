#include "csv_document.hpp"

#include <internal/data_frame/row_storage.hpp>
#include <limits>

namespace csv {
namespace internals {
namespace indexed {
    namespace {
        bool out_of_range(CSVError& error) {
            return fail_static(error, CSVErrorCode::IndexOutOfBounds, "Indexed DataFrame position out of range");
        }

        ConstColNamesPtr make_names(const std::vector<std::string>& names, ColumnNamePolicy policy) {
            auto result = std::make_shared<ColNames>();
            result->set_policy(policy);
            result->set_col_names(names);
            return result;
        }
    }

    IndexedStorage::IndexedStorage(std::unique_ptr<IndexedCSV> editor, CSVFormat format)
        : format_(std::move(format)), editor_(std::move(editor)),
          names_(make_names(editor_->column_names(), format_.get_column_name_policy())) {
        widen();
    }

    // Until a structural column change, only the identity mapping exists.
    // Once a new physical slot is assigned the source scan must be complete.
    void IndexedStorage::widen() const {
        const auto width = editor_->column_count();
        if (width <= physical_width_) return;
        if (width > names_->size()) {
            auto names = columns();
            names.resize(width);
            names_ = make_names(names, format_.get_column_name_policy());
        }
        while (physical_width_ < width) {
            layout_.push_back({physical_width_, {}, false, physical_width_ >= editor_->column_names().size()});
            ++physical_width_;
        }
    }

    size_t IndexedStorage::try_advance(size_t records, CSVError& error) {
        const auto added = editor_->try_advance(records, error);
        widen();
        return added;
    }

    bool IndexedStorage::ensure(size_t count, CSVError& error) const {
        error.clear();
        if (available_rows() < count && !complete()) {
            editor_->try_advance(count - available_rows(), error);
            widen();
        }
        return !error;
    }

    bool IndexedStorage::require_row(size_t index, CSVError& error) const {
        if (index == (std::numeric_limits<size_t>::max)()) return out_of_range(error);
        return ensure(index + 1, error) && (index < available_rows() || out_of_range(error));
    }

    size_t IndexedStorage::try_n_rows(CSVError& error) const {
        return ensure((std::numeric_limits<size_t>::max)(), error) ? available_rows() : 0;
    }

    bool IndexedStorage::try_empty(CSVError& error) const {
        return ensure(1, error) && available_rows() == 0;
    }

    CSVRow IndexedStorage::project(const CSVRow& row, size_t index, data_frame::RowStorageBuilder& output,
        CSVError& error) const {
        const auto edits = editor_->try_changed_columns(index, error);
        if (error) return {};
        // Editing a later slot pads earlier gaps even in inserted rows.
        // Only a base value or an explicit edit overrides a default.
        const size_t source_width = edits.empty() ? row.size() : editor_->base_field_count(index);

        // Avoid filling a short record's trailing holes when a changed
        // column further right is hidden or moved to the left.
        size_t width = 0;
        for (size_t i = 0; i < layout_.size(); ++i) {
            const auto& slot = layout_[i];
            if (slot.added || slot.physical < source_width ||
                std::binary_search(edits.begin(), edits.end(), slot.physical)) width = i + 1;
        }
        output.begin_row(width);
        for (size_t i = 0; i < width; ++i) {
            const auto& slot = layout_[i];
            if (slot.physical >= source_width &&
                !std::binary_search(edits.begin(), edits.end(), slot.physical)) {
                output.append_field(csv::string_view(slot.default_value));
            } else {
                output.append_field(data_frame::RowViewAccessor::view(row, slot.physical));
            }
        }
        return output.finish_row(error, row.byte_offset());
    }

    IndexedStorage::Page IndexedStorage::try_read_rows(size_t offset, size_t count, CSVError& error) const {
        if (count > (std::numeric_limits<size_t>::max)() - offset) {
            out_of_range(error);
            return {};
        }
        if (!ensure(offset + count, error)) return {};
        auto rows = editor_->try_read_rows(offset, count, error);
        if (!projected_ || error) return rows;
        data_frame::RowStorageBuilder output(names_);
        for (size_t i = 0; i < rows.size(); ++i) {
            rows[i] = project(rows[i], offset + i, output, error);
            if (error) return {};
        }
        return rows;
    }

    CSVRow IndexedStorage::snapshot(size_t index, CSVError& error) const {
        if (!require_row(index, error)) return {};
        auto row = editor_->try_read_row(index, error);
        if (error || !projected_) return row;
        data_frame::RowStorageBuilder output(names_);
        return project(row, index, output, error);
    }

    Row IndexedStorage::try_at(size_t index, CSVError& error) const {
        auto row = snapshot(index, error);
        return error ? Row() : Row(this, nullptr, index, std::move(row), revision_);
    }

    Row IndexedStorage::try_at(size_t index, CSVError& error) {
        auto row = static_cast<const IndexedStorage&>(*this).try_at(index, error);
        if (!error) row.target_ = this;
        return row;
    }

    bool IndexedStorage::try_set_cell(size_t row, size_t column, std::string value, CSVError& error) {
        if (!require_row(row, error)) return false;
        if (column >= n_cols()) return out_of_range(error);
        if (!editor_->try_set_cell(row, layout_[column].physical, std::move(value), error)) return false;
        ++revision_;
        return true;
    }

    bool IndexedStorage::try_insert_row(size_t slot, const std::vector<std::string>& values, CSVError& error) {
        // Arguments may borrow columns(). Retain those names across any
        // scan that might discover a wider row and replace the schema.
        const auto keep_names = names_;
        if (!ensure(slot, error)) return false;
        if (slot > available_rows()) return out_of_range(error);
        if (!data_frame::validate_row(values, n_cols(), error)) return false;
        if (!projected_) return editor_->try_insert_row(slot, values, error);
        std::vector<std::string> physical(physical_width_);
        for (size_t i = 0; i < values.size(); ++i) physical[layout_[i].physical] = values[i];
        return editor_->try_insert_row(slot, physical, error);
    }

    bool IndexedStorage::try_erase_row(size_t row, CSVError& error) {
        return require_row(row, error) && editor_->try_erase_row(row, error);
    }

    bool IndexedStorage::try_move_row(size_t from, size_t to, CSVError& error) {
        return require_row((std::max)(from, to), error) && editor_->try_move_row(from, to, error);
    }

    bool IndexedStorage::try_swap_rows(size_t first, size_t second, CSVError& error) {
        return require_row((std::max)(first, second), error) && editor_->try_swap_rows(first, second, error);
    }

    bool IndexedStorage::valid_name(const std::string& name, CSVError& error) const {
        if (name.empty() || has_column(name)) {
            return fail_static(error, CSVErrorCode::InvalidArgument, "Expected a non-empty, unique column name");
        }
        return true;
    }

    bool IndexedStorage::try_insert_column(size_t column, const std::string& name,
        const std::string& value, CSVError& error) {
        const auto keep_names = names_;
        if (!ensure((std::numeric_limits<size_t>::max)(), error)) return false;
        if (column > n_cols()) return out_of_range(error);
        if (!valid_name(name, error)) return false;
        auto names = columns();
        names.insert(names.begin() + column, name);
        auto next = make_names(names, format_.get_column_name_policy());
        layout_.insert(layout_.begin() + column, Column{physical_width_, value, true, false});
        ++physical_width_;
        names_ = std::move(next);
        projected_ = true;
        return true;
    }

    bool IndexedStorage::try_append_column(const std::string& name, const std::string& value, CSVError& error) {
        const auto keep_names = names_;
        if (!ensure((std::numeric_limits<size_t>::max)(), error)) return false;
        return try_insert_column(n_cols(), name, value, error);
    }

    bool IndexedStorage::try_rename_column(size_t column, const std::string& name, CSVError& error) {
        error.clear();
        if (column >= n_cols()) return out_of_range(error);
        if (columns()[column] == name) return true;
        if (!valid_name(name, error)) return false;
        auto names = columns();
        names[column] = name;
        names_ = make_names(names, format_.get_column_name_policy());
        layout_[column].generated = false;
        projected_ = true;
        return true;
    }

    bool IndexedStorage::try_erase_column(size_t column, CSVError& error) {
        if (!ensure((std::numeric_limits<size_t>::max)(), error)) return false;
        if (column >= n_cols()) return out_of_range(error);
        if (n_cols() == 1) return fail_static(error, CSVErrorCode::InvalidArgument,
            "CSV files require at least one column");
        auto names = columns();
        names.erase(names.begin() + column);
        names_ = make_names(names, format_.get_column_name_policy());
        layout_.erase(layout_.begin() + column);
        projected_ = true;
        return true;
    }

    bool IndexedStorage::try_write(const std::string& path, CSVError& error) {
        const auto keep_names = names_;
        if (!ensure((std::numeric_limits<size_t>::max)(), error)) return false;
        return projected_ ? write_projected(path, error) : editor_->try_write(path, error);
    }

    std::unique_ptr<IndexedCSV> IndexedStorage::save_and_reopen(const std::string& path, CSVError& error,
        const SaveObserver& progress) {
        const auto keep_names = names_;
        bool indexed;
        CSV_TRY {
            indexed = editor_->finish_scan(SaveStage::Indexing, progress, error);
        }
        CSV_CATCH((...), {
            // An observer can interrupt a scan after it discovered wider
            // rows. Keep those slots available for edits and a later save.
            widen();
            throw;
        })
        widen();
        if (!indexed) return nullptr;
        if (!projected_) return editor_->try_write_and_open(path, error, progress);
        if (!write_projected(path, error, progress)) return nullptr;
        auto resolved = format_;
        // A wider edited row can change header inference. Reopen using
        // the exact header boundary and delimiter we just wrote.
        resolved.header_row(editor_->header_row());
        if (!resolved.try_delimiter(delimiter(), error)) return nullptr;
        auto saved = IndexedCSV::try_open(path, error, resolved);
        if (!saved) return nullptr;
        if (!saved->finish_scan(SaveStage::Reindexing, progress, error)) return nullptr;
        return saved;
    }

    size_t Row::size() const noexcept { return source_ ? source_->n_cols() : 0; }

    Cell Row::bind(size_t column, IndexedStorage* target, CSVError& error) const {
        error.clear();
        if (column >= size()) {
            out_of_range(error);
            return {};
        }
        if (revision_ != source_->revision_) {
            auto refreshed = source_->snapshot(index_, error);
            if (error) return {};
            row_ = std::move(refreshed);
            revision_ = source_->revision_;
        }
        const auto field = column < row_.size() ? row_.try_field(column, error) : CSVField(csv::string_view());
        return error ? Cell() : Cell(row_, field, target, index_, column);
    }

    Cell Row::bind(const std::string& name, IndexedStorage* target, CSVError& error) const {
        const int column = source_ ? source_->index_of(name) : CSV_NOT_FOUND;
        if (column == CSV_NOT_FOUND) {
            fail_static(error, CSVErrorCode::ColumnNotFound, "Unknown column");
            return {};
        }
        return bind(static_cast<size_t>(column), target, error);
    }

    Cell Row::try_field(size_t column, CSVError& error) { return bind(column, target_, error); }
    Cell Row::try_field(size_t column, CSVError& error) const { return bind(column, nullptr, error); }
    Cell Row::try_field(const std::string& name, CSVError& error) { return bind(name, target_, error); }
    Cell Row::try_field(const std::string& name, CSVError& error) const { return bind(name, nullptr, error); }

    bool Row::try_erase(CSVError& error) {
        if (!target_) return fail_static(error, CSVErrorCode::ReadOnlyProxy, ERROR_CANNOT_ERASE_CONST_DF_ROW);
        return target_->try_erase_row(index_, error);
    }

    bool Cell::try_assign(csv::string_view value, CSVError& error) {
        error.clear();
        if (!target_) return fail_static(error, CSVErrorCode::ReadOnlyProxy, ERROR_CANNOT_EDIT_CONST_DF_CELL);

        // Assigning a missing field can succeed without reading the source.
        // Prepare this cell's snapshot first so a later page read cannot
        // report a failure after the edit has already been committed.
        data_frame::RowStorageBuilder output(nullptr);
        output.begin_row(1);
        output.append_field(value);
        auto snapshot = output.finish_row(error);
        if (error) return false;
        const auto field = snapshot.try_field(0, error);
        if (error || !target_->try_set_cell(index_, column_, std::string(value), error)) return false;
        owner_ = std::move(snapshot);
        CSVField::operator=(field);
        return true;
    }

#if CSV_EXCEPTIONS_ENABLED
    IndexedStorage::IndexedStorage(const std::string& path, CSVFormat format)
        : IndexedStorage(std::unique_ptr<IndexedCSV>(new IndexedCSV(path, format)), format) {}

    size_t IndexedStorage::advance(size_t records) {
        return checked_call([&](CSVError& error) { return try_advance(records, error); });
    }

    IndexedStorage::Page IndexedStorage::read_rows(size_t offset, size_t count) const {
        return checked_call([&](CSVError& error) { return try_read_rows(offset, count, error); });
    }

    void IndexedStorage::set_cell(size_t row, size_t column, std::string value) {
        checked_dataframe([&](CSVError& error) { return try_set_cell(row, column, std::move(value), error); });
    }

    void IndexedStorage::erase_row(size_t row) {
        checked_dataframe([&](CSVError& error) { return try_erase_row(row, error); });
    }

    void IndexedStorage::move_row(size_t from, size_t to) {
        checked_dataframe([&](CSVError& error) { return try_move_row(from, to, error); });
    }

    void IndexedStorage::swap_rows(size_t first, size_t second) {
        checked_dataframe([&](CSVError& error) { return try_swap_rows(first, second, error); });
    }

    void IndexedStorage::rename_column(size_t column, const std::string& name) {
        checked_dataframe([&](CSVError& error) { return try_rename_column(column, name, error); });
    }

    void IndexedStorage::erase_column(size_t column) {
        checked_dataframe([&](CSVError& error) { return try_erase_column(column, error); });
    }

    void IndexedStorage::write(const std::string& path) {
        checked_call([&](CSVError& error) { return try_write(path, error); });
    }

    Cell Row::operator[](size_t column) {
        return checked_dataframe([&](CSVError& error) { return try_field(column, error); });
    }
    Cell Row::operator[](size_t column) const {
        return checked_dataframe([&](CSVError& error) { return try_field(column, error); });
    }
    Cell Row::operator[](const std::string& name) {
        return checked_dataframe([&](CSVError& error) { return try_field(name, error); });
    }
    Cell Row::operator[](const std::string& name) const {
        return checked_dataframe([&](CSVError& error) { return try_field(name, error); });
    }
    bool Row::erase() { return checked_dataframe([&](CSVError& error) { return try_erase(error); }); }
    Cell& Cell::operator=(csv::string_view value) {
        checked_dataframe([&](CSVError& error) { return try_assign(value, error); });
        return *this;
    }
#endif
}
}
}
