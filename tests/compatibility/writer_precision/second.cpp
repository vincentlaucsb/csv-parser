#include "csv.hpp"
#include <sstream>
#include <string>

std::string write_other() {
    void (*volatile set_precision)(int) = &csv::set_decimal_places;
    set_precision(3);
    std::ostringstream out;
    auto writer = csv::make_csv_writer(out);
    writer.write_row("b", 1.23456);
    return out.str();
}
