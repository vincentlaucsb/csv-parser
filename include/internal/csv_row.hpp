/** @file
 *  Defines the data type used for storing information about a CSV row
 */

#pragma once
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cmath>
#include <iterator>
#include <memory> // For CSVField
#include <limits> // For CSVField
#include <unordered_set>
#include <string>
#include <sstream>
#include <utility>
#include <vector>

#include "common.hpp"
#ifdef CSV_HAS_CXX17
#include <optional>
#endif
#ifdef CSV_HAS_CXX23
#if defined(__has_include)
#if __has_include(<expected>)
#include <expected>
#ifdef __cpp_lib_expected
#define CSV_HAS_STD_EXPECTED
#endif
#endif
#endif
#endif
#include "csv_exceptions.hpp"
#ifdef CSV_HAS_CXX20
#include <ranges>
#endif
#include "data_type.hpp"
#include "../external/classify_scalar.hpp"
#include "json_converter.hpp"
#include "raw_csv_data.hpp"

namespace csv {
    template<class... T> class CSVBinding;

    namespace internals {
        template<typename, bool> class CSVRowOutput;
        namespace parser {
            class CSVParserDriverBase;
        }
        namespace speculative {
            struct CSVRowFragment;
        }

        namespace data_frame { struct RowViewAccessor; class RowStorageBuilder; }

        // Retain the existing header variables while sharing conversion text.
        CSV_INLINE_VARIABLE const std::string ERROR_NAN =
            CSV_CONVERSION_ERROR_MESSAGES[static_cast<size_t>(CSVConversionError::NotANumber)];
        CSV_INLINE_VARIABLE const std::string ERROR_OVERFLOW =
            CSV_CONVERSION_ERROR_MESSAGES[static_cast<size_t>(CSVConversionError::Overflow)];
        CSV_INLINE_VARIABLE const std::string ERROR_FLOAT_TO_INT =
            CSV_CONVERSION_ERROR_MESSAGES[static_cast<size_t>(CSVConversionError::FloatToInt)];
        CSV_INLINE_VARIABLE const std::string ERROR_NEG_TO_UNSIGNED =
            CSV_CONVERSION_ERROR_MESSAGES[static_cast<size_t>(CSVConversionError::NegativeToUnsigned)];

        inline bool scalar_is_integer(DataType type) noexcept {
            return type >= DataType::CSV_INT8 && type <= DataType::CSV_INT64;
        }

        template<typename T>
        CSVConversionError assign_scalar(std::int64_t parsed, T& out) noexcept {
            IF_CONSTEXPR(std::is_unsigned<T>::value) {
                if (parsed < 0)
                    return CSVConversionError::NegativeToUnsigned;
            }

            // Compare in the integer domain so rounding cannot hide a range error.
            IF_CONSTEXPR(std::numeric_limits<T>::is_integer &&
                std::numeric_limits<T>::digits < std::numeric_limits<std::int64_t>::digits) {
                if (parsed < static_cast<std::int64_t>((std::numeric_limits<T>::min)())
                    || parsed > static_cast<std::int64_t>((std::numeric_limits<T>::max)()))
                    return CSVConversionError::Overflow;
            }
            out = static_cast<T>(parsed);
            return CSVConversionError::None;
        }

        template<typename T>
        typename std::enable_if<std::is_integral<T>::value, CSVConversionError>::type
        assign_scalar(double, T&) noexcept {
            return CSVConversionError::FloatToInt;
        }

        template<typename T>
        typename std::enable_if<!std::is_integral<T>::value, CSVConversionError>::type
        assign_scalar(double parsed, T& out) noexcept {
            out = static_cast<T>(parsed);
            return CSVConversionError::None;
        }

        inline CSVConversionError assign_scalar(bool parsed, bool& out) noexcept {
            out = parsed;
            return CSVConversionError::None;
        }

        template<typename Rep, typename Period>
        CSVConversionError assign_scalar(std::uint64_t parsed, std::chrono::duration<Rep, Period>& out) noexcept {
            out = std::chrono::duration_cast<std::chrono::duration<Rep, Period>>(
                std::chrono::milliseconds(parsed));
            return CSVConversionError::None;
        }

        template<typename Duration>
        CSVConversionError assign_scalar(
            std::uint64_t parsed, std::chrono::time_point<std::chrono::system_clock, Duration>& out) noexcept {
            Duration duration{};
            assign_scalar(parsed, duration);
            out = std::chrono::time_point<std::chrono::system_clock, Duration>(duration);
            return CSVConversionError::None;
        }

