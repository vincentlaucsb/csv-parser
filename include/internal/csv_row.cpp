/** @file
 *  Defines the data type used for storing information about a CSV row
 */

#include <cassert>
#include <functional>
#include "csv_row.hpp"
#include "csv_exceptions.hpp"

namespace csv {
    namespace internals {
        csv::string_view get_trimmed(csv::string_view sv, const WhitespaceMap& ws_flags) noexcept
        {
            // Lazy trim only when requested
            size_t start = 0;
            while (start < sv.size() && ws_flags[sv[start] + CHAR_OFFSET]) {
                ++start;
            }

            size_t end = sv.size();
            while (end > start && ws_flags[sv[end - 1] + CHAR_OFFSET]) {
                --end;
            }

            return sv.substr(start, end - start);
        }
    }

#if CSV_EXCEPTIONS_ENABLED
    CSVField CSVRow::operator[](size_t n) const {
        if (n >= this->size()) throw std::runtime_error(internals::CSV_ERROR_INDEX_OUT_OF_BOUNDS);
        return this->make_field(n, this->data);
    }
#endif

#if CSV_EXCEPTIONS_ENABLED
    CSVField CSVRow::operator[](csv::string_view col_name) const {
        auto & col_names = this->data->col_names;
        auto col_pos = col_names->index_of(col_name);
        if (col_pos > -1) {
            return this->operator[](col_pos);
        }

        internals::throw_column_not_found(col_name);
    }
#endif
    CSVField CSVRow::try_field(size_t index, CSVError& error) const {
        error.clear();
        if (index >= size()) {
            internals::fail_static(error, CSVErrorCode::IndexOutOfBounds, internals::CSV_ERROR_INDEX_OUT_OF_BOUNDS);
            return CSVField(csv::string_view());
        }
        return make_field(index, data);
    }

    CSVField CSVRow::try_field(csv::string_view name, CSVError& error) const {
        error.clear();
        const int index = data && data->col_names ? data->col_names->index_of(name) : CSV_NOT_FOUND;
        if (index == CSV_NOT_FOUND) {
            internals::fail(error, CSVErrorCode::ColumnNotFound,
                internals::make_prefixed_message(internals::ERROR_COLUMN_NOT_FOUND, name));
            return CSVField(csv::string_view());
        }
        return try_field(static_cast<size_t>(index), error);
    }

    CSVRow::operator std::vector<std::string>() const {
        std::vector<std::string> ret;
        for (size_t i = 0; i < size(); i++)
            ret.push_back(std::string(this->get_field(i)));

        return ret;
    }

    csv::string_view CSVRow::raw_str() const noexcept {
        if (!data) return csv::string_view();
        const csv::string_view full = data->data;
        if (data_start >= full.size()) return csv::string_view();

        if (data_end != (std::numeric_limits<size_t>::max)()
            && data_end >= data_start
            && data_end <= full.size()) {
            return full.substr(data_start, data_end - data_start);
        }

        const size_t end = full.find('\n', data_start);
        const size_t len = (end == csv::string_view::npos)
            ? (full.size() - data_start)
            : (end - data_start);
        return full.substr(data_start, len);
    }

    std::unordered_map<std::string, std::string> CSVRow::try_to_unordered_map(CSVError& error) const {
        return to_unordered_map_impl(nullptr, error);
    }

    std::unordered_map<std::string, std::string> CSVRow::try_to_unordered_map(
        CSVError& error, const std::vector<std::string>& subset) const {
        return to_unordered_map_impl(&subset, error);
    }

    std::unordered_map<std::string, std::string> CSVRow::to_unordered_map_impl(
        const std::vector<std::string>* subset, CSVError& error) const {
        error.clear();
        std::unordered_map<std::string, std::string> out;
        if (!subset) {
            if (!data || !data->col_names) return out;
            const auto& names = get_col_names();
            if (names.size() < size()) {
                internals::fail_static(error, CSVErrorCode::IndexOutOfBounds, internals::ERROR_COLUMN_INDEX_OUT_OF_BOUNDS);
                return out;
            }
            out.reserve(size());
            for (size_t i = 0; i < size(); ++i) out[names[i]] = std::string(get_field(i));
        } else {
            out.reserve(subset->size());
            for (const auto& name : *subset) {
                auto field = try_field(name, error);
                if (error) return out;
                out[name] = std::string(field.get_sv());
            }
        }
        return out;
    }

#if CSV_EXCEPTIONS_ENABLED
    std::unordered_map<std::string, std::string> CSVRow::to_unordered_map() const {
        CSVError error;
        auto out = try_to_unordered_map(error);
        if (error) throw std::out_of_range(std::string(error.context));
        return out;
    }

    std::unordered_map<std::string, std::string> CSVRow::to_unordered_map(
        const std::vector<std::string>& subset) const {
        CSVError error;
        auto out = try_to_unordered_map(error, subset);
        internals::throw_error(error);
        return out;
    }
#endif

