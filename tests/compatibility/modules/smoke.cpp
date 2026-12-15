#include <sstream>
#include <string>

import csv;

using std::istringstream;
using std::ostringstream;
using std::string;
using csv::CSVError;
using csv::CSVFormat;
using csv::CSVReader;
using csv::CSVRow;
using csv::CSVWriter;

int main() {
    istringstream input("alpha,1.23456\n");
    CSVFormat format;
    CSVError error;
#if CSV_TEST_EXCEPTIONS
    format.delimiter(',').no_header();
    CSVReader reader(input, format);
#else
    if (!format.try_delimiter(',', error)) return 4;
    auto source = CSVReader::try_open(input, error, format.no_header());
    if (!source || error) return 5;
    auto& reader = *source;
#endif

    CSVRow row;
    if (!reader.try_read_row(row, error) || error || row.size() != 2) {
        return 1;
    }
#if CSV_TEST_EXCEPTIONS
    const auto name = row[0].get<string>();
#else
    string name;
    if (!row.try_field(0, error).try_get(name) || error) return 6;
#endif
    if (name != "alpha") {
        return 2;
    }

    // Exercise scalar conversion in the importing translation unit.
    double value = 0;
    if (!row.try_field(1, error).try_get(value) || error || value != 1.23456) return 7;

    ostringstream output;
    CSVWriter<ostringstream> writer = csv::make_csv_writer(output);
    csv::set_decimal_places(2);
    writer.write_row(name, value);
    if (output.str() != "alpha,1.23\n") {
        return 3;
    }

    return 0;
}