        // A classified bigint has no parsed payload. The long double overload preserves its cached zero.
        template<typename T>
        CSVConversionError assign_bigint(double, T&) noexcept {
            return CSVConversionError::Overflow;
        }

        inline CSVConversionError assign_bigint(double parsed, long double& out) noexcept {
            return assign_scalar(parsed, out);
        }

        template<typename T>
        CSVConversionError convert_scalar(const CSVFieldScalar& value, T& out) noexcept {
            if (scalar_is_integer(value.type))
                return assign_scalar(value.integer, out);
            if (value.type == DataType::CSV_DOUBLE)
                return assign_scalar(value.floating, out);
            if (value.type == DataType::CSV_BIGINT)
                return assign_bigint(value.floating, out);
            return CSVConversionError::NotANumber;
        }

        inline CSVConversionError convert_scalar(const CSVFieldScalar& value, bool& out) noexcept {
            return value.type == DataType::CSV_BOOL
                ? assign_scalar(value.boolean, out) : CSVConversionError::NotANumber;
        }

        template<typename Rep, typename Period>
        CSVConversionError convert_scalar(
            const CSVFieldScalar& value, std::chrono::duration<Rep, Period>& out) noexcept {
            return value.type == DataType::CSV_TIMESTAMP
                ? assign_scalar(value.timestamp, out) : CSVConversionError::NotANumber;
        }

        template<typename Duration>
        CSVConversionError convert_scalar(
            const CSVFieldScalar& value, std::chrono::time_point<std::chrono::system_clock, Duration>& out) noexcept {
            return value.type == DataType::CSV_TIMESTAMP
                ? assign_scalar(value.timestamp, out) : CSVConversionError::NotANumber;
        }

        template<typename T>
        struct CSVTypedOutput {
            T& out;
            CSVConversionError& error;

            template<classify_scalar::ScalarKind Kind, class Parsed>
            void set(Parsed parsed) const noexcept {
                error = assign_scalar(parsed, out);
            }
        };

        template<class Policy, typename T>
        CSVConversionError convert_field_span_with_policy(csv::string_view text, T& out) noexcept {
            // The classifier supplies a value only when it recognizes a scalar.
            CSVConversionError error = CSVConversionError::NotANumber;
            const auto type = classify_field_span(text, CSVTypedOutput<T>{ out, error },
                classify_scalar::policy_pack<Policy>{});
            return type == DataType::CSV_BIGINT ? assign_bigint(0, out) : error;
        }

        template<typename T>
        CSVConversionError convert_field_span(csv::string_view text, T& out) noexcept {
            return convert_field_span_with_policy<CSVNumericPolicy>(text, out);
        }

        inline CSVConversionError convert_field_span(csv::string_view text, bool& out) noexcept {
            return convert_field_span_with_policy<classify_scalar::builtin_bool_policy>(text, out);
        }

        template<typename Rep, typename Period>
        CSVConversionError convert_field_span(csv::string_view text, std::chrono::duration<Rep, Period>& out) noexcept {
            return convert_field_span_with_policy<classify_scalar::builtin_timestamp_policy>(text, out);
        }

        template<typename Duration>
        CSVConversionError convert_field_span(
            csv::string_view text, std::chrono::time_point<std::chrono::system_clock, Duration>& out) noexcept {
            return convert_field_span_with_policy<classify_scalar::builtin_timestamp_policy>(text, out);
        }

        // Applied when CSVRow exposes a field view with configured whitespace trimming.
        csv::string_view get_trimmed(csv::string_view sv, const WhitespaceMap& ws_flags) noexcept;
    }

    /**
    * @class CSVField
    * @brief Data type representing individual CSV values.
    *        CSVFields can be obtained by using CSVRow::operator[]
    *
    * Ordinary queries and conversions are logically const: they may populate a
    * private lazy cache, but preserve the field's text and interpretation.
    * Custom decimal parsing explicitly changes interpretation and is non-const.
    */
    class CSVField {
    public:
        /** Constructs a CSVField from a string_view */
        constexpr explicit CSVField(csv::string_view _sv) noexcept
            : sv(_sv.data() ? _sv : csv::string_view("")) {}

