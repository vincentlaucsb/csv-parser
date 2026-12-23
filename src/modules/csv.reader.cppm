module;

#if defined(__MINGW32__) && (defined(__i386__) || defined(__x86_64__))
// Match consumers that include intrinsics before windows.h gives them
// C linkage, including users of Boost.Math.
#include <x86intrin.h>
#endif
#include "internal/csv_callback.hpp"

export module csv.reader;

#include "reader_exports.hpp"
