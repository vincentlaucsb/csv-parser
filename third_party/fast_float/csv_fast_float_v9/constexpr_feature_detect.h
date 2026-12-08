#ifndef CSV_FAST_FLOAT_V9_CONSTEXPR_FEATURE_DETECT_H
#define CSV_FAST_FLOAT_V9_CONSTEXPR_FEATURE_DETECT_H

#ifdef __has_include
#if __has_include(<version>)
#include <version>
#endif
#endif

// Testing for https://wg21.link/N3652, adopted in C++14
#if defined(__cpp_constexpr) && __cpp_constexpr >= 201304
#define CSV_FAST_FLOAT_V9_CONSTEXPR14 constexpr
#else
#define CSV_FAST_FLOAT_V9_CONSTEXPR14
#endif

#if defined(__cpp_lib_bit_cast) && __cpp_lib_bit_cast >= 201806L
#define CSV_FAST_FLOAT_V9_HAS_BIT_CAST 1
#else
#define CSV_FAST_FLOAT_V9_HAS_BIT_CAST 0
#endif

#if defined(__cpp_lib_is_constant_evaluated) &&                                \
    __cpp_lib_is_constant_evaluated >= 201811L
#define CSV_FAST_FLOAT_V9_HAS_IS_CONSTANT_EVALUATED 1
#else
#define CSV_FAST_FLOAT_V9_HAS_IS_CONSTANT_EVALUATED 0
#endif

#if defined(__cpp_if_constexpr) && __cpp_if_constexpr >= 201606L
#define CSV_FAST_FLOAT_V9_IF_CONSTEXPR17(x) if constexpr (x)
#else
#define CSV_FAST_FLOAT_V9_IF_CONSTEXPR17(x) if (x)
#endif

// Testing for relevant C++20 constexpr library features
#if CSV_FAST_FLOAT_V9_HAS_IS_CONSTANT_EVALUATED && CSV_FAST_FLOAT_V9_HAS_BIT_CAST &&           \
    defined(__cpp_lib_constexpr_algorithms) &&                                 \
    __cpp_lib_constexpr_algorithms >= 201806L /*For std::copy and std::fill*/
#define CSV_FAST_FLOAT_V9_CONSTEXPR20 constexpr
#define CSV_FAST_FLOAT_V9_IS_CONSTEXPR 1
#else
#define CSV_FAST_FLOAT_V9_CONSTEXPR20
#define CSV_FAST_FLOAT_V9_IS_CONSTEXPR 0
#endif

#if __cplusplus >= 201703L || (defined(_MSVC_LANG) && _MSVC_LANG >= 201703L)
#define CSV_FAST_FLOAT_V9_DETAIL_MUST_DEFINE_CONSTEXPR_VARIABLE 0
#else
#define CSV_FAST_FLOAT_V9_DETAIL_MUST_DEFINE_CONSTEXPR_VARIABLE 1
#endif

#endif // CSV_FAST_FLOAT_V9_CONSTEXPR_FEATURE_DETECT_H