    csv::string_view CSVRow::get_field(size_t index) const
    {
        return this->get_field_impl(index, this->data);
    }

    csv::string_view CSVRow::get_field_safe(size_t index, internals::RawCSVDataPtr _data) const
    {
        return this->get_field_impl(index, _data);
    }

    CSVField CSVRow::make_field(size_t index, const internals::RawCSVDataPtr& _data) const
    {
        const csv::string_view field = this->get_field_impl(index, _data);
        const size_t field_index = this->fields_start + index;
        if (_data->has_field_scalars() && field_index < _data->field_scalars.size()) {
            return CSVField(field, _data->field_scalars[field_index]);
        }

        return CSVField(field);
    }

    bool CSVField::try_parse_decimal(long double& dVal, const char decimalSymbol) {
        // If field has already been parsed to empty, no need to do it aagin:
        if (this->value_.type == DataType::CSV_NULL)
                    return false;

        if (this->value_.type == DataType::UNKNOWN)
            this->get_value();

        if (this->value_.type == DataType::CSV_NULL)
            return false;

        if (this->value_.type == DataType::CSV_STRING || this->value_.type == DataType::CSV_DOUBLE) {
            double parsed_value = 0;
            if (!classify_scalar::parse_float(this->sv.data(), this->sv.data() + this->sv.size(), parsed_value, decimalSymbol)) {
                if (this->value_.type == DataType::CSV_DOUBLE)
                    this->value_.type = DataType::CSV_STRING;
                return false;
            }

            this->value_.floating = parsed_value;
            this->value_.type = DataType::CSV_DOUBLE;
        }

        // Integral types are not affected by decimalSymbol and need not be parsed again

        // Either we already had an integral type before, or we we just got any numeric type now.
        if (this->value_.type >= DataType::CSV_INT8 && this->value_.type <= DataType::CSV_DOUBLE) {
            dVal = this->numeric_value_as_long_double();
            return true;
        }

        // CSV_NULL or CSV_STRING, not numeric
        return false;
    }

    bool CSVField::try_parse_timestamp(std::uint64_t& out) const noexcept {
        if (this->value_.type == DataType::UNKNOWN)
            this->get_value();

        if (this->value_.type == DataType::CSV_TIMESTAMP) {
            out = this->value_.timestamp;
            return true;
        }

        if (this->stores_integral() && this->value_.integer >= 0) {
            out = static_cast<std::uint64_t>(this->value_.integer);
            return true;
        }

        return false;
    }

#ifdef _MSC_VER
#pragma region CSVRow Iterator
#endif
    CSVRow::iterator CSVRow::begin() const noexcept {
        return iterator(this, 0);
    }

    CSVRow::iterator CSVRow::end() const noexcept {
        return iterator(this, static_cast<iterator::difference_type>(this->size()));
    }

    CSVRow::reverse_iterator CSVRow::rbegin() const noexcept {
        return reverse_iterator(this->end());
    }

    CSVRow::reverse_iterator CSVRow::rend() const noexcept {
        return reverse_iterator(this->begin());
    }

    CSVRow::iterator::pointer::pointer(const CSVField& field) noexcept
        : field_(field) {}

    CSVField* CSVRow::iterator::pointer::operator->() noexcept {
        return &this->field_;
    }

    const CSVField* CSVRow::iterator::pointer::operator->() const noexcept {
        return &this->field_;
    }

    CSV_NON_NULL(2)
    CSVRow::iterator::iterator(const CSVRow* row, difference_type index) noexcept
        : data_(row->data), data_start_(row->data_start),
          fields_start_(row->fields_start), row_length_(row->row_length), index_(index) {}

    CSVRow::iterator::reference CSVRow::iterator::operator*() const {
        // Reuse row decoding, trimming and eager-scalar handling with an immutable
        // span snapshot. Never consult the source CSVRow: readers reuse that object.
        const CSVRow snapshot(this->data_, this->data_start_, this->fields_start_, this->row_length_);
        return snapshot.make_field(static_cast<size_t>(this->index_), this->data_);
    }

    CSVRow::iterator::pointer CSVRow::iterator::operator->() const {
        return pointer(**this);
    }

    CSVRow::iterator::reference CSVRow::iterator::operator[](difference_type n) const {
        return *(*this + n);
    }

    CSVRow::iterator& CSVRow::iterator::operator++() noexcept {
        return *this += 1;
    }

    CSVRow::iterator CSVRow::iterator::operator++(int) noexcept {
        iterator previous = *this;
        ++(*this);
        return previous;
    }

    CSVRow::iterator& CSVRow::iterator::operator--() noexcept {
        return *this -= 1;
    }

    CSVRow::iterator CSVRow::iterator::operator--(int) noexcept {
        iterator previous = *this;
        --(*this);
        return previous;
    }

