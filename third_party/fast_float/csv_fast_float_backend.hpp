#ifndef CSV_FAST_FLOAT_BACKEND_HPP
#define CSV_FAST_FLOAT_BACKEND_HPP

#if defined(CSV_USE_EXTERNAL_FAST_FLOAT)
#include <fast_float/fast_float.h>
#if !defined(FASTFLOAT_VERSION_MAJOR) || FASTFLOAT_VERSION_MAJOR != 9
#error CSV requires fast_float 9.x when using the package's headers
#endif
#define CLASSIFY_SCALAR_FLOAT_FROM_CHARS(first, last, value) \
    ::fast_float::from_chars(first, last, value)
#else
#include "csv_fast_float_v9/fast_float.h"
#define CLASSIFY_SCALAR_FLOAT_FROM_CHARS(first, last, value) \
    ::csv_fast_float_v9::from_chars(first, last, value)
#endif

#endif
