// Optional Boost.Multiprecision adapter, included by csv.hpp after CSVField.
#pragma once

#if (defined(CSV_ENABLE_EXTRAS) && CSV_ENABLE_EXTRAS) || (defined(CSV_ENABLE_BIGINT) && CSV_ENABLE_BIGINT)
#define CSV_BIGINT_REQUESTED 1
#define CSV_BIGINT_HEADERS_AVAILABLE 1
#elif defined(__has_include)
#if __has_include(<boost/version.hpp>) && __has_include(<boost/multiprecision/cpp_int.hpp>)
#define CSV_BIGINT_HEADERS_AVAILABLE 1
#endif
#endif

#ifdef CSV_BIGINT_HEADERS_AVAILABLE
#include <boost/version.hpp>
// Boost 1.76 fixed its exception-disabled headers; 1.82 requires C++14.
#if BOOST_VERSION >= 107600 && (BOOST_VERSION < 108200 || defined(CSV_HAS_CXX14))
// Boost 1.80–1.81 emit a C++11 deprecation #warning even from system
// headers. Keep warnings-as-errors builds working while including that
// supported header; do not change diagnostics for the rest of the TU.
#if defined(__GNUC__) && !defined(CSV_HAS_CXX14) && BOOST_VERSION >= 108000
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wcpp"
#pragma GCC diagnostic ignored "-Wpedantic"
#endif
#include <boost/multiprecision/cpp_int.hpp>
#if defined(__GNUC__) && !defined(CSV_HAS_CXX14) && BOOST_VERSION >= 108000
#pragma GCC diagnostic pop
#endif
#define CSV_HAS_BIGINT 1

namespace csv {
    namespace internals {
        namespace bigint {
            using boost::multiprecision::int128_t;
            using boost::multiprecision::uint128_t;

            inline bool decimal_space(char c) noexcept {
                return c == ' ' || (c >= '\t' && c <= '\r');
            }

            inline CSVConversionError parse_magnitude(csv::string_view text,
                uint128_t& magnitude, bool& negative) noexcept {
                size_t first = 0, last = text.size();
                while (first < last && decimal_space(text[first])) ++first;
                while (first < last && decimal_space(text[last - 1])) --last;
                if (first == last) return CSVConversionError::NotANumber;
                negative = text[first] == '-';
                if (negative || text[first] == '+') ++first;
                if (first == last) return CSVConversionError::NotANumber;

                // The fixed Boost types have 128 magnitude bits. Accumulate in
                // four native 32-bit limbs so unchecked Boost arithmetic cannot
                // silently wrap, and no throwing Boost conversion is needed.
                static_assert(std::numeric_limits<uint128_t>::digits == 128 &&
                    std::numeric_limits<int128_t>::digits == 128, "128 magnitude bits required");
                std::uint32_t limbs[4] = {};
                bool overflow = false;
                for (; first < last; ++first) {
                    const char c = text[first];
                    if (c < '0' || c > '9') return CSVConversionError::NotANumber;
                    if (overflow) continue;
                    std::uint64_t carry = static_cast<unsigned>(c - '0');
                    for (size_t i = 0; i < 4; ++i) {
                        carry += static_cast<std::uint64_t>(limbs[i]) * 10;
                        limbs[i] = static_cast<std::uint32_t>(carry);
                        carry >>= 32u;
                    }
                    overflow = carry != 0;
                }
                if (overflow) return CSVConversionError::Overflow;

                magnitude = limbs[3];
                for (size_t i = 3; i > 0; --i) {
                    magnitude <<= 32u;
                    magnitude += limbs[i - 1];
                }
                return CSVConversionError::None;
            }

            inline CSVConversionError convert(csv::string_view text, int128_t& out) noexcept {
                uint128_t magnitude;
                bool negative = false;
                const auto error = parse_magnitude(text, magnitude, negative);
                if (error != CSVConversionError::None) return error;
                const uint128_t limit = negative
                    ? uint128_t(-(std::numeric_limits<int128_t>::min)())
                    : uint128_t((std::numeric_limits<int128_t>::max)());
                if (magnitude > limit) return CSVConversionError::Overflow;
                const int128_t value(magnitude);
                out = negative ? -value : value;
                return CSVConversionError::None;
            }

            inline CSVConversionError convert(csv::string_view text, uint128_t& out) noexcept {
                uint128_t magnitude;
                bool negative = false;
                const auto error = parse_magnitude(text, magnitude, negative);
                if (error != CSVConversionError::None) return error;
                if (negative && magnitude != 0) return CSVConversionError::NegativeToUnsigned;
                if (magnitude > (std::numeric_limits<uint128_t>::max)())
                    return CSVConversionError::Overflow;
                out = magnitude;
                return CSVConversionError::None;
            }
        }
    }

    template<>
    inline bool CSVField::try_get<boost::multiprecision::int128_t>(
        boost::multiprecision::int128_t& out, CSVConversionError& error) const noexcept {
        error = internals::bigint::convert(get_sv(), out);
        return error == CSVConversionError::None;
    }

    template<>
    inline bool CSVField::try_get<boost::multiprecision::uint128_t>(
        boost::multiprecision::uint128_t& out, CSVConversionError& error) const noexcept {
        error = internals::bigint::convert(get_sv(), out);
        return error == CSVConversionError::None;
    }
}
#elif defined(CSV_BIGINT_REQUESTED)
#error "CSV bigint support requires Boost >= 1.76 (Boost >= 1.82 also requires C++14)"
#endif
#endif
#undef CSV_BIGINT_HEADERS_AVAILABLE
#undef CSV_BIGINT_REQUESTED