        CSVField(csv::string_view _sv, const internals::CSVFieldScalar& scalar) noexcept
            : value_(scalar), sv(_sv.data() ? _sv : csv::string_view("")) {}

        operator csv::string_view() const noexcept {
            return this->sv;
        }

        operator std::string() const {
            return std::string(this->sv);
        }

        /** Returns the value casted to the requested type, performing type checking before.
        *
        *  \par Valid options for T
        *   - std::string or csv::string_view
        *   - signed integral types (signed char, short, int, long int, long long int)
        *   - unsigned integral types (unsigned char, unsigned short, unsigned int, unsigned long long)
        *   - floating point types (float, double, long double)
        *
        *  \par Invalid conversions
        *   - Converting non-numeric values to any numeric type
        *   - Converting floating point values to integers
        *   - Converting a large integer to a smaller type that will not hold it
        *
        *  @note    This method is capable of parsing scientific E-notation.
        *           See @ref scalar_conversions for more details.
        *
        *  @throws  std::runtime_error Thrown if an invalid conversion is performed.
        *
        *  @warning Currently, conversions to floating point types are not
        *           checked for loss of precision
        *
        *  @warning Returned string views borrow the source text. Retain a row
        *           or field iterator for its parsing buffer, or request an owning
        *           std::string or numeric value.
        *
        */
#if CSV_EXCEPTIONS_ENABLED
        template<typename T = std::string> T get() const {
            T out{};
            CSVConversionError err;
            try_get(out, err);
            if (err != CSVConversionError::None) internals::throw_conversion_error(err);
            return out;
        }
#endif

#ifdef CSV_HAS_STD_EXPECTED
        /**
         * Return this field as T, preserving conversion failure as CSVConversionError.
         *
         * @return std::expected containing T on success, or CSVConversionError
         *         describing why conversion failed.
         *
         * @note Requires C++23 and a standard library that provides std::expected.
         *
         * @sa CSVConversionError
         * @sa csv_conversion_error_message()
         */
        template<typename T = std::string>
        std::expected<T, CSVConversionError> as() const {
            T out{};
            CSVConversionError err;
            try_get(out, err);
            return (err != CSVConversionError::None)
                ? std::expected<T, CSVConversionError>(std::unexpected(err))
                : std::expected<T, CSVConversionError>(out);
        }
#endif

        /** Non-throwing equivalent of get(). Applies the same type checks and conversions;
         *  returns true and writes to @p out on success, or returns false without throwing.
         *
         *  @sa get() for the full description of valid types, conversion rules, and warnings.
         *
         *  Example:
         *  @code
         *  int value;
         *  if (field.try_get(value)) {
         *      // Use value safely
         *  } else {
         *      // Handle conversion failure
         *  }
         *  @endcode
         */
        template<typename T = std::string>
        bool try_get(T& out) const noexcept {
            CSVConversionError error;
            return try_get(out, error);
        }

        /** Convert with the same rules as try_get(), retaining the failure reason.
         *  On failure, out is unchanged and error identifies the conversion failure.
         */
        template<typename T>
        bool try_get(T& out, CSVConversionError& error) const noexcept {
            error = check_convert(out);
            return error == CSVConversionError::None;
        }

#ifdef CSV_HAS_CXX17
        /** @anchor CSVField_optional_conversion
         *  Convert this field to std::optional<T>, returning std::nullopt when conversion fails.
         *
         *  This is a value-returning wrapper around try_get(), useful for C++17
         *  callers that want non-throwing conversion without an output parameter.
         *
         *  @note Requires C++17 or later.
         */
        template<typename T>
        operator std::optional<T>() const {
            T out{};
            return try_get(out) ? std::optional<T>(out) : std::nullopt;
        }
#endif

        /** Parse a hexadecimal value, returning false if the value is not hex.
         *  @tparam T An integral type (int, long, long long, etc.)
         */
        template<typename T = long long>
        bool try_parse_hex(T& parsedValue) const {
            static_assert(std::is_integral<T>::value,
                "try_parse_hex only works with integral types (int, long, long long, etc.)");

            return classify_scalar::parse_hex(this->sv.data(), this->sv.data() + this->sv.size(), parsedValue);
        }

        /** Attempts to parse a decimal (or integer) value using the given symbol,
         *  returning `true` if the value is numeric.
         *
         *  @note This method also updates this field's type
         *
         */
        bool try_parse_decimal(long double& dVal, const char decimalSymbol = '.');

