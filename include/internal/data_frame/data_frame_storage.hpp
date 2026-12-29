#pragma once

#include <atomic>
#include "../common.hpp"
#include "dirty_data_frame.hpp"

namespace csv {
    namespace internals {
        namespace data_frame {
            /** A null published pointer selects the clean backing directly.
             *
             * The clean backing remains alive after first-edit publication. A
             * reader that saw null can safely finish without a per-read lock.
             * Only structural operations (including moves) retire a dirty backend;
             * those require exclusive access and invalidate proxies.
             */
            class DataFrameStorage {
            public:
                DataFrameStorage() = default;
                DataFrameStorage(const DataFrameStorage&) = delete;
                DataFrameStorage& operator=(const DataFrameStorage&) = delete;

                inline DataFrameStorage(DataFrameStorage&& other) noexcept : clean_(std::move(other.clean_)) {
                    take_dirty(other);
                }
                inline DataFrameStorage& operator=(DataFrameStorage&& other) noexcept {
                    if (this != &other) {
                        clean_ = std::move(other.clean_);
                        take_dirty(other);
                    }
                    return *this;
                }

                // Both concrete backends use the same native row vector.
                inline std::vector<CSVRow>& rows() noexcept { return clean_.rows(); }
                inline const std::vector<CSVRow>& rows() const noexcept { return clean_.rows(); }
                inline void set_names(ConstColNamesPtr names) { clean_.set_names(std::move(names)); }
                CSV_FORCE_INLINE const ConstColNamesPtr& names() const noexcept {
                    const auto* dirty = active_dirty();
                    return dirty ? dirty->names() : clean_.names();
                }
                CSV_FORCE_INLINE size_t n_cols() const noexcept { return names()->size(); }
                CSV_FORCE_INLINE CellBinding bind(size_t row, size_t column) const {
                    const auto* dirty = active_dirty();
                    return dirty ? dirty->bind(row, column) : clean_.bind(row, column);
                }
                inline CellBinding try_bind(size_t row, size_t column, CSVError& error) const {
                    error.clear();
                    const auto* dirty = active_dirty();
                    if (row >= rows().size() || column >= (dirty ? dirty->n_cols() : clean_.n_cols())) {
                        fail_static(error, CSVErrorCode::IndexOutOfBounds, ERROR_COLUMN_INDEX_OUT_OF_RANGE);
                        return CellBinding{nullptr, 0};
                    }
                    const CellBinding binding = dirty ? dirty->bind(row, column) : clean_.bind(row, column);
                    if (binding.physical_column >= rows()[row].size()) {
                        fail_static(error, CSVErrorCode::IndexOutOfBounds, CSV_ERROR_INDEX_OUT_OF_BOUNDS);
                        return CellBinding{nullptr, 0};
                    }
                    return binding;
                }

                // Use the same physical column and overlay that passed validation.
                CSV_FORCE_INLINE csv::string_view try_view(size_t row, size_t column, CSVError& error) const {
                    const CellBinding cell = try_bind(row, column, error);
                    if (error) return {};
                    csv::string_view value;
                    if (cell.overlay && cell.overlay->try_get_view(cell.physical_column, value)) return value;
                    return RowViewAccessor::view(rows()[row], cell.physical_column);
                }

                CSV_FORCE_INLINE const RowOverlay* find_edits(const CSVRow* row) const {
                    const auto index = row_index(row);
                    const auto* dirty = active_dirty();
                    return dirty ? dirty->find_edits(index) : nullptr;
                }
                inline RowOverlay* ensure_edits(const CSVRow* row) {
                    auto* dirty = active_dirty();
                    return (dirty ? *dirty : promote()).ensure_edits(row_index(row));
                }
                inline CSVRow make_inserted_row(const std::vector<std::string>& row, CSVError& error) const {
                    const auto* dirty = active_dirty();
                    return dirty ? dirty->make_inserted_row(row, error) : clean_.make_inserted_row(row, error);
                }
                inline void reserve_insert() {
                    if (auto* dirty = active_dirty()) dirty->reserve_insert();
                    else clean_.reserve_insert();
                }
                inline void insert_row(size_t index, CSVRow&& row) {
                    if (auto* dirty = active_dirty()) dirty->insert_row(index, std::move(row));
                    else clean_.insert_row(index, std::move(row));
                }
                inline void erase_row(size_t index) {
                    if (auto* dirty = active_dirty()) dirty->erase_row(index);
                    else clean_.erase_row(index);
                }

                inline bool erase_column(size_t index, int key_column, CSVError& error) {
                    if (auto* dirty = active_dirty()) return dirty->erase_column(index, key_column, error);
                    error.clear();
                    if (index >= clean_.n_cols()) return false;
                    return promote().erase_column(index, key_column, error);
                }

                template<typename BeforeReplace>
                inline bool insert_column(
                    size_t index, const std::string& name, const std::string& value,
                    int& key_column, const BeforeReplace& before_replace, CSVError& error
                ) {
                    auto* dirty = active_dirty();
                    if (!dirty) {
                        // Structural mutation is exclusive: this transient dirty backend
                        // needs no overlay slots and never becomes visible to cell readers.
                        DirtyDataFrame mutation(clean_, false);
                        return mutation.insert_column(index, name, value, key_column, before_replace, error);
                    }
                    if (!dirty->insert_column(index, name, value, key_column, before_replace, error)) return false;
                    publish(nullptr);
                    return true;
                }

                inline DataFrameStorage selected_rows(const std::vector<std::uint8_t>& mask, CSVError& error) const {
                    DataFrameStorage selected;
                    selected.clean_ = clean_.selected_rows(mask, error);
                    if (error) return selected;
                    if (const auto* dirty = active_dirty())
                        selected.publish(dirty->selected_rows(selected.clean_, mask));
                    return selected;
                }

                inline bool pristine() const noexcept {
                    return !active_dirty() && rows().empty();
                }

            private:
                CSV_FORCE_INLINE DirtyDataFrame* active_dirty() const noexcept {
                    return published_.load(std::memory_order_acquire);
                }

                // Only exclusive operations may replace a published backend.
                // Keep the previous owner alive until its pointer is retired.
                inline void publish(std::unique_ptr<DirtyDataFrame> next) noexcept {
                    dirty_.swap(next);
                    published_.store(dirty_.get(), std::memory_order_release);
                }
                inline void take_dirty(DataFrameStorage& other) noexcept {
                    other.published_.store(nullptr, std::memory_order_release);
                    if (other.dirty_) other.dirty_->rebind(clean_);
                    publish(std::move(other.dirty_));
                }

                inline DirtyDataFrame& promote() {
                    std::lock_guard<std::mutex> lock(transition_lock_);
                    // Another editor may have published while we waited. Only
                    // publish after the schema and all overlay slots are ready.
                    if (!dirty_) publish(std::unique_ptr<DirtyDataFrame>(new DirtyDataFrame(clean_)));
                    return *dirty_;
                }
                inline size_t row_index(const CSVRow* row) const noexcept {
                    return static_cast<size_t>(row - rows().data());
                }

                CleanDataFrame clean_;
                std::unique_ptr<DirtyDataFrame> dirty_;
                std::mutex transition_lock_;
                std::atomic<DirtyDataFrame*> published_{nullptr};
            };
        }
    }
}
