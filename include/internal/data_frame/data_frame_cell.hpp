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
#if CSV_EXCEPTIONS_ENABLED
        using CSVField::get;
#endif
        using CSVField::get_sv;
        using CSVField::is_float;
        using CSVField::is_int;
        using CSVField::is_null;
        using CSVField::is_num;
        using CSVField::is_str;
        using CSVField::try_get;
        using CSVField::type;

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

        /** Const-friendly read access for proxy use in column iteration and callbacks. */
#if CSV_EXCEPTIONS_ENABLED
        template<typename T = std::string>
        T get() const {
            return CSVField::template get<T>();
        }
#endif

        bool is_null() const noexcept {
            return CSVField::is_null();
        }

        bool is_str() const noexcept {
            return CSVField::is_str();
        }

        bool is_num() const noexcept {
            return CSVField::is_num();
        }

        bool is_int() const noexcept {
            return CSVField::is_int();
        }

        bool is_float() const noexcept {
            return CSVField::is_float();
        }

        DataType type() const noexcept {
            return CSVField::type();
        }

        template<typename T>
        bool try_get(T& out) const noexcept {
            return CSVField::template try_get<T>(out);
        }

        template<typename T>
        bool try_get(T& out, CSVConversionError& error) const noexcept {
            return CSVField::template try_get<T>(out, error);
        }

    private:
        template<typename KeyType> friend class DataFrame;
        template<typename KeyType> friend class DataFrameColumn;

        // Reuse the iterator's string capacity while taking a fresh
        // read-only snapshot under the overlay's normal synchronization.
        void read_into(const CSVRow* source, const internals::data_frame::CellBinding& binding) {
            row_ = source;
            edit_context_ = binding.overlay;
            col_index_ = binding.physical_column;
            can_mutate_ = false;
            frame_bound_ = false;
            refresh_value(binding.overlay);
        }

        // Frame-bound cells can defer overlay allocation until assignment. Cell
        // reads retain the existing snapshot semantics; row proxies resolve afresh.
        DataFrameCell(
            const CSVRow* source, const RowOverlay* overlay, size_t column,
            const internals::data_frame::DataFrameStorage* storage,
            bool mutable_access
        ) : CSVField(csv::string_view()), row_(source),
            edit_context_(mutable_access && storage ? static_cast<const void*>(storage) : overlay),
            col_index_(column), can_mutate_(mutable_access), frame_bound_(mutable_access && storage) {
            this->refresh_value(overlay);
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
            row_ = other.row_;
            edit_context_ = other.edit_context_;
            col_index_ = other.col_index_;
            can_mutate_ = other.can_mutate_;
            frame_bound_ = other.frame_bound_;
            this->refresh_value(this->find_overlay());
        }

        void refresh_value(const RowOverlay* overlay) {
            if (!row_) {
                owned_value_.clear();
                CSVField::operator=(CSVField(csv::string_view()));
                return;
            }

            if (overlay && overlay->try_get_copy(col_index_, owned_value_)) {
                CSVField::operator=(CSVField(csv::string_view(owned_value_)));
                return;
            }

            owned_value_.clear();
            CSVField::operator=(CSVField(internals::data_frame::RowViewAccessor::view(*row_, col_index_)));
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
