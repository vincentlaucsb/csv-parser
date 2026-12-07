#pragma once

#include <rapidcsv.h>

#include <string>
#include <string_view>

namespace csv_bench {
    struct RapidcsvFieldView {
        std::string_view text;
    };
}

namespace rapidcsv {
    // GetCell's custom converter can borrow the decoded field directly.
    template<>
    inline void Converter<csv_bench::RapidcsvFieldView>::ToVal(
        const std::string& field, csv_bench::RapidcsvFieldView& view) const {
        view.text = field;
    }
}