        /** Parse this field as Unix milliseconds.
         *
         *  Timestamp-classified values return their parsed epoch value. Integral
         *  values are treated as already being Unix milliseconds.
         */
        bool try_parse_timestamp(std::uint64_t& out) const noexcept;

        /** Parse this field as Unix milliseconds in a 64-bit unsigned integer. */
#ifdef DOXYGEN_SHOULD_SKIP_THIS
        template<typename T>
        bool try_parse_timestamp(T& out) const noexcept;
#else
        template<typename T>
        internals::enable_if_t<
            std::is_integral<T>::value && std::is_unsigned<T>::value && !std::is_same<T, bool>::value
            && (sizeof(T) >= sizeof(std::uint64_t)),
            bool
        >
        try_parse_timestamp(T& out) const noexcept {
            std::uint64_t milliseconds = 0;
            if (!this->try_parse_timestamp(milliseconds))
                return false;

            out = static_cast<T>(milliseconds);
            return true;
        }
#endif

        /** Parse this field as a timestamp duration since the Unix epoch. */
        template<typename Rep, typename Period>
        bool try_parse_timestamp(std::chrono::duration<Rep, Period>& out) const noexcept {
            std::uint64_t milliseconds = 0;
            if (!this->try_parse_timestamp(milliseconds))
                return false;

            out = std::chrono::duration_cast<std::chrono::duration<Rep, Period>>(
                std::chrono::milliseconds(milliseconds));
            return true;
        }

        /** Parse this field as a std::chrono::system_clock time point. */
        template<typename Duration>
        bool try_parse_timestamp(std::chrono::time_point<std::chrono::system_clock, Duration>& out) const noexcept {
            std::uint64_t milliseconds = 0;
            if (!this->try_parse_timestamp(milliseconds))
                return false;

            out = std::chrono::time_point<std::chrono::system_clock, Duration>(
                std::chrono::duration_cast<Duration>(std::chrono::milliseconds(milliseconds)));
            return true;
        }

        /** Compares the contents of this field to a numeric value. If this
         *  field does not contain a numeric value, then all comparisons return
         *  false.
         *
         *  @note    Floating point values are considered equal if they are within
         *           `0.000001` of each other.
         *
         *  @warning Multiple numeric comparisons involving the same field can
         *           be done more efficiently by calling the CSVField::get<>() method.
         *
         *  @sa      csv::CSVField::operator==(const char * other)
         *  @sa      csv::CSVField::operator==(csv::string_view other)
         */
        template<typename T>
        inline bool operator==(T other) const noexcept
        {
            static_assert(std::is_arithmetic<T>::value,
                "T should be a numeric value.");

            this->get_value();
            if (value_.type < DataType::CSV_INT8 || value_.type > DataType::CSV_DOUBLE || value_.type == DataType::CSV_BIGINT) {
                return false;
            }

            return internals::is_equal(this->numeric_value_as_long_double(), static_cast<long double>(other), 0.000001L);
        }

        /** Return a string view over the field's contents */
        CONSTEXPR csv::string_view get_sv() const noexcept { return this->sv; }

        /** Returns true if field is an empty string or string of whitespace characters */
        inline bool is_null() const noexcept { return type() == DataType::CSV_NULL; }

        /** Returns true if field is a non-numeric, non-empty string */
        inline bool is_str() const noexcept { return type() == DataType::CSV_STRING; }

        /** Returns true if field is an integer or float */
        inline bool is_num() const noexcept {
            return type() >= DataType::CSV_INT8 && type() <= DataType::CSV_DOUBLE;
        }

        /** Returns true if field is an integer */
        inline bool is_int() const noexcept {
            return (type() >= DataType::CSV_INT8) && (type() <= DataType::CSV_INT64);
        }

        /** Returns true if field is a floating point value */
        inline bool is_float() const noexcept { return type() == DataType::CSV_DOUBLE; }

        /** Returns true if field is a boolean value */
        inline bool is_bool() const noexcept { return type() == DataType::CSV_BOOL; }

        /** Returns true if field is a timestamp value */
        inline bool is_timestamp() const noexcept { return type() == DataType::CSV_TIMESTAMP; }

        /** Return the type of the underlying CSV data */
        inline DataType type() const noexcept {
            this->get_value();
            return value_.type;
        }

