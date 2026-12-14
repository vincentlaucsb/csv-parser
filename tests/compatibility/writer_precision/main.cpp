#include "csv.hpp"
#include <iostream>
#include <sstream>
#include <string>

std::string write_other();

static std::string write_here() {
    void (*volatile set_precision)(int) = &csv::set_decimal_places;
    set_precision(2);
    std::ostringstream out;
    auto writer = csv::make_csv_writer(out);
    writer.write_row("a", 1.23456f);
    return out.str();
}

int main() {
    const auto a = write_here();
    const auto b = write_other();
    if (a == "a,1.23\n" && b == "b,1.235\n") return 0;
    std::cerr << "wanted a,1.23 and b,1.235; got: " << a << b;
    return 1;
}
