#pragma once

#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "../common.hpp"
#include "../iterator.hpp"
#include "data_frame_cell.hpp"
#include "fwd.hpp"

namespace csv {
    template<typename KeyType>
    class DataFrameColumn {
    public:
        struct cell_accessor {
            DataFrameCell operator()(const DataFrameColumn<KeyType>* owner, size_t row_index) const {
                return owner->make_cell(row_index);
            }

            void read_into(const DataFrameColumn* owner, size_t row_index, DataFrameCell& cell) const {
                owner->validate_access(row_index);
                const auto& storage = owner->frame_->storage_;
                cell.read_into(&storage.rows()[row_index], storage.bind(row_index, owner->col_index_));
            }
        };

        using iterator = internals::indexed_proxy_iterator<const DataFrameColumn<KeyType>, DataFrameCell, cell_accessor>;
        using const_iterator = iterator;

        DataFrameColumn() = default;

        DataFrameColumn(const DataFrame<KeyType>* frame, size_t col_index)
            : frame_(frame),
            col_index_(col_index),
            generation_(frame ? frame->column_generation_ : std::shared_ptr<size_t>()),
            generation_value_(generation_ ? *generation_ : 0) {}

        DataFrameColumn(DataFrame<KeyType>* frame, size_t col_index)
            : DataFrameColumn(static_cast<const DataFrame<KeyType>*>(frame), col_index) {
            mutable_frame_ = frame;
        }

        /** Column name. */
#if CSV_EXCEPTIONS_ENABLED
        const std::string& name() const {
            internals::checked_dataframe([&](CSVError& error) { return this->require_valid(error); });
            return frame_->columns()[col_index_];
        }
#endif

        /** Checked cell access, preserving mutability of the column proxy. */
        DataFrameCell try_field(size_t row_index, CSVError& error) {
            if (!this->require_valid(error)) return {};
            return frame_->try_make_cell(row_index, col_index_, mutable_frame_ != nullptr, error);
        }
        DataFrameCell try_field(size_t row_index, CSVError& error) const {
            if (!this->require_valid(error)) return {};
            return frame_->try_make_cell(row_index, col_index_, false, error);
        }
        csv::string_view try_get_sv(size_t row_index, CSVError& error) const {
            // Retain the explicit owner check for GCC's object-size diagnostics
            // when an unbound proxy and the subsequent storage access are inlined.
            if (!this->require_valid(error) || !frame_) return {};
            return frame_->storage_.try_view(row_index, col_index_, error);
        }
        csv::string_view try_name(CSVError& error) const {
            if (!this->require_valid(error) || !frame_) return {};
            return csv::string_view(frame_->columns()[col_index_]);
        }
        /** Materialize this column as a vector of converted values.
         *
         *  For csv::string_view, returned views borrow live frame storage
         *  (raw row buffers or sparse edit overlay entries). Do not retain
         *  them across frame destruction, structural mutation, overwriting
         *  or erasing those cells, or concurrent mutation.
         */
        template<typename T = std::string>
        std::vector<T> try_to_vector(CSVError& error) const {
            std::vector<T> values;
            if (!this->require_valid(error)) return values;
            const size_t count = this->size();
            values.reserve(count);
            for (size_t i = 0; i < count; ++i) {
                T value{};
                if (!this->try_read_value(i, value, error)) return values;
                values.push_back(std::move(value));
            }
            return values;
        }
        bool try_erase(CSVError& error) {
            if (!this->require_valid(error)) return false;
            if (!mutable_frame_)
                return internals::fail_static(error, CSVErrorCode::ReadOnlyProxy, "cannot erase column from const DataFrame");
            return mutable_frame_->erase_column_at_index(col_index_, error);
        }

        /** Whether this column is bound to an existing position in the active schema. */
        bool is_valid() const noexcept {
            return frame_ && generation_ && *generation_ == generation_value_
                && col_index_ < frame_->n_cols();
        }

        /** Zero-based column position. */
        size_t index() const noexcept {
            return col_index_;
        }

        /** Number of rows in the parent batch. */
        size_t size() const noexcept {
            if (!this->is_valid()) {
                return 0;
            }

            return frame_->size();
        }

        /** Whether the parent batch contains no rows. */
        bool empty() const noexcept {
            return this->size() == 0;
        }

#if CSV_EXCEPTIONS_ENABLED
        CSV_CONST_OVERLOAD(
        /** Access a cell by row index. Editing requires a mutable column and frame. */
        DataFrameCell operator[](size_t row_index), {
            return internals::checked_dataframe([&](CSVError& error) {
                return this->try_field(row_index, error);
            });
        })