    private:
        mutable internals::CSVFieldScalar value_; /**< Cached classification and parsed value. */
        csv::string_view sv = ""; /**< A pointer to this field's text */

        bool stores_integral() const noexcept {
            return internals::scalar_is_integer(value_.type);
        }

        long double numeric_value_as_long_double() const noexcept {
            return stores_integral() ? static_cast<long double>(value_.integer) : value_.floating;
        }

        /** Shared validation + conversion kernel used by get(), try_get(), and as().
         *  Assigns to @p out and returns CSVConversionError::None on success.
         */
        CSVConversionError check_convert(std::string& out) const noexcept {
            out.assign(this->sv.data(), this->sv.size());
            return CSVConversionError::None;
        }

        CSVConversionError check_convert(csv::string_view& out) const noexcept {
            out = this->sv;
            return CSVConversionError::None;
        }

        template<typename T>
        CSVConversionError check_convert(T& out) const noexcept {
            this->get_value();
            return internals::convert_scalar(value_, out);
        }

        /** Check to see if value has been cached previously before evaluating. */
        inline void get_value() const noexcept {
            if (value_.type == DataType::UNKNOWN) {
                value_.type = internals::classify_field_span<internals::CSVFieldScalar&>(sv, value_);
            }
        }
    };

    /** Data structure for representing CSV rows */
    class CSVRow {
    public:
        template<class...> friend class CSVBinding;
        template<typename, bool> friend class internals::CSVRowOutput;
        friend struct internals::data_frame::RowViewAccessor;
        friend internals::parser::CSVParserDriverBase;
        friend struct internals::speculative::CSVRowFragment;

        CSVRow() = default;
        
        /** Indicates whether row is empty or not */
        CONSTEXPR bool empty() const noexcept { return this->size() == 0; }

        /** Return the number of fields in this row */
        CONSTEXPR size_t size() const noexcept { return row_length; }

        /** Return the absolute byte offset where this row starts in the source. */
        size_t byte_offset() const noexcept {
            return this->data ? this->data->source_start + this->data_start : 0;
        }

        /** @name Value Retrieval */
        ///@{
        /** Checked field retrieval. Inspect error before using the returned field.
         *  The field's view remains valid only while this row's storage is alive.
         */
        CSVField try_field(size_t index, CSVError& error) const;
        CSVField try_field(csv::string_view name, CSVError& error) const;

#if CSV_EXCEPTIONS_ENABLED
        /** Return the field at @p n. Throws std::runtime_error if the index is out of bounds. */
        CSVField operator[](size_t n) const;
        /** Return the field named @p col_name. Throws std::runtime_error if the name is absent. */
        CSVField operator[](csv::string_view col_name) const;
#endif
#if !CSV_EXCEPTIONS_ENABLED
        /** Serialize all named fields. */
        inline std::string to_json() const {
            const auto* converter = this->get_json_converter();
            return converter ? converter->row_to_json<true>(this->size(),
                [this](size_t i) { return this->get_field(i); }) : "{}";
        }
        /** Serialize all named fields as an array. */
        inline std::string to_json_array() const {
            const auto* converter = this->get_json_converter();
            return converter ? converter->row_to_json<false>(this->size(),
                [this](size_t i) { return this->get_field(i); }) : "[]";
        }
#endif
        /** Serialize a subset, reporting unknown column names. */
        inline std::string try_to_json(const std::vector<std::string>& subset, CSVError& error) const {
            error.clear();
            const auto* converter = this->get_json_converter();
            return converter ? converter->try_row_to_json<true>(this->size(),
                [this](size_t i) { return this->get_field(i); }, subset, error) : "{}";
        }
        inline std::string try_to_json_array(const std::vector<std::string>& subset, CSVError& error) const {
            error.clear();
            const auto* converter = this->get_json_converter();
            return converter ? converter->try_row_to_json<false>(this->size(),
                [this](size_t i) { return this->get_field(i); }, subset, error) : "[]";
        }
#if CSV_EXCEPTIONS_ENABLED
        inline std::string to_json(const std::vector<std::string>& subset = {}) const {
            return internals::checked_call([&](CSVError& error) { return try_to_json(subset, error); });
        }
        inline std::string to_json_array(const std::vector<std::string>& subset = {}) const {
            return internals::checked_call([&](CSVError& error) { return try_to_json_array(subset, error); });
        }
#endif

