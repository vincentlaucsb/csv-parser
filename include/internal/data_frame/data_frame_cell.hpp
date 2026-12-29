#pragma once

#include <stdexcept>
#include <string>
#include <utility>

#include "../csv_exceptions.hpp"
#include "../csv_row.hpp"
#include "data_frame_storage.hpp"
#include "fwd.hpp"
#include "row_overlay.hpp"

namespace csv {
    class DataFrameCell : public CSVField {
    public:
        DataFrameCell() : CSVField(csv::string_view()) {}

        DataFrameCell(const DataFrameCell& other) : CSVField(csv::string_view()) {
            this->rebind(other);
        }

        DataFrameCell(DataFrameCell&& other) noexcept
            : CSVField(csv::string_view()), owned_value_(std::move(other.owned_value_)) {
            this->rebind(other);
        }

        /** Read a row through an optional overlay and write edits to it when present. */
        DataFrameCell(const CSVRow* row, RowOverlay* overlay, size_t column)
            : DataFrameCell(row, overlay, column, nullptr, true) {}

        /** Read a row through an optional overlay without allowing edits. */
        DataFrameCell(const CSVRow* row, const RowOverlay* overlay, size_t column)
            : DataFrameCell(row, overlay, column, nullptr, false) {}

        DataFrameCell& operator=(const DataFrameCell& other) {
            if (this != &other) this->rebind(other);
            return *this;
        }

        DataFrameCell& operator=(DataFrameCell&& other) noexcept {
            if (this != &other) {
                owned_value_ = std::move(other.owned_value_);
                this->rebind(other);
            }
            return *this;
        }

#if CSV_EXCEPTIONS_ENABLED
        DataFrameCell& operator=(csv::string_view value) {
            internals::checked_dataframe([&](CSVError& error) { return this->try_assign(value, error); });
            return *this;
        }
#endif

        /** Assign through a mutable cell, preserving the current value on validation failure. */
        bool try_assign(csv::string_view value, CSVError& error) {
            error.clear();
            if (!can_mutate_ || !edit_context_)
                return internals::fail_static(error, CSVErrorCode::ReadOnlyProxy, internals::ERROR_CANNOT_EDIT_CONST_DF_CELL);
            this->assign(std::string(value));
            return true;
        }

    private:
        template<typename, typename> friend class DataFrame;
        template<typename KeyType> friend class DataFrameColumn;

        // Reuse the iterator's string capacity while taking a fresh
        // read-only snapshot under the overlay's normal synchronization.
        void read_into(const CSVRow* source, const internals::data_frame::CellBinding& binding) {
            refresh_value(source, binding.overlay, binding.physical_column);
            edit_context_ = binding.overlay;
            can_mutate_ = false;
            frame_bound_ = false;
        }

        // Frame-bound cells can defer overlay allocation until assignment. Cell
        // reads retain the existing snapshot semantics; row proxies resolve afresh.
        DataFrameCell(
            const CSVRow* source, const RowOverlay* overlay, size_t column,
            const internals::data_frame::DataFrameStorage* storage,
            bool mutable_access
        ) : CSVField(csv::string_view()),
            edit_context_(mutable_access && storage ? static_cast<const void*>(storage) : overlay),
            can_mutate_(mutable_access), frame_bound_(mutable_access && storage) {
            this->refresh_value(source, overlay, column);
        }

        const internals::data_frame::DataFrameStorage* storage() const {
            return static_cast<const internals::data_frame::DataFrameStorage*>(edit_context_);
        }

        const RowOverlay* find_overlay() const {
            if (frame_bound_) {
                return this->storage()->find_edits(row_);
            }
            return static_cast<const RowOverlay*>(edit_context_);
        }

        // Refresh from the current overlay instead of copying a possibly stale
        // snapshot. Moves can reuse the source string's storage for the edit.
        void rebind(const DataFrameCell& other) {
            this->refresh_value(other.row_, other.find_overlay(), other.col_index_);
            edit_context_ = other.edit_context_;
            can_mutate_ = other.can_mutate_;
            frame_bound_ = other.frame_bound_;
        }

        // A short KEEP row can throw on lookup. Leave the previous snapshot
        // and binding intact so copying or moving the iterator remains safe.
        void refresh_value(const CSVRow* source, const RowOverlay* overlay, size_t column) {
            csv::string_view text;
            if (source && overlay && overlay->try_get_copy(column, owned_value_)) {
                text = csv::string_view(owned_value_);
            } else {
                if (source) text = internals::data_frame::RowViewAccessor::view(*source, column);
                owned_value_.clear();
            }
            CSVField::operator=(CSVField(text));
            row_ = source;
            col_index_ = column;
        }

        DataFrameCell& assign(std::string stored) {
            owned_value_ = stored;
            auto* state = frame_bound_
                ? const_cast<internals::data_frame::DataFrameStorage*>(this->storage()) : nullptr;
            RowOverlay* overlay = state ? state->ensure_edits(row_)
                : const_cast<RowOverlay*>(static_cast<const RowOverlay*>(edit_context_));
            overlay->set(col_index_, std::move(stored));
            CSVField::operator=(CSVField(csv::string_view(owned_value_)));
            return *this;
        }

        const CSVRow* row_ = nullptr;
        // Tagged context: standalone/read-only cells hold an overlay; mutable
        // frame-bound cells hold the lazy handler. This uses existing padding
        // for the tag instead of adding an owner pointer and row index per cell.
        const void* edit_context_ = nullptr;
        size_t col_index_ = 0;
        bool can_mutate_ = false;
        bool frame_bound_ = false;
        std::string owned_value_;
    };
}