        /** Access a visible cell value as a string_view without materializing a DataFrameCell.
         *
         *  Intended for immediate read-only scans. If the value comes from the
         *  sparse edit overlay, the returned view points into overlay-owned
         *  storage and must not be retained across DataFrame mutation.
         */
        csv::string_view get_sv(size_t row_index) const {
            return internals::checked_dataframe([&](CSVError& error) {
                return this->try_get_sv(row_index, error);
            });
        }

        /** Materialize this column as a vector of converted values.
         *
         *  For csv::string_view, returned views borrow live frame storage.
         *  Do not retain them across frame destruction, structural mutation,
         *  overwriting or erasing those cells, or concurrent mutation.
         */
        template<typename T = std::string>
        std::vector<T> to_vector() const {
            return internals::checked_dataframe([&](CSVError& error) {
                return this->template try_to_vector<T>(error);
            });
        }

        /** Convert to a vector of strings. */
        operator std::vector<std::string>() const {
            std::vector<std::string> result;
            result.reserve(this->size());
            for (const auto& cell : *this)
                result.emplace_back(cell.get_sv());
            return result;
        }

        /** Delete this column from the parent DataFrame.
         *
         *  Structural mutation invalidates outstanding row, column, and cell proxies.
         */
        bool erase() {
            return internals::checked_dataframe([&](CSVError& error) { return this->try_erase(error); });
        }
#endif

#if defined(CSV_HAS_CXX20) && CSV_EXCEPTIONS_ENABLED
        /** Convert this DataFrameColumn into a std::ranges::input_range of strings.
         *
         *  The parent frame must outlive the range. Structural edits invalidate it.
         *  @note Requires C++20 or later.
         */
        auto to_sv_range() const {
            return std::views::iota(size_t{0}, this->size())
                | std::views::transform([proxy = *this](size_t row_index) {
                    return std::string(proxy.make_cell(row_index).get_sv());
                });
        }
#endif

#if CSV_EXCEPTIONS_ENABLED
        /** Iterate over visible cells in this column. */
        iterator begin() const { return iterator(this, 0); }
        iterator end() const { return iterator(this, this->size()); }
        const_iterator cbegin() const { return const_iterator(this, 0); }
        const_iterator cend() const { return const_iterator(this, this->size()); }

#endif

    private:
        void validate_access(size_t row_index) const {
#if CSV_EXCEPTIONS_ENABLED
            CSVError error;
            if (!this->require_valid(error) || !frame_->validate_row_index(row_index, error))
                internals::throw_dataframe_error(error);
#else
            CSV_DEBUG_ASSERT(this->is_valid() && row_index < this->size());
#endif
        }

        DataFrameCell make_cell(size_t row_index) const {
            validate_access(row_index);
            return frame_->make_cell(row_index, col_index_, false);
        }

        template<typename T>
        bool try_read_value(size_t row_index, T& value, CSVError& error) const {
            auto cell = this->try_field(row_index, error);
            if (error) return false;
            CSVConversionError conversion;
            if (!cell.try_get(value, conversion)) {
                internals::fail_static(error, CSVErrorCode::ConversionFailed, csv_conversion_error_message(conversion));
                return false;
            }
            return true;
        }

        // Return overlay-backed or raw-row views directly so they do not
        // dangle after a temporary DataFrameCell is destroyed.
        bool try_read_value(size_t row_index, csv::string_view& value, CSVError& error) const {
            value = this->try_get_sv(row_index, error);
            return !error;
        }

        bool require_valid(CSVError& error) const {
            error.clear();
            if (!frame_ || !generation_ || *generation_ != generation_value_)
                return internals::fail_static(error, CSVErrorCode::InvalidProxy,
                    "DataFrameColumn proxy is invalid after structural column mutation");
            return col_index_ < frame_->n_cols() || internals::fail_static(
                error, CSVErrorCode::IndexOutOfBounds, internals::ERROR_COLUMN_INDEX_OUT_OF_RANGE);
        }

        const DataFrame<KeyType>* frame_ = nullptr;
        DataFrame<KeyType>* mutable_frame_ = nullptr;
        size_t col_index_ = 0;
        std::shared_ptr<size_t> generation_;
        size_t generation_value_ = 0;
    };
}