        /** Retrieve this row's associated column names */
        const std::vector<std::string>& get_col_names() const {
            return this->data->col_names->get_col_names();
        }

        /** Internal accessor for preserving resolved column-name lookup policy across helper types. */
        internals::ConstColNamesPtr col_names_ptr() const noexcept {
            return this->data->col_names;
        }

        /** Convert this CSVRow into an unordered map.
         *  The keys are the column names and the values are the corresponding field values.
         */
#if CSV_EXCEPTIONS_ENABLED
        std::unordered_map<std::string, std::string> to_unordered_map() const;

        /** Convert a selected subset of columns into an unordered map. */
        std::unordered_map<std::string, std::string> to_unordered_map(
            const std::vector<std::string>& subset
        ) const;
#endif

#ifdef CSV_HAS_CXX20
        /** Convert this CSVRow into a std::ranges::input_range of string_views.
         *
         *  @note Requires C++20 or later.
         */
        auto to_sv_range() const {
            return std::views::iota(size_t{0}, this->size())
                | std::views::transform([this](size_t i) { return this->get_field(i); });
        }
#endif

        /** Convert this row into a `std::vector<std::string>`.
         *
         * This conversion is primarily intended for write-side workflows, such as
         * reordering or selecting columns before forwarding the row to `CSVWriter`.
         *
         * @note This is less efficient than indexed access via `operator[]` because
         *       it materializes all fields as owning strings.
         */
        operator std::vector<std::string>() const;

        /** Original byte count including CSV syntax and embedded line breaks,
         *  excluding the record terminator. Synthesized rows return zero.
         */
        size_t raw_length() const noexcept { return raw_length_; }
        ///@}

        /** Iterator producing short-lived CSVField values with independent lazy
         *  conversion caches. Use `const auto& field` or `auto field` in field loops.
         *  Returned fields borrow their text; retain a row or iterator for that chunk.
         *  Iterators retain their original row span even if the source row is reused.
         *
         *  The legacy category is input_iterator_tag because C++11 forward iterators
         *  require references. C++20 iterator_concept supports random access, including
         *  standard reverse adaptors. Navigation never materializes a field wrapper.
         */
        class iterator {
        public:
            /** Temporary arrow proxy owning a field value, without a heap allocation.
             *  Its field borrows the same chunk storage as a dereferenced field.
             */
            class pointer {
            public:
                explicit pointer(const CSVField& field) noexcept;
                CSVField* operator->() noexcept;
                const CSVField* operator->() const noexcept;

            private:
                CSVField field_;
            };

#ifndef DOXYGEN_SHOULD_SKIP_THIS
            using value_type = CSVField;
            using difference_type = std::ptrdiff_t;
            using reference = CSVField;
            using iterator_category = std::input_iterator_tag;
#ifdef CSV_HAS_CXX20
            using iterator_concept = std::random_access_iterator_tag;
#endif
#endif
            iterator() = default;
            iterator(const CSVRow* row, difference_type index) noexcept;

            reference operator*() const;
            pointer operator->() const;
            reference operator[](difference_type n) const;

            iterator operator++(int) noexcept;
            iterator& operator++() noexcept;
            iterator operator--(int) noexcept;
            iterator& operator--() noexcept;
            iterator operator+(difference_type n) const noexcept;
            iterator operator-(difference_type n) const noexcept;
            iterator& operator+=(difference_type n) noexcept;
            iterator& operator-=(difference_type n) noexcept;
            difference_type operator-(const iterator& other) const noexcept;
            friend iterator operator+(difference_type n, const iterator& it) noexcept;

            bool operator==(const iterator& other) const noexcept;
            bool operator!=(const iterator& other) const noexcept;
            bool operator<(const iterator& other) const noexcept;
            bool operator>(const iterator& other) const noexcept;
            bool operator<=(const iterator& other) const noexcept;
            bool operator>=(const iterator& other) const noexcept;

        private:
            internals::RawCSVDataPtr data_;
            size_t data_start_ = 0;
            const char* fields_start_ = nullptr;
            size_t row_length_ = 0;
            difference_type index_ = 0;
        };

