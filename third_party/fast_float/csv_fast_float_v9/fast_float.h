
#ifndef CSV_FAST_FLOAT_V9_FAST_FLOAT_H
#define CSV_FAST_FLOAT_V9_FAST_FLOAT_H

#include "float_common.h"

namespace csv_fast_float_v9 {
/**
 * This function parses the character sequence [first,last) for a number. It
 * parses floating-point numbers expecting a locale-independent format
 * equivalent to what is used by std::strtod in the default ("C") locale. The
 * resulting floating-point value is the closest floating-point values (using
 * either float or double), using the "round to even" convention for values that
 * would otherwise fall right in-between two values. That is, we provide exact
 * parsing according to the IEEE standard.
 *
 * Given a successful parse, the pointer (`ptr`) in the returned value is set to
 * point right after the parsed number, and the `value` referenced is set to the
 * parsed value. In case of error, the returned `ec` contains a representative
 * error, otherwise the default (`std::errc()`) value is stored.
 *
 * The implementation does not throw and does not allocate memory (e.g., with
 * `new` or `malloc`).
 *
 * Like the C++17 standard, the `csv_fast_float_v9::from_chars` functions take an
 * optional last argument of the type `csv_fast_float_v9::chars_format`. It is a bitset
 * value: we check whether `fmt & csv_fast_float_v9::chars_format::fixed` and `fmt &
 * csv_fast_float_v9::chars_format::scientific` are set to determine whether we allow
 * the fixed point and scientific notation respectively. The default is
 * `csv_fast_float_v9::chars_format::general` which allows both `fixed` and
 * `scientific`. With `csv_fast_float_v9::chars_format::hex`, we parse hexadecimal
 * floating-point numbers (e.g., "1.8p1" for 3.0) as std::from_chars does: the
 * "0x" prefix is assumed and must not appear.
 */
template <typename T, typename UC = char,
          typename = CSV_FAST_FLOAT_V9_ENABLE_IF(is_supported_float_type<T>::value)>
CSV_FAST_FLOAT_V9_CONSTEXPR20 from_chars_result_t<UC>
from_chars(UC const *first, UC const *last, T &value,
           chars_format fmt = chars_format::general) noexcept;

/**
 * Like from_chars, with performance hints (see `csv_fast_float_v9::performance_hints`)
 * as a template argument:
 *
 *   csv_fast_float_v9::from_chars<csv_fast_float_v9::performance_hints::unpredictable_sign>(
 *       first, last, value);
 */
template <performance_hints Hints, typename T, typename UC = char,
          typename = CSV_FAST_FLOAT_V9_ENABLE_IF(is_supported_float_type<T>::value)>
csv_fast_float_v9_really_inline CSV_FAST_FLOAT_V9_CONSTEXPR20 from_chars_result_t<UC>
from_chars(UC const *first, UC const *last, T &value,
           chars_format fmt = chars_format::general) noexcept;

/**
 * Like from_chars, but accepts an `options` argument to govern number parsing.
 * Both for floating-point types and integer types.
 */
template <typename T, typename UC = char>
CSV_FAST_FLOAT_V9_CONSTEXPR20 from_chars_result_t<UC>
from_chars_advanced(UC const *first, UC const *last, T &value,
                    parse_options_t<UC> options) noexcept;

/**
 * Like from_chars_advanced, with performance hints (see
 * `csv_fast_float_v9::performance_hints`) as a template argument. For floating-point
 * types only.
 */
template <performance_hints Hints, typename T, typename UC = char,
          typename = CSV_FAST_FLOAT_V9_ENABLE_IF(is_supported_float_type<T>::value)>
csv_fast_float_v9_really_inline CSV_FAST_FLOAT_V9_CONSTEXPR20 from_chars_result_t<UC>
from_chars_advanced(UC const *first, UC const *last, T &value,
                    parse_options_t<UC> options) noexcept;

/**
 * This function multiplies an integer number by a power of 10 and returns
 * the result as a double precision floating-point value that is correctly
 * rounded. The resulting floating-point value is the closest floating-point
 * value, using the "round to nearest, tie to even" convention for values that
 * would otherwise fall right in-between two values. That is, we provide exact
 * conversion according to the IEEE standard.
 *
 * On overflow infinity is returned, on underflow 0 is returned.
 *
 * The implementation does not throw and does not allocate memory (e.g., with
 * `new` or `malloc`).
 */
CSV_FAST_FLOAT_V9_CONSTEXPR20 inline double
integer_times_pow10(uint64_t mantissa, int decimal_exponent) noexcept;
CSV_FAST_FLOAT_V9_CONSTEXPR20 inline double
integer_times_pow10(int64_t mantissa, int decimal_exponent) noexcept;

/**
 * This function is a template overload of `integer_times_pow10()`
 * that returns a floating-point value of type `T` that is one of
 * supported floating-point types (e.g. `double`, `float`).
 */
template <typename T>
CSV_FAST_FLOAT_V9_CONSTEXPR20
    typename std::enable_if<is_supported_float_type<T>::value, T>::type
    integer_times_pow10(uint64_t mantissa, int decimal_exponent) noexcept;
template <typename T>
CSV_FAST_FLOAT_V9_CONSTEXPR20
    typename std::enable_if<is_supported_float_type<T>::value, T>::type
    integer_times_pow10(int64_t mantissa, int decimal_exponent) noexcept;

/**
 * integer_times_pow10 with performance hints (see
 * `csv_fast_float_v9::performance_hints`) as a template argument, for any integer
 * type up to 64 bits. This one returns a value of type `T`:
 *
 *   csv_fast_float_v9::integer_times_pow10<float,
 *       csv_fast_float_v9::performance_hints::assume_round_to_nearest>(m, e);
 */
template <typename T, performance_hints Hints, typename Int>
csv_fast_float_v9_really_inline CSV_FAST_FLOAT_V9_CONSTEXPR20
    typename std::enable_if<is_supported_float_type<T>::value &&
                                std::is_integral<Int>::value &&
                                sizeof(Int) <= sizeof(uint64_t),
                            T>::type
    integer_times_pow10(Int mantissa, int decimal_exponent) noexcept;

/**
 * Same, returning a double:
 *
 *   csv_fast_float_v9::integer_times_pow10<
 *       csv_fast_float_v9::performance_hints::assume_round_to_nearest>(m, e);
 */
template <performance_hints Hints, typename Int>
csv_fast_float_v9_really_inline CSV_FAST_FLOAT_V9_CONSTEXPR20
    typename std::enable_if<std::is_integral<Int>::value &&
                                sizeof(Int) <= sizeof(uint64_t),
                            double>::type
    integer_times_pow10(Int mantissa, int decimal_exponent) noexcept;

/**
 * from_chars for integer types.
 */
template <typename T, typename UC = char,
          typename = CSV_FAST_FLOAT_V9_ENABLE_IF(is_supported_integer_type<T>::value)>
CSV_FAST_FLOAT_V9_CONSTEXPR20 from_chars_result_t<UC>
from_chars(UC const *first, UC const *last, T &value, int base = 10) noexcept;

} // namespace csv_fast_float_v9

#include "parse_number.h"
#endif // CSV_FAST_FLOAT_V9_FAST_FLOAT_H