    CSVRow::iterator CSVRow::iterator::operator+(difference_type n) const noexcept {
        iterator result = *this;
        result += n;
        return result;
    }

    CSVRow::iterator& CSVRow::iterator::operator+=(difference_type n) noexcept {
        this->index_ += n;
        return *this;
    }

    CSVRow::iterator CSVRow::iterator::operator-(difference_type n) const noexcept {
        iterator result = *this;
        result -= n;
        return result;
    }

    CSVRow::iterator& CSVRow::iterator::operator-=(difference_type n) noexcept {
        this->index_ -= n;
        return *this;
    }

    CSVRow::iterator::difference_type CSVRow::iterator::operator-(const iterator& other) const noexcept {
        return this->index_ - other.index_;
    }

    CSVRow::iterator operator+(CSVRow::iterator::difference_type n, const CSVRow::iterator& it) noexcept {
        return it + n;
    }

    bool CSVRow::iterator::operator==(const iterator& other) const noexcept {
        return this->data_ == other.data_ && this->data_start_ == other.data_start_
            && this->fields_start_ == other.fields_start_ && this->row_length_ == other.row_length_
            && this->index_ == other.index_;
    }

    bool CSVRow::iterator::operator!=(const iterator& other) const noexcept {
        return !(*this == other);
    }

    bool CSVRow::iterator::operator<(const iterator& other) const noexcept {
        return this->index_ < other.index_;
    }

    bool CSVRow::iterator::operator>(const iterator& other) const noexcept {
        return other < *this;
    }

    bool CSVRow::iterator::operator<=(const iterator& other) const noexcept {
        return !(other < *this);
    }

    bool CSVRow::iterator::operator>=(const iterator& other) const noexcept {
        return !(*this < other);
    }

    CSVRow::reverse_iterator::reverse_iterator(iterator base) noexcept
        : base_(std::move(base)) {}

    CSVRow::reverse_iterator::reference CSVRow::reverse_iterator::operator*() const {
        return this->base_[-1];
    }

    CSVRow::reverse_iterator::pointer CSVRow::reverse_iterator::operator->() const {
        return pointer(**this);
    }

    CSVRow::reverse_iterator::reference CSVRow::reverse_iterator::operator[](difference_type n) const {
        return *(*this + n);
    }

    CSVRow::reverse_iterator& CSVRow::reverse_iterator::operator++() noexcept {
        return *this += 1;
    }

    CSVRow::reverse_iterator CSVRow::reverse_iterator::operator++(int) noexcept {
        reverse_iterator previous = *this;
        ++(*this);
        return previous;
    }

    CSVRow::reverse_iterator& CSVRow::reverse_iterator::operator--() noexcept {
        return *this -= 1;
    }

    CSVRow::reverse_iterator CSVRow::reverse_iterator::operator--(int) noexcept {
        reverse_iterator previous = *this;
        --(*this);
        return previous;
    }

    CSVRow::reverse_iterator CSVRow::reverse_iterator::operator+(difference_type n) const noexcept {
        return reverse_iterator(this->base_ - n);
    }

    CSVRow::reverse_iterator& CSVRow::reverse_iterator::operator+=(difference_type n) noexcept {
        this->base_ -= n;
        return *this;
    }

    CSVRow::reverse_iterator CSVRow::reverse_iterator::operator-(difference_type n) const noexcept {
        return reverse_iterator(this->base_ + n);
    }

    CSVRow::reverse_iterator& CSVRow::reverse_iterator::operator-=(difference_type n) noexcept {
        this->base_ += n;
        return *this;
    }

    CSVRow::reverse_iterator::difference_type
    CSVRow::reverse_iterator::operator-(const reverse_iterator& other) const noexcept {
        return other.base_ - this->base_;
    }

    CSVRow::reverse_iterator operator+(
        CSVRow::reverse_iterator::difference_type n, const CSVRow::reverse_iterator& it) noexcept {
        return it + n;
    }

    bool CSVRow::reverse_iterator::operator==(const reverse_iterator& other) const noexcept {
        return this->base_ == other.base_;
    }

    bool CSVRow::reverse_iterator::operator!=(const reverse_iterator& other) const noexcept {
        return !(*this == other);
    }

    bool CSVRow::reverse_iterator::operator<(const reverse_iterator& other) const noexcept {
        return other.base_ < this->base_;
    }

    bool CSVRow::reverse_iterator::operator>(const reverse_iterator& other) const noexcept {
        return other < *this;
    }

    bool CSVRow::reverse_iterator::operator<=(const reverse_iterator& other) const noexcept {
        return !(other < *this);
    }

    bool CSVRow::reverse_iterator::operator>=(const reverse_iterator& other) const noexcept {
        return !(*this < other);
    }

    CSVRow::iterator CSVRow::reverse_iterator::base() const noexcept {
        return this->base_;
    }
#ifdef _MSC_VER
#pragma endregion CSVRow Iterator
#endif
}