        /** Reverse field-value iterator available since C++11. Uses the same
         *  temporary-field semantics as iterator, without a persistent field cache.
         *  Use this type in C++11-17: legacy std::reverse_iterator requires references.
         */
        class reverse_iterator {
        public:
#ifndef DOXYGEN_SHOULD_SKIP_THIS
            using value_type = iterator::value_type;
            using difference_type = iterator::difference_type;
            using pointer = iterator::pointer;
            using reference = iterator::reference;
            using iterator_category = std::input_iterator_tag;
#ifdef CSV_HAS_CXX20
            using iterator_concept = std::random_access_iterator_tag;
#endif
#endif
            reverse_iterator() = default;
            explicit reverse_iterator(iterator base) noexcept;

            reference operator*() const;
            pointer operator->() const;
            reference operator[](difference_type n) const;

            reverse_iterator operator++(int) noexcept;
            reverse_iterator& operator++() noexcept;
            reverse_iterator operator--(int) noexcept;
            reverse_iterator& operator--() noexcept;
            reverse_iterator operator+(difference_type n) const noexcept;
            reverse_iterator operator-(difference_type n) const noexcept;
            reverse_iterator& operator+=(difference_type n) noexcept;
            reverse_iterator& operator-=(difference_type n) noexcept;
            difference_type operator-(const reverse_iterator& other) const noexcept;
            friend reverse_iterator operator+(difference_type n, const reverse_iterator& it) noexcept;

            bool operator==(const reverse_iterator& other) const noexcept;
            bool operator!=(const reverse_iterator& other) const noexcept;
            bool operator<(const reverse_iterator& other) const noexcept;
            bool operator>(const reverse_iterator& other) const noexcept;
            bool operator<=(const reverse_iterator& other) const noexcept;
            bool operator>=(const reverse_iterator& other) const noexcept;

            /** The forward iterator one past the field this iterator produces. */
            iterator base() const noexcept;

        private:
            iterator base_;
        };

        /** Materialize named values; unknown names or absent header positions report an error. */
        std::unordered_map<std::string, std::string> try_to_unordered_map(CSVError& error) const;
        std::unordered_map<std::string, std::string> try_to_unordered_map(
            CSVError& error, const std::vector<std::string>& subset) const;

        /** @name Iterators
         *  @brief Iteration produces field values with independent conversion caches.
         */
         ///@{
        iterator begin() const noexcept;
        iterator end() const noexcept;
        reverse_iterator rbegin() const noexcept;
        reverse_iterator rend() const noexcept;
        ///@}

    private:
        std::unordered_map<std::string, std::string> to_unordered_map_impl(
            const std::vector<std::string>* subset, CSVError& error) const;

        friend class CSVReader;
        friend class CSVRowView;
        friend class internals::data_frame::RowStorageBuilder;

        CSVRow(const internals::RawCSVDataPtr& block, size_t start, const char* record,
            size_t count, size_t length)
            : data(block), data_start(start), fields_start(record),
              row_length(static_cast<std::uint32_t>(count)), raw_length_(static_cast<std::uint32_t>(length)) {}

        CSV_FORCE_INLINE csv::string_view get_field(size_t index) const {
            CSV_DEBUG_ASSERT(index < size());
            return internals::Packed::field(fields_start, row_length, index);
        }

        CSVField make_field(size_t index) const;

        const internals::JsonConverter* get_json_converter() const {
            if (this->data.get() == nullptr) {
                return nullptr;
            }

            return &this->data->json_converter.get_or_create([this]() {
                const std::vector<std::string> columns = this->data->col_names
                    ? this->data->col_names->get_col_names()
                    : std::vector<std::string>();
                return std::make_shared<internals::JsonConverter>(columns);
            });
        }

        internals::RawCSVDataPtr data;

        size_t data_start = 0;
        const char* fields_start = nullptr;
        std::uint32_t row_length = 0;
        std::uint32_t raw_length_ = 0;
    };

#ifdef _MSC_VER
#pragma region CSVField::get Specializations
#endif
#if CSV_EXCEPTIONS_ENABLED
    /** Retrieve this field's original string */
    template<>
    inline std::string CSVField::get<std::string>() const {
        return std::string(this->sv);
    }

    /** Retrieve a view over this field's string
     *
     *  @warning The source text must outlive the returned view. A retained row
     *           or field iterator keeps its parsing buffer alive.
     */
    template<>
    CONSTEXPR_14 csv::string_view CSVField::get<csv::string_view>() const {
        return this->sv;
    }

