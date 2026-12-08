#ifdef APP_INCLUDE_FIRST
#include <fast_float/fast_float.h>
#endif

#include "csv.hpp"

#ifndef CLASSIFY_SCALAR_FLOAT_BACKEND_HEADER
#error "The linked CMake consumer must inherit the floating-point backend"
#endif
#ifndef APP_INCLUDE_FIRST
#if APP_FAST_FLOAT_MAJOR == 9 && !defined(FASTFLOAT_VERSION_MAJOR)
#error "CSV must use the application's compatible fast_float"
#elif APP_FAST_FLOAT_MAJOR != 9 && defined(FASTFLOAT_VERSION_MAJOR)
#error "The bundled copy must leave the public fast_float headers and macros available"
#endif
#include <fast_float/fast_float.h>
#endif

#include <sstream>

static_assert(FASTFLOAT_VERSION_MAJOR == APP_FAST_FLOAT_MAJOR, "CSV replaced the application's fast_float");

int main() {
    const char text[] = "1.25";
    double app_value = 0;
    const auto result = fast_float::from_chars(text, text + 4, app_value);
    if (result.ptr != text + 4 || result.ec != std::errc{} || app_value != 1.25) return 1;

    double csv_value = 0;
    csv::CSVError error;
    std::istringstream source("value\n2.5\n");
    auto reader = csv::CSVReader::try_open(source, error, csv::CSVFormat());
    if (!reader) return 2;
    auto binding = reader->try_bind_columns(error, csv::column("value", csv_value));
    return !error && reader->try_read_row(binding, error) && csv_value == 2.5 ? 0 : 3;
}
