/** @file
  *  A standalone header file for writing delimiter-separated files
  */

#pragma once
#include "common.hpp"
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#ifdef CSV_HAS_CXX20
#include <ranges>
#endif
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <type_traits>
#include <vector>

#include "simd/scan.hpp"
#include "reflection/visitation.hpp"
#include "csv_exceptions.hpp"
#include "data_frame/fwd.hpp"

namespace csv {
namespace internals {
    CSV_INLINE_VARIABLE int DECIMAL_PLACES = 5;

        /** Compute 10 to the power of an integral exponent. */
        // CSV_CONST permits caching results by argument value. A reference
        // would key on the address of a changing digit counter under GCC.
        CSV_CONST CONSTEXPR_14
        long double pow10(int n) noexcept {
            const long double multiplicand = n > 0 ? 10 : 0.1;
            const int iterations = n > 0 ? n : -n;
            long double result = 1;

            for (int i = 0; i < iterations; i++) {
                result *= multiplicand;
            }

            return result;
        }

        /** Calculate the absolute value of a number. */
        template<typename T = int>
        inline T csv_abs(T x) {
            using std::abs;
            return abs(x);
        }

        /** to_string() for unsigned integers */
        template<typename T,
            csv::enable_if_t<std::is_unsigned<T>::value, int> = 0>
        inline std::string to_string(T value) {
            std::string digits_reverse = "";
            if (value == 0) return "0";

            for (; value > 0; value /= 10)
                digits_reverse += (char)('0' + (value % 10));

            return std::string(digits_reverse.rbegin(), digits_reverse.rend());
        }

        /** to_string() for signed integers */
        template<
            typename T,
            csv::enable_if_t<std::is_integral<T>::value && std::is_signed<T>::value, int> = 0
        >
        inline std::string to_string(T value) {
            return (value >= 0) ? to_string(static_cast<unsigned long long>(value))
                : "-" + to_string(0ULL - static_cast<unsigned long long>(value));
        }

        /** Correctly rounded digits of a finite, non-negative number, computed
         *  without the C library. Every such number is an integer divided by a
         *  power of 2, so its decimal digits can be worked out exactly. This is
         *  the slow fallback for fixed_digits().
         */
        inline std::string exact_fixed_digits(long double value, int decimal_places) {
            std::string digits; // Least significant digit first
            const auto multiply_add = [&digits](int factor, int carry) {
                for (char& digit : digits) {
                    carry += (digit - '0') * factor;
                    digit = static_cast<char>('0' + carry % 10);
                    carry /= 10;
                }
                if (carry) digits.push_back(static_cast<char>('0' + carry));
            };

            // Move the mantissa into digits, so that value == digits * 2^exponent
            int exponent = 0;
            long double mantissa = std::frexp(value, &exponent);
            for (; mantissa > 0; --exponent) {
                mantissa *= 2;
                const int bit = mantissa >= 1 ? 1 : 0;
                mantissa -= bit;
                multiply_add(2, bit);
            }

            // Halving is multiplying by 5 and moving the decimal point
            int point = 0;
            for (; exponent > 0; --exponent) multiply_add(2, 0);
            for (; exponent < 0; ++exponent, ++point) multiply_add(5, 0);

            if (point > decimal_places) {
                const size_t dropped = static_cast<size_t>(point - decimal_places);
                if (digits.size() < dropped) digits.resize(dropped, '0');
                const char first_dropped = digits[dropped - 1];
                const bool is_tie = first_dropped == '5'
                    && digits.find_first_not_of('0') == dropped - 1;
                digits.erase(0, dropped);

                // Ties go to the even digit, like in printf()
                const bool is_odd = !digits.empty() && (digits[0] - '0') % 2 != 0;
                if (is_tie ? is_odd : first_dropped >= '5') multiply_add(1, 1);
            }
            else {
                digits.insert(0, static_cast<size_t>(decimal_places - point), '0');
            }

            const size_t min_size = static_cast<size_t>(decimal_places) + 1;
            if (digits.size() < min_size) digits.resize(min_size, '0');
            if (decimal_places > 0) digits.insert(static_cast<size_t>(decimal_places), 1, '.');
            return std::string(digits.rbegin(), digits.rend());
        }

        /** Correctly rounded digits of a non-negative number.
         *
         *  @param format Called like snprintf(), first to measure the digits and
         *                then to write them. If either result is unusable, the
         *                digits are computed without it.
         */
        template<typename Format>
        std::string fixed_digits(long double value, int decimal_places, Format format) {
            const int length = format(nullptr, size_t{0}, decimal_places, value);
            if (length > 0) {
                std::string digits(static_cast<size_t>(length) + 1, '\0');
                if (format(&digits[0], digits.size(), decimal_places, value) == length) {
                    digits.pop_back(); // Null terminator
                    return digits;
                }
            }

            return exact_fixed_digits(value, decimal_places);
        }

        inline std::string fixed_digits(long double value, int decimal_places) {
            return fixed_digits(value, decimal_places,
                [](char* buffer, size_t size, int precision, long double number) {
                    return std::snprintf(buffer, size, "%.*Lf", precision, number);
                });
        }

        /** Digits of a non-negative whole number of any size.
         *  Dividing by powers of 10 gives wrong digits once these are no longer exact.
         */
        inline std::string integral_digits(long double value) {
            // Largest power of 10 that fits in an unsigned long long
            if (value < 1e19L) return to_string(static_cast<unsigned long long>(value));

            // Without decimals the output does not depend on the locale
            return fixed_digits(value, 0);
        }