    /** Retrieve this field's value as a long double */
    template<>
    inline long double CSVField::get<long double>() const {
        if (!is_num())
            internals::throw_conversion_error(CSVConversionError::NotANumber);

        return this->numeric_value_as_long_double();
    }

#endif

    // Preserve the existing constexpr view-retrieval API.
    template<>
    CONSTEXPR_14 bool CSVField::try_get<csv::string_view>(csv::string_view& out) const noexcept {
        out = this->sv;
        return true;
    }
#ifdef _MSC_VER
#pragma endregion CSVField::get Specializations
#endif

    /** Compares the contents of this field to a string */
    template<>
    CONSTEXPR bool CSVField::operator==(const char * other) const noexcept
    {
        return this->sv == other;
    }

    /** Compares the contents of this field to a string */
    template<>
    CONSTEXPR bool CSVField::operator==(csv::string_view other) const noexcept
    {
        return this->sv == other;
    }

    namespace internals {
        template<class Callback> class RowVisitor;
        struct CallbackSpan { std::uint32_t source, length; };
    }

    /** A borrowed row of decoded text, valid only during its callback.
     *  Copies, iterators and field views do not extend that lifetime.
     *  Copy text into a string before returning if you need to retain it.
     */
    class CSVRowView {
    public:
        using value_type = csv::string_view;

        size_t size() const noexcept { return width_; }
        bool empty() const noexcept { return width_ == 0; }

        /** Unchecked access. Requires index < size(). */
        CSV_FORCE_INLINE value_type operator[](size_t index) const noexcept {
            CSV_DEBUG_ASSERT(index < width_);
            if (fields_) return fields_[index];
            if (packed_) return packed_->get_field(index);
            const auto span = spans_[index];
            return value_type(bases_[span.source >> 31] + (span.source & 0x7fffffffU), span.length);
        }

        /** Checked access. Inspect error to distinguish an absent field
         *  from an empty one. Name lookup uses the configured header policy.
         */
        value_type try_field(size_t index, CSVError& error) const;
        value_type try_field(csv::string_view name, CSVError& error) const;

        /** Returns false for an absent field or a failed conversion. */
        template<typename T>
        bool try_get(size_t index, T& value) const {
            return index < width_ && CSVField((*this)[index]).try_get(value);
        }

        /** Absolute byte offset in the source, including any leading BOM. */
        size_t byte_offset() const noexcept { return offset_; }
        /** Original byte length including syntax, excluding the terminator. */
        size_t raw_length() const noexcept { return length_; }

        class const_iterator {
        public:
            using iterator_category = std::input_iterator_tag;
            using value_type = csv::string_view;
            using difference_type = std::ptrdiff_t;
            using reference = value_type;
            using pointer = void;

            const_iterator() = default;
            value_type operator*() const noexcept { return (*row_)[index_]; }
            const_iterator& operator++() noexcept { ++index_; return *this; }
            const_iterator operator++(int) noexcept { auto old = *this; ++*this; return old; }
            bool operator==(const const_iterator& other) const noexcept {
                return row_ == other.row_ && index_ == other.index_;
            }
            bool operator!=(const const_iterator& other) const noexcept { return !(*this == other); }

        private:
            friend class CSVRowView;
            const_iterator(const CSVRowView* row, size_t index) : row_(row), index_(index) {}
            const CSVRowView* row_ = nullptr;
            size_t index_ = 0;
        };

        const_iterator begin() const noexcept { return const_iterator(this, 0); }
        const_iterator end() const noexcept { return const_iterator(this, width_); }

    private:
        template<class> friend class internals::RowVisitor;
        CSVRowView(const value_type* fields, const CSVRow* packed, const internals::ColNames* names,
            size_t width, size_t offset, size_t length) noexcept
            : fields_(fields), packed_(packed), names_(names), width_(width), offset_(offset), length_(length) {}

        CSVRowView(const internals::CallbackSpan* spans, const char* const* bases,
            const internals::ColNames* names, size_t width, size_t offset, size_t length) noexcept
            : fields_(nullptr), packed_(nullptr), names_(names), width_(width), offset_(offset),
              length_(length), spans_(spans), bases_(bases) {}

        const value_type* fields_;
        const CSVRow* packed_;
        const internals::ColNames* names_;
        size_t width_, offset_, length_;
        const internals::CallbackSpan* spans_ = nullptr;
        const char* const* bases_ = nullptr;
    };
}
