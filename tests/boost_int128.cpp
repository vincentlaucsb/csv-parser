//! [Boost Int128 Conversion]
#include "csv.hpp"
#include <boost/int128/int128.hpp>
#include <limits>

namespace csv {
template<>
inline bool CSVField::try_get<boost::int128::int128>(
    boost::int128::int128& out, CSVConversionError& error) const noexcept {
    using boost::int128::int128;
    using boost::int128::uint128;
    using Limits = std::numeric_limits<int128>;

    const auto text = get_sv();
    error = CSVConversionError::NotANumber;
    if (text.empty()) return false;
    const bool negative = text[0] == '-';
    const size_t first = (negative || text[0] == '+') ? 1 : 0;
    if (first == text.size()) return false;

    const uint128 limit = uint128((Limits::max)()) + (negative ? 1 : 0);
    const uint128 cutoff = limit / 10;
    const uint128 last_digit = limit % 10;
    uint128 magnitude = 0;
    for (size_t i = first; i < text.size(); ++i) {
        if (text[i] < '0' || text[i] > '9') return false;
        const uint128 digit = text[i] - '0';
        if (magnitude > cutoff || (magnitude == cutoff && digit > last_digit)) {
            error = CSVConversionError::Overflow;
            return false;
        }
        magnitude = magnitude * 10 + digit;
    }

    if (negative && magnitude == limit) out = (Limits::min)();
    else out = negative ? -int128(magnitude) : int128(magnitude);
    error = CSVConversionError::None;
    return true;
}
} // namespace csv
//! [Boost Int128 Conversion]

#include <cassert>
#include <iostream>

int main() {
    //! [Boost Int128 Usage]
    const csv::CSVField field("18446744073709551617");
    boost::int128::int128 id = 0;
    csv::CSVConversionError error;
    if (!field.try_get(id, error)) {
        std::cerr << csv::csv_conversion_error_message(error) << '\n';
        return 1;
    }
    //! [Boost Int128 Usage]
    using boost::int128::int128;
    using csv::CSVConversionError;
    using csv::CSVField;

    assert(error == CSVConversionError::None);
    assert(id == (int128{1} << 64) + 1);
#if CSV_EXCEPTIONS_ENABLED
    assert(field.get<int128>() == id);
#endif

    assert(CSVField("+00042").try_get(id) && id == 42);
    assert(CSVField("-7").try_get(id) && id == -7);
    assert(CSVField("-0").try_get(id) && id == 0);
    assert(CSVField("170141183460469231731687303715884105727").try_get(id));
    assert(id == (std::numeric_limits<int128>::max)());
    assert(CSVField("-170141183460469231731687303715884105728").try_get(id));
    assert(id == (std::numeric_limits<int128>::min)());

    const auto rejects = [&](const char* text, CSVConversionError expected) {
        id = 42;
        error = CSVConversionError::None;
        assert(!CSVField(text).try_get(id, error));
        assert(error == expected);
        assert(id == 42);
#if CSV_EXCEPTIONS_ENABLED
        try {
            (void)CSVField(text).get<int128>();
            assert(false && "get<int128>() must reject invalid input");
        } catch (const std::runtime_error&) {
        }
#endif
    };
    rejects("170141183460469231731687303715884105728", CSVConversionError::Overflow);
    rejects("-170141183460469231731687303715884105729", CSVConversionError::Overflow);
    for (const char* text : {"", "+", "-", " 1", "1 ", "1.0", "1e2", "42x"})
        rejects(text, CSVConversionError::NotANumber);
}
