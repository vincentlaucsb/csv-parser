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
    format.delimiter(',').no_header();
    CSVReader reader(input, format);

    CSVRow row;
    CSVError error;
    if (!reader.try_read_row(row, error) || error || row.size() != 2) {
        return 1;
    }
    if (row[0].get<string>() != "alpha") {
        return 2;
    }

    ostringstream output;
    CSVWriter<ostringstream> writer = csv::make_csv_writer(output);
    csv::set_decimal_places(2);
    writer.write_row(row[0].get<string>(), 1.23456);
    if (output.str() != "alpha,1.23\n") {
        return 3;
    }

    return 0;
}