    /** to_string() for floating point numbers */
    template<
        typename T,
        csv::enable_if_t<std::is_floating_point<T>::value, int> = 0
    >
    inline std::string to_string(T value) {
        if (std::isnan(value)) return "nan";
        if (std::isinf(value)) return (value < 0) ? "-inf" : "inf";

        std::string result = "";

            // The arithmetic below is only exact while the scaled fraction
            // fits in a long double.
            if (DECIMAL_PLACES > std::numeric_limits<long double>::digits10) {
                const std::string digits = fixed_digits(csv_abs((long double)value), DECIMAL_PLACES);
                const std::string decimals = digits.substr(digits.size() - DECIMAL_PLACES);

                // The locale decides which separator snprintf writes
                result = (value < 0) ? "-" : "";
                result += digits.substr(0, digits.find_first_not_of("0123456789"));
                result += ".";
                result += decimals.find_first_not_of('0') == std::string::npos ? "0" : decimals;
                return result;
            }

            long double integral_part;
            long double fractional_part = csv_abs(std::modf((long double)value, &integral_part));

            const long double scale = pow10(DECIMAL_PLACES);
            long double rounded_fractional = std::round(fractional_part * scale);

            // Work with the absolute value of the integral part so digit extraction
            // and carry both work correctly for negative numbers.
            long double abs_integral = csv_abs(integral_part);

            // Carry rounding overflow from fractional digits into integral digits.
            if (rounded_fractional >= scale) {
                abs_integral += 1;
                rounded_fractional = 0;
            }

            // Integral part
            if (value < 0) result = "-";

            result += integral_digits(abs_integral);

            // Decimal part
            result += ".";

            if (rounded_fractional > 0) {
                for (int n_digits = DECIMAL_PLACES; n_digits > 0; n_digits--) {
                    int digit = (int)(std::fmod(rounded_fractional, pow10(n_digits)) / pow10(n_digits - 1));
                    result += (char)('0' + digit);
                }
            }
            else {
                result += "0";
            }

        return result;
    }
}

/** Sets how many places after the decimal will be written for floating point numbers. */
#ifdef CSV_HAS_CXX17
inline void set_decimal_places(int precision) {
#else
static inline void set_decimal_places(int precision) {
#endif
    internals::DECIMAL_PLACES = precision;
}

namespace internals {
    // Always close an owned output even if flushing failed. In that
    // case preserve the first error and discard any secondary failure.
    template<class Close>
    inline bool close_owned_output(bool flushed, CSVError& error, Close&& close) {
        bool closed;
        CSV_TRY {
            closed = std::forward<Close>(close)();
        }
        CSV_CATCH((const std::ios_base::failure& failure), {
            if (flushed) fail(error, CSVErrorCode::WriteFailed, failure.what());
            return false;
        })
        if (!flushed) return false;
        if (!closed) {
            return fail_static(error, CSVErrorCode::WriteFailed, "Failed to close CSV output.");
        }
        return true;
    }

    template<typename T, typename = void>
    struct has_checked_csv_fields : std::false_type {};

    template<typename T>
    struct has_checked_csv_fields<T, csv::void_t<
        decltype(std::declval<const typename std::remove_reference<T>::type&>().size()),
        decltype(std::declval<const typename std::remove_reference<T>::type&>()
            .try_field(size_t{0}, std::declval<CSVError&>()).get_sv())>> : std::true_type {};

    template<typename T>
    struct is_data_frame : std::false_type {};

    template<typename KeyType, typename Storage>
    struct is_data_frame<DataFrame<KeyType, Storage>> : std::true_type {};

    template<typename T>
    struct is_data_frame_row : std::false_type {};

    template<typename KeyType>
    struct is_data_frame_row<DataFrameRow<KeyType>> : std::true_type {};

    /** SFINAE trait: detects if a type is iterable (has std::begin/end). */
    template<typename T, typename = void>
    struct is_iterable : std::false_type {};

    template<typename T>
    struct is_iterable<T, csv::void_t<
        decltype(std::begin(std::declval<const T&>())),
        decltype(std::end(std::declval<const T&>()))>> : std::true_type {};

    /** Tuple-like types are handled separately from iterable ranges. */
    template<typename T, typename = void>
    struct is_tuple : std::false_type {};

    template<typename T>
    struct is_tuple<T, csv::void_t<decltype(std::tuple_size<T>::value)>> : std::true_type {};

}

/** @name CSV Writing */
///@{
    /** 
     *  Class for writing delimiter separated values files
     *
     *  To write formatted strings, one should
     *   -# Initialize a DelimWriter with respect to some output stream 
     *   -# Call write_row() on std::vector<std::string>s of unformatted text
     *
     *  @tparam OutputStream The output stream, e.g. `std::ofstream`, `std::stringstream`
     *  @tparam Delim        The delimiter character
     *  @tparam Quote        The quote character
     *  @par Hint
     *  Use the aliases csv::CSVWriter<OutputStream> to write CSV
     *  formatted strings and csv::TSVWriter<OutputStream>
     *  to write tab separated strings
     *
     *  @warning Numeric fields are never quoted or escaped. Do not use digits, `-`, `.`
     *  or the letters in `nan` and `inf` as the delimiter or quote character.
     *
     *  @par Example w/ std::vector, std::deque, std::list
     *  @snippet test_write_csv.cpp CSV Writer Example
     *
     *  @par Example w/ std::tuple
     *  @snippet test_write_csv.cpp CSV Writer Tuple Example
     */
    template<class OutputStream, char Delim, char Quote>
    class DelimWriter {
    public:
        /** Construct a DelimWriter over the specified output stream. */

        DelimWriter(OutputStream& _out, bool _quote_minimal = true)
            : out(&_out), quote_minimal(_quote_minimal) {}

        /** Construct a DelimWriter that owns an output file stream. */
#if CSV_EXCEPTIONS_ENABLED
        template<typename T = OutputStream,
            csv::enable_if_t<std::is_same<T, std::ofstream>::value, int> = 0>
        DelimWriter(const std::string& filename, bool _quote_minimal = true)
            : DelimWriter(std::unique_ptr<OutputStream>(new OutputStream(filename, std::ios::out)),
                _quote_minimal) {
            if (!owned_out->is_open())
                internals::throw_failed_open_for_writing(filename);
        }
#endif

        /** Open an owned output file, returning null on failure.
         *  The returned writer owns its stream. Use try_close() to observe final I/O errors.
         */
        template<typename T = OutputStream,
            csv::enable_if_t<std::is_same<T, std::ofstream>::value, int> = 0>
        static std::unique_ptr<DelimWriter> try_open(
            const std::string& filename, CSVError& error, bool quote_minimal = true
        ) {
            error.clear();
            std::unique_ptr<OutputStream> stream(new OutputStream(filename, std::ios::out));
            if (!stream->is_open()) {
                internals::fail(error, CSVErrorCode::OpenFailed,
                    std::string(internals::ERROR_FAILED_OPEN_WRITE) + filename);
                return nullptr;
            }
            return std::unique_ptr<DelimWriter>(new DelimWriter(std::move(stream), quote_minimal));
        }

        DelimWriter(const DelimWriter&) = delete;
        DelimWriter& operator=(const DelimWriter&) = delete;

        DelimWriter(DelimWriter&& other) noexcept
            : owned_out(std::move(other.owned_out)),
            out(other.out),
            quote_minimal(other.quote_minimal),
            auto_flush_(other.auto_flush_),
            batch_buffer_(std::move(other.batch_buffer_)) {
            if (owned_out && out) {
                out = owned_out.get();
            }
            other.out = nullptr;
            other.quote_minimal = true;
        }

        DelimWriter& operator=(DelimWriter&& other) noexcept {
            if (this == &other) return *this;

            best_effort_flush();
            owned_out = std::move(other.owned_out);
            out = other.out;
            quote_minimal = other.quote_minimal;
            auto_flush_ = other.auto_flush_;
            batch_buffer_ = std::move(other.batch_buffer_);

            if (owned_out && out) {
                out = owned_out.get();
            }

            other.out = nullptr;
            other.quote_minimal = true;
            return *this;
        }

        /** Configure whether each write operation flushes the underlying stream. */
        DelimWriter& set_auto_flush(bool value) & noexcept {
            this->auto_flush_ = value;
            return *this;
        }

        /** Configure whether each write operation flushes the underlying stream. */
        DelimWriter&& set_auto_flush(bool value) && noexcept {
            this->auto_flush_ = value;
            return std::move(*this);
        }

        /** Return whether each write operation flushes the underlying stream. */
        bool get_auto_flush() const noexcept {
            return this->auto_flush_;
        }

        /** Best-effort flush. Use try_flush() or try_close() to observe errors. */
        ~DelimWriter() {
            best_effort_flush();
        }

        /** Write a C-style array of strings as one delimited row. */
        template<typename T, size_t N>
        DelimWriter& operator<<(const T (&record)[N]) {
            write_range_impl(record);
            return *this;
        }

        /** Write a std::array of strings as one delimited row. */
        template<typename T, size_t N>
        DelimWriter& operator<<(const std::array<T, N>& record) {
            write_range_impl(record);
            return *this;
        }

        /** Write a complete DataFrame: visible column names followed by visible rows.
         *  Sparse edits and row selections are included. A frame with no rows still
         *  writes its header. The writer's delimiter, quoting, and buffering settings
         *  apply, and auto-flush flushes the stream once at the end of the document.
         */
#if CSV_EXCEPTIONS_ENABLED
        template<typename KeyType, typename Storage>
        DelimWriter& operator<<(const DataFrame<KeyType, Storage>& frame) {
            internals::checked_call([&](CSVError& error) { return this->try_write_frame(frame, error); });
            return *this;
        }

        template<typename KeyType>
        DelimWriter& operator<<(const DataFrame<KeyType>& frame) {
            append_range_fields(frame.columns());
            end_record();
            flush_batch_if_needed();

#ifdef CSV_HAS_CXX20
            return write_rows(frame);
#else
            for (const auto& row : frame) {
                append_frame_fields(row);
                end_record();
                flush_batch_if_needed();
            }
            finish_write_call();
            return *this;
#endif
        }

#endif

        /** Write a row from any single-row argument accepted by operator<<
         *  (std::vector, std::array, std::tuple, C-array, C++20 range, etc.).
         *  Use operator<< when exceptions are enabled, or try_write_frame() in
         *  either exception mode, for a complete DataFrame.
         *
         *  @code
         *  writer.write_row(my_vector);
         *  writer.write_row(my_tuple);
         *  @endcode
         *
         *  SFINAE ensures this overload is only viable when the argument type
         *  is accepted by an existing operator<< overload.
         */
        template<typename T,
            csv::enable_if_t<!internals::is_data_frame<typename std::decay<T>::type>::value, int> = 0>
        auto write_row(T&& record) -> decltype(*this << std::forward<T>(record)) {
            return *this << std::forward<T>(record);
        }

        /** Write a row from a variadic list of mixed-type values.
         *
         *  Requires at least two arguments; for a single container or tuple,
         *  use the single-argument overload above.
         *
         *  @code
         *  writer.write_row("Alice", 30, 1.75, "Paris");
         *  @endcode
         */
        template<typename T, typename U, typename... Rest>
        DelimWriter& write_row(T&& first, U&& second, Rest&&... rest) {
            this->write_tuple<0>(std::forward_as_tuple(
                std::forward<T>(first), std::forward<U>(second), std::forward<Rest>(rest)...));
            return *this;
        }

        /** Write one mapped record as a delimited data row (no header).
         *
         *  The inverse of CSVReader's typed read. `Record` maps its fields through a
         *  `to_csv_fields()` member, a csv::record_traits specialization, or C++26
         *  reflection honoring [[=csv::Rename]] and [[=csv::Transient]]. Fields are
         *  written in the mapping's order. Use write_record_header() once first for
         *  a header row, or serialize() to emit both.
         */
        template<typename Record,
            csv::enable_if_t<internals::supports_record_write<typename std::decay<Record>::type>(),
                int> = 0>
        DelimWriter& write_record(const Record& record) {
            append_record_fields(record);
            return finish_record();
        }

        /** Write the mapped column names in binding order.
         *  An index-only or mixed name/index mapping returns false with
         *  InvalidArgument before any header bytes are buffered. Stream
         *  failures report WriteFailed as for try_write_row().
         */
        template<typename Record,
            csv::enable_if_t<internals::reflection::record_write_has_header<Record>(), int> = 0>
        bool write_record_header(CSVError& error) {
            return checked_operation(error, [this, &error]() {
                return this->write_record_header_impl<Record, false>(error);
            });
        }

#if CSV_EXCEPTIONS_ENABLED
        /** Write the header row for `Record`. Throws std::invalid_argument
         *  before writing if any column is selected by index.
         */
        template<typename Record,
            csv::enable_if_t<internals::reflection::record_write_has_header<Record>(), int> = 0>
        DelimWriter& write_record_header() {
            return write_record_header_unchecked<Record, false>();
        }
#endif

        /** Write one reflected record, forcing serialization of non-public members.
         *
         *  The write-side counterpart to CSVReader::read_row_forced: emits a record
         *  whose fields are private and which you cannot annotate [[=csv::Reflectable]]
         *  (for example a third-party type). Serialization reads the member values;
         *  it does not mutate the record.
         */
        template<typename Record>
        DelimWriter& write_record_forced(const Record& record) {
            static_assert(internals::supports_record_write<Record, true>(),
                "write_record_forced requires a reflected record (no record_traits or factory).");
            append_record_fields<true>(record);
            return finish_record();
        }

        /** Write the header row for `Record`, forcing access to non-public members. */
        template<typename Record>
        DelimWriter& write_record_header_forced() {
            static_assert(internals::supports_record_write<Record, true>(),
                "write_record_header_forced requires a reflected record (no record_traits or factory).");
            return write_record_header_unchecked<Record, true>();
        }

#ifdef CSV_HAS_CXX20
        /** Write many rows using a shared batch buffer.
         *
         *  Accepts any input_range whose elements are either:
         *   - ranges of string-like fields, or
         *   - row-like objects exposing to_sv_range().
         *
         *  Buffered writers flush the batch when it grows large or when this call ends.
         *  Auto-flushing writers additionally flush the underlying stream once at the
         *  end of the bulk call.
         *
         *  Passing a DataFrame writes data rows only. Use operator<< to include
         *  its column names as a header.
         *
         *  @note Requires C++20 or later.
         */
        template<std::ranges::input_range Rows>
            requires internals::csv_write_rows_input_range<Rows>
        DelimWriter& write_rows(Rows&& rows) {
            for (auto&& row : rows) {
                append_row_like(row);
                flush_batch_if_needed();
            }

            finish_write_call();
            return *this;
        }

        /** Write a range of string-like fields as one delimited row.
         *
         *  Accepts any input_range whose elements are convertible to csv::string_view.
         *  This includes std::vector<std::string>, std::vector<csv::string_view>,
         *  std::array, C++20 views, etc.
         */
        template<std::ranges::input_range Range>
        DelimWriter& operator<<(Range&& container)
            requires std::ranges::input_range<Range>
                && std::convertible_to<std::ranges::range_reference_t<Range>, csv::string_view> {
            write_range_impl(container);
            return *this;
        }

        /** Write a row-like object that exposes to_sv_range(). */
        template<typename RowLike>
        DelimWriter& operator<<(const RowLike& row)
            requires internals::has_to_sv_range<RowLike>
                && (!internals::csv_string_field_range<RowLike>) {
            append_row_like(row);
            finish_write_call();
            return *this;
        }
#else
        /** Write a range of string-like fields as one delimited row.
         *
         *  Accepts any input_range whose elements are convertible to csv::string_view.
         *  This includes std::vector<std::string>, std::vector<csv::string_view>,
         *  std::array, C++20 views, etc.
         *
         *  @note Available before C++20 through compile-time overload selection.
         */
        template<typename Range>
        typename std::enable_if<
            internals::is_iterable<Range>::value 
            && !internals::is_tuple<Range>::value
            && !std::is_same<Range, std::string>::value
            && !std::is_same<Range, csv::string_view>::value,
            DelimWriter&
        >::type operator<<(const Range& record) {
            write_range_impl(record);
            return *this;
        }
#endif

        /** @copydoc operator<< */
        template<typename... T>
        DelimWriter& operator<<(const std::tuple<T...>& record) {
            this->write_tuple<0, T...>(record);
            return *this;
        }

        /** Flushes the written data. */
        void flush() {
            flush_batch();
            out->flush();
        }

        /** Write the same inputs accepted by write_row(), reporting stream failures.
         *  CSVRow and DataFrame row/column proxies are accepted directly in C++11
         *  and later in either exception mode. Field-access failures discard the
         *  current buffered record while preserving previously buffered records.
         *  With buffering enabled, success means accepted into the buffer; try_flush()
         *  or try_close() observes completion. Output already written is not rolled back.
         *  Checked operations require a stream exposing fail(). In exception-disabled
         *  builds, standard streams must have their exception mask disabled.
         */
        template<typename T,
            csv::enable_if_t<internals::has_checked_csv_fields<T>::value, int> = 0>
        bool try_write_row(CSVError& error, T&& record) {
            return this->checked_write(error, std::forward<T>(record));
        }

        template<typename... Args>
        auto try_write_row(CSVError& error, Args&&... args)
            -> decltype(this->write_row(std::forward<Args>(args)...), bool()) {
            return this->checked_write(error, std::forward<Args>(args)...);
        }

        /** Write a complete DataFrame, including its header, and report failures.
         *  Visible edits and structural column changes are preserved. A frame with
         *  no data rows still writes its header.
         */
        template<typename KeyType, typename Storage>
        bool try_write_frame(const DataFrame<KeyType, Storage>& frame, CSVError& error) {
            return this->checked_write(error, frame);
        }

#ifdef CSV_HAS_CXX20
        /** Write a batch using the same accepted row ranges and buffering policy as write_rows(). */
        template<std::ranges::input_range Rows>
            requires (internals::csv_write_rows_input_range<Rows>
                || internals::has_checked_csv_fields<std::ranges::range_reference_t<Rows>>::value)
        bool try_write_rows(Rows&& rows, CSVError& error) {
            return this->checked_operation(error, [this, &rows, &error]() {
                return this->write_checked_rows(rows, error);
            });
        }
#endif

        /** Flush buffered data and the stream, reporting I/O errors. */
        bool try_flush(CSVError& error) {
            return this->checked_operation(error, [this]() {
                this->flush();
                return true;
            });
        }

        /** Flush and close an owned output file, including after a flush failure.
         *  Borrowed streams remain the caller's responsibility to close.
         *  Further checked operations on a closed writer report InvalidArgument.
         */
        template<typename T = OutputStream,
            csv::enable_if_t<std::is_same<T, std::ofstream>::value, int> = 0>
        bool try_close(CSVError& error) {
            error.clear();
            if (!owned_out || !out) {
                return internals::fail_static(error, CSVErrorCode::InvalidArgument,
                    "try_close() requires an open, owned output file.");
            }

            const bool flushed = this->try_flush(error);
            // Detach before closing so neither close errors nor a failed flush can
            // trigger a second write from the writer's destructor.
            out = nullptr;
            return internals::close_owned_output(flushed, error, [this] {
                owned_out->close();
                return !owned_out->fail();
            });
        }

    private:
        DelimWriter(std::unique_ptr<OutputStream> stream, bool quote_minimal)
            : owned_out(std::move(stream)), out(owned_out.get()), quote_minimal(quote_minimal) {}

        // Both destruction and replacement release the current output. A
        // failed write can have emitted a prefix; never retry buffered bytes.
        void best_effort_flush() noexcept {
            CSV_TRY {
                if (!out || !ready_for_destruction(*out, 0)) return;
                flush_batch();
                out->flush();
            }
            CSV_CATCH((...), {
                // Cleanup must not replace an active exception or terminate a
                // caller that already handled a checked I/O failure.
            })
        }

        // These probes preserve support for lightweight custom output streams in
        // the existing unchecked API. Only checked calls require fail().
        template<typename Stream>
        static auto exceptions_disabled(const Stream& stream, int)
            -> decltype(stream.exceptions(), bool()) {
            return stream.exceptions() == std::ios_base::goodbit;
        }

        template<typename Stream>
        static bool exceptions_disabled(const Stream&, long) { return true; }

        template<typename Stream>
        static auto ready_for_destruction(const Stream& stream, int)
            -> decltype(stream.fail(), bool()) {
#if CSV_EXCEPTIONS_ENABLED
            return !stream.fail();
#else
            return !stream.fail() && exceptions_disabled(stream, 0);
#endif
        }

        template<typename Stream>
        static bool ready_for_destruction(const Stream&, long) { return true; }

        template<typename Fn>
        bool checked_operation(CSVError& error, Fn&& operation) {
            error.clear();
            if (!out) {
                return internals::fail_static(error, CSVErrorCode::InvalidArgument, "CSV output is closed.");
            }
#if !CSV_EXCEPTIONS_ENABLED
            if (!exceptions_disabled(*out, 0)) {
                return internals::fail_static(error, CSVErrorCode::InvalidArgument,
                    "Checked CSV output requires a stream with exceptions disabled.");
            }
#endif
            if (out->fail()) {
                return internals::fail_static(error, CSVErrorCode::WriteFailed, "CSV output stream has failed.");
            }
            CSV_TRY {
                if (!std::forward<Fn>(operation)()) return false;
            }
            CSV_CATCH((const std::ios_base::failure& failure), {
                return internals::fail(error, CSVErrorCode::WriteFailed, failure.what());
            })
            return this->check_write_status(error);
        }

        bool check_write_status(CSVError& error) const {
            return !out->fail() || internals::fail_static(error, CSVErrorCode::WriteFailed,
                "CSV output stream has failed.");
        }

        template<typename... Args>
        bool checked_write(CSVError& error, Args&&... args) {
            return this->checked_operation(error, [&]() {
                return this->checked_write_call(error, std::forward<Args>(args)...);
            });
        }

        template<typename T>
        bool checked_write_call(CSVError& error, T&& record) {
            return this->checked_write_record(std::forward<T>(record), error, 0);
        }

        template<typename T, typename U, typename... Rest>
        bool checked_write_call(CSVError&, T&& first, U&& second, Rest&&... rest) {
            this->write_row(std::forward<T>(first), std::forward<U>(second), std::forward<Rest>(rest)...);
            return true;
        }

        template<typename KeyType, typename Storage>
        bool checked_write_record(const DataFrame<KeyType, Storage>& frame, CSVError& error, int) {
            // Resolve the full schema before emitting a header for a lazy source.
            const size_t count = frame.try_n_rows(error);
            if (error) return false;
            append_range_fields(frame.columns());
            end_record();
            for (size_t i = 0; i < count; ++i) {
                const auto row = frame.try_at(i, error);
                if (error || !this->append_checked_row(row, error, 0)) return false;
                flush_batch_if_needed();
                if (!this->check_write_status(error)) return false;
            }
            finish_write_call();
            return true;
        }

        template<typename KeyType>
        bool checked_write_record(const DataFrame<KeyType>& frame, CSVError& error, int) {
            append_range_fields(frame.columns());
            end_record();
            flush_batch_if_needed();
            if (!this->check_write_status(error)) return false;
            return write_checked_rows(frame, error);
        }

        template<typename Rows>
        bool write_checked_rows(Rows& rows, CSVError& error) {
            for (auto&& row : rows) {
                if (!this->append_checked_row(row, error, 0)) return false;
                flush_batch_if_needed();
                if (!this->check_write_status(error)) return false;
            }
            finish_write_call();
            return true;
        }

        template<typename Row>
        auto checked_write_record(Row&& row, CSVError& error, int)
            -> decltype(row.try_field(size_t{0}, error).get_sv(), bool()) {
            if (!this->append_checked_row(row, error, 0)) return false;
            finish_write_call();
            return true;
        }

        template<typename Row>
        bool checked_write_record(Row&& row, CSVError&, long) {
            this->write_row(std::forward<Row>(row));
            return true;
        }

        template<typename Row>
        static auto record_valid(const Row& row, int) -> decltype(row.is_valid(), bool()) {
            return row.is_valid();
        }

        template<typename Row>
        static bool record_valid(const Row&, long) { return true; }

        template<typename Row>
        auto append_checked_row(Row&& row, CSVError& error, int)
            -> decltype(row.try_field(size_t{0}, error).get_sv(), bool()) {
            // Validate even zero-width proxies before asking for their size.
            if (!record_valid(row, 0)) {
                return internals::fail_static(error, CSVErrorCode::InvalidProxy,
                    "CSV row or column proxy is invalid.");
            }

            const size_t row_start = batch_buffer_.size();
            const size_t width = row.size();
            for (size_t i = 0; i < width; ++i) {
                // An edited cell can own the text borrowed by get_sv(). Keep
                // the cell alive and consume the result in the same expression.
                const auto& field = row.try_field(i, error);
                if (error) {
                    // A failed field may be unreadable. No bytes from this row
                    // have been sent yet, so retain only earlier records.
                    batch_buffer_.resize(row_start);
                    return false;
                }
                if (i) batch_buffer_.push_back(Delim);
                write_escaped_field(field.get_sv());
            }
            if (width == 1) quote_lone_empty_field(row_start);
            end_record();
            return true;
        }

#ifdef CSV_HAS_CXX20
        template<typename Row>
        bool append_checked_row(Row&& row, CSVError&, long) {
            append_row_like(std::forward<Row>(row));
            return true;
        }
#endif

        /** Append delimited fields from a range without terminating the record.
         *
         *  Shared by single-row writes and bulk row appends so escaping and
         *  delimiter handling stay on one code path.
         */
        template<typename Range>
        inline void append_range_fields(Range&& record) {
            auto it = std::begin(record);
            auto end = std::end(record);

            if (it != end) {
                const size_t field_start = batch_buffer_.size();
                write_field(*it);
                ++it;
                if (it == end) quote_lone_empty_field(field_start);
            }

            for (; it != end; ++it) {
                batch_buffer_.push_back(Delim);
                write_field(*it);
            }
        }

        struct RecordFieldWriter {
            DelimWriter& writer;
            bool& first;
            size_t& field_start;
            size_t& count;

            template<typename Value>
            void operator()(const Value& value) const {
                if (!first) writer.batch_buffer_.push_back(Delim);
                field_start = writer.batch_buffer_.size();
                first = false;
                ++count;
                writer.write_field(value);
            }
        };

        // Keep the unchecked stream contract for custom streams without fail().
        template<typename Record, bool ForcePrivate>
        DelimWriter& write_record_header_unchecked() {
            CSVError error;
            write_record_header_impl<Record, ForcePrivate>(error);
#if CSV_EXCEPTIONS_ENABLED
            internals::throw_error(error);
#else
            // Forced reflection always supplies names. Only explicit traits
            // can contain a positional selector that needs error reporting.
            static_assert(!internals::reflection::has_record_traits<Record>::value,
                "Use write_record_header<Record>(error) for record_traits without exceptions.");
#endif
            return *this;
        }

        template<typename Record, bool ForcePrivate>
        bool write_record_header_impl(CSVError& error) {
            bool first = true;
            auto append_name = [&](csv::string_view name) {
                if (!first) batch_buffer_.push_back(Delim);
                first = false;
                write_escaped_field(name);
            };
            if (!internals::reflection::for_each_record_header<Record, ForcePrivate>(append_name)) {
                return internals::fail_static(error, CSVErrorCode::InvalidArgument,
                    "Writing a record header requires a name for every mapped column.");
            }
            finish_record();
            return true;
        }

        /** Append a mapped record's fields in binding order without ending the row.
         *
         *  A `to_csv_fields()` factory returns a ready range of fields; the
         *  record_traits and reflection tiers visit each member value and route it
         *  through write_field(), so numeric and string formatting stays unified.
         */
        template<bool ForcePrivate = false, typename Record>
        void append_record_fields(const Record& record) {
            append_record_fields_impl<ForcePrivate>(record,
                std::integral_constant<bool, internals::reflection::uses_record_write_factory<Record>()>());
        }

        template<bool ForcePrivate, typename Record>
        void append_record_fields_impl(const Record& record, std::true_type) {
            append_range_fields(record.to_csv_fields());
        }

        template<bool ForcePrivate, typename Record>
        void append_record_fields_impl(const Record& record, std::false_type) {
            bool first = true;
            size_t field_start = 0;
            size_t count = 0;
            RecordFieldWriter field_writer = { *this, first, field_start, count };
            internals::reflection::for_each_record_field<Record, ForcePrivate>(record, field_writer);
            // A single empty field must be quoted so the row is not a blank line.
            if (count == 1) quote_lone_empty_field(field_start);
        }

        /** A row with one empty field would otherwise be a blank line, which
         *  reads back as a row with no fields, so quote that field.
         */
        void quote_lone_empty_field(size_t field_start) {
            if (batch_buffer_.size() == field_start) {
                batch_buffer_.push_back(Quote);
                batch_buffer_.push_back(Quote);
            }
        }

        /** SIMD fast-forward for quote escape logic */
        size_t find_first_special_for_writer(csv::string_view in) const {
            size_t pos = internals::simd::find_next_non_special(in, 0, simd_sentinels_);

            for (; pos < in.size(); ++pos) {
                char ch = in[pos];
                if (ch == Quote || ch == Delim || ch == '\r' || ch == '\n')
                    return pos;
            }

            return in.size();
        }

        /** Helper to write a complete range-backed row and apply the normal
         *  end-of-record and flush policy for operator<< entry points.
         */
        template<typename Range>
        inline void write_range_impl(const Range& record) {
            append_range_fields(record);

            finish_record();
        }

#if CSV_EXCEPTIONS_ENABLED
        template<typename KeyType>
        void append_frame_fields(const DataFrameRow<KeyType>& row) {
            const size_t start = batch_buffer_.size();
            const size_t width = row.size();
            try {
                for (size_t i = 0; i < width; ++i) {
                    if (i) batch_buffer_.push_back(Delim);
                    // An edited cell owns its text. Consume the view before
                    // the temporary cell dies at the end of this statement.
                    write_escaped_field(row.make_cell(i).get_sv());
                }
                if (width == 1) quote_lone_empty_field(start);
            } catch (...) {
                // A short source row can fail after earlier fields were
                // appended. Never flush that partial row on destruction.
                batch_buffer_.resize(start);
                throw;
            }
        }
#endif

#ifdef CSV_HAS_CXX20
        template<typename Row>
        void append_row_like(Row&& row) {
            IF_CONSTEXPR(internals::csv_string_field_range<Row>) {
                append_range_fields(std::forward<Row>(row));
            }
#if CSV_EXCEPTIONS_ENABLED
            else IF_CONSTEXPR(internals::is_data_frame_row<typename std::decay<Row>::type>::value) {
                append_frame_fields(row);
            }
#endif
            else {
                append_range_fields(row.to_sv_range());
            }

            end_record();
        }
#endif

        void write_field(const std::string& value) {
            write_escaped_field(csv::string_view(value.data(), value.size()));
        }

        template<
            typename T,
            csv::enable_if_t<
                !std::is_convertible<T, std::string>::value
                && !std::is_convertible<T, csv::string_view>::value
            , int> = 0
        >
        void write_field(T in) {
            const std::string serialized = internals::to_string(in);
            write_raw(serialized);
        }

        template<
            typename T,
            csv::enable_if_t<
                std::is_convertible<T, std::string>::value
                || std::is_convertible<T, csv::string_view>::value
            , int> = 0
        >
        void write_field(T in) {
            IF_CONSTEXPR(std::is_convertible<T, csv::string_view>::value) {
                write_escaped_field(in);
            }
            else {
                const std::string serialized(in);
                write_escaped_field(serialized);
            }
        }

        void write_raw(csv::string_view in) {
            if (!in.empty())
                batch_buffer_.append(in.data(), in.size());
        }

        void write_escaped_field(csv::string_view in) {
            const size_t first_special = find_first_special_for_writer(in);

            if (first_special == in.size()) {
                if (!quote_minimal) {
                    batch_buffer_.push_back(Quote);
                    write_raw(in);
                    batch_buffer_.push_back(Quote);
                } else {
                    write_raw(in);
                }
                return;
            }

            write_quoted_field(in, first_special);
        }

        void write_quoted_field(csv::string_view in, size_t first_special) {
            batch_buffer_.push_back(Quote);

            size_t chunk_start = 0;
            size_t pos = first_special;
            while (pos < in.size()) {
                if (in[pos] == Quote) {
                    write_raw(in.substr(chunk_start, pos - chunk_start));
                    batch_buffer_.push_back(Quote);
                    batch_buffer_.push_back(Quote);
                    chunk_start = pos + 1;
                }

                ++pos;
            }

            write_raw(in.substr(chunk_start));
            batch_buffer_.push_back(Quote);
        }

        /** Recursive template for writing std::tuples */
        template<size_t Index = 0, typename... T>
        typename std::enable_if<(Index < sizeof...(T)), void>::type write_tuple(const std::tuple<T...>& record) {
            const size_t field_start = batch_buffer_.size();
            write_field(std::get<Index>(record));

            CSV_MSVC_PUSH_DISABLE(4127)
            IF_CONSTEXPR (sizeof...(T) == 1) quote_lone_empty_field(field_start);
            CSV_MSVC_POP

            CSV_MSVC_PUSH_DISABLE(4127)
            IF_CONSTEXPR (Index + 1 < sizeof...(T)) batch_buffer_.push_back(Delim);
            CSV_MSVC_POP

            this->write_tuple<Index + 1>(record);
        }

        /** Base case for writing std::tuples */
        template<size_t Index = 0, typename... T>
        typename std::enable_if<(Index == sizeof...(T)), void>::type write_tuple(const std::tuple<T...>& record) {
            (void)record;
            finish_record();
        }

        DelimWriter& finish_record() {
            end_record();
            finish_write_call();
            return *this;
        }

        /** Finalize a single CSV row inside the shared batch buffer. */
        void end_record() {
            batch_buffer_.push_back('\n');
        }

        void finish_write_call() {
            if (this->auto_flush_) {
                flush_batch();
                out->flush();
                return;
            }

            flush_batch_if_needed();
        }

        void flush_batch() {
            if (batch_buffer_.empty()) return;

            out->write(batch_buffer_.data(), static_cast<std::streamsize>(batch_buffer_.size()));
            batch_buffer_.clear();
        }

        void flush_batch_if_needed() {
            if (batch_buffer_.size() >= batch_flush_threshold_)
                flush_batch();
        }

        /**
         * An owned output stream, if the writer owns it.
         * May be null if the writer does not own its output stream, i.e.
         * if it was initialized with an output stream reference instead of a filename.
         */
        std::unique_ptr<OutputStream> owned_out;

        /** Pointer to the output stream (which may or may not be owned by this writer). */
        OutputStream* out;

        bool quote_minimal;
        bool auto_flush_ = true;
        static constexpr size_t batch_flush_threshold_ = 64 * 1024;
        std::string batch_buffer_;
        internals::simd::SentinelVecs simd_sentinels_{Delim, Quote};
    };

    /** An alias for csv::DelimWriter for writing standard CSV files
     *
     *  @sa csv::DelimWriter::operator<<()
     *
     *  @note Use `csv::make_csv_writer()` to instantiate this class over
     *        an actual output stream.
     */
    template<class OutputStream>
    using CSVWriter = DelimWriter<OutputStream, ',', '"'>;

    /** Class for writing tab-separated values files
    *
     *  @sa csv::DelimWriter::write_row()
     *  @sa csv::DelimWriter::operator<<()
     *
     *  @note Use `csv::make_tsv_writer()` to instantiate this class over
     *        an actual output stream.
     */
    template<class OutputStream>
    using TSVWriter = DelimWriter<OutputStream, '\t', '"'>;

    /** Return a csv::CSVWriter over the output stream */
    template<class OutputStream>
    inline CSVWriter<OutputStream> make_csv_writer(OutputStream& out, bool quote_minimal=true) {
        return CSVWriter<OutputStream>(out, quote_minimal);
    }

    /** Return a csv::TSVWriter over the output stream */
    template<class OutputStream>
    inline TSVWriter<OutputStream> make_tsv_writer(OutputStream& out, bool quote_minimal=true) {
        return TSVWriter<OutputStream>(out, quote_minimal);
    }

#if CSV_EXCEPTIONS_ENABLED
    namespace internals {
        // C++11 needs tag dispatch to avoid instantiating a header writer
        // for a factory that only produces fields.
        template<class Record, bool ForcePrivate, class Writer>
        void serialize_header(Writer&, std::false_type) {}

        template<class Record, bool ForcePrivate, class Writer>
        void serialize_header(Writer& writer, std::true_type) {
#ifdef CSV_HAS_REFLECTION
            if constexpr (ForcePrivate) {
                writer.template write_record_header_forced<Record>();
            } else
#endif
            {
                writer.template write_record_header<Record>();
            }
        }
    }

    /** Serialize a range of mapped records to an output stream as CSV.
     *
     *  The counterpart to csv::deserialize(). Writes a header row of the mapped
     *  column names followed by one data row per record, in the mapping's order.
     *  `Record` maps its fields through a `to_csv_fields()` member, a
     *  csv::record_traits specialization, or C++26 reflection (honoring
     *  [[=csv::Rename]] and [[=csv::Transient]]). Pass `write_header = false` to
     *  emit data rows only. If a header is requested and any record_traits
     *  column is selected by index, throws std::invalid_argument before
     *  writing the header or any records.
     */
    template<bool ForcePrivate = false, class OutputStream, class Records>
    void serialize(OutputStream& out, const Records& records, bool write_header = true) {
        using Record = typename std::decay<decltype(*std::begin(records))>::type;
        static_assert(internals::supports_record_write<Record, ForcePrivate>(),
            "serialize requires a record with to_csv_fields(), a csv::record_traits "
            "specialization, or reflectable public members (pass ForcePrivate=true for "
            "an unannotated record with private members).");
        auto writer = make_csv_writer(out);
        // Serialize the range as one document. Large batches drain at
        // record boundaries, and the final flush sends the remaining rows.
        writer.set_auto_flush(false);
        using HasHeader = std::integral_constant<bool,
            internals::reflection::record_write_has_header<Record, ForcePrivate>()>;
        if (write_header) internals::serialize_header<Record, ForcePrivate>(writer, HasHeader{});
        for (const auto& record : records) {
#ifdef CSV_HAS_REFLECTION
            if constexpr (ForcePrivate) {
                writer.template write_record_forced<Record>(record);
            } else
#endif
            {
                writer.template write_record<Record>(record);
            }
        }
        writer.flush();
    }

    /** Serialize a range of mapped records and return the CSV document as a string.
     *
     *  Pass `ForcePrivate = true` to serialize a record whose fields are private and
     *  which you cannot annotate [[=csv::Reflectable]].
     */
    template<class Record, bool ForcePrivate = false, class Records,
        csv::enable_if_t<std::is_same<Record, typename std::decay<
            decltype(*std::begin(std::declval<const Records&>()))>::type>::value, int> = 0>
    std::string serialize(const Records& records, bool write_header = true) {
        std::ostringstream out;
        serialize<ForcePrivate>(out, records, write_header);
        return out.str();
    }
#endif
    ///@}
}
