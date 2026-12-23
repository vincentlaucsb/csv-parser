#include <sstream>
#include <string>
#include <vector>

import csv.reader;

struct Reading {
    double value;
    std::string label;
};

int main() {
    std::istringstream input("label,value\nalpha,1.25\n");
    csv::CSVFormat format;
    format.variable_columns(csv::VariableColumnPolicy::THROW);
    csv::CSVError error;
    if (!format.try_delimiter(',', error)) return 1;
    auto reader = csv::CSVReader::try_open(input, error, format);
    if (!reader || error) return 2;

    std::istringstream extra("id\n1\n2\n");
    auto visitor = csv::CSVReader::try_open(extra, error, format);
    if (!visitor || visitor->for_each_row([](csv::CSVRowView) { return false; })) return 6;
    if (visitor->n_rows() != 1 || visitor->for_each_row([](csv::CSVRowView) {})) return 7;
    if (visitor->n_rows() != 2) return 8;

#if CSV_TEST_EXCEPTIONS && defined(__cpp_impl_reflection)
    // The header order differs from the aggregate's member order.
    std::vector<Reading> rows(*reader);
    if (rows.size() != 1 || rows[0].label != "alpha" || rows[0].value != 1.25) return 3;
#else
    csv::CSVRow row;
    if (!reader->try_read_row(row, error) || error) return 4;
    double value = 0;
    if (!row.try_field(1, error).try_get(value) || error || value != 1.25) return 5;
#endif
    return 0;
}
