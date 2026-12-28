#include "csv.hpp"

#include <chrono>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
    constexpr size_t row_count = 500000;

    template<typename Write>
    void measure(const char* fixture, const char* api, std::string_view expected, Write write) {
        std::ostringstream output;
        csv::CSVWriter<std::ostringstream> writer(output);
        writer.set_auto_flush(false);
        csv::CSVError error;
        for (int pass = 0; pass < 2; ++pass) {
            // Reuse the stream capacity and writer buffer after warming up.
            output.seekp(0);
            const auto start = std::chrono::steady_clock::now();
            if (!write(writer, error) || !writer.try_flush(error))
                throw std::runtime_error("CSV write failed");
            const auto elapsed = std::chrono::steady_clock::now() - start;
            if (static_cast<size_t>(output.tellp()) != expected.size() || output.str() != expected)
                throw std::runtime_error("CSV output mismatch");
            if (pass) {
                std::cout << fixture << ',' << api << ',' << expected.size() << ','
                          << std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count() << '\n';
            }
        }
    }

    void run(const char* fixture, const char* suffix) {
        const std::string header = "id,city,description,price\n";
        std::string input = header;
        for (size_t i = 0; i < row_count; ++i) {
            input += std::to_string(i);
            input += suffix;
        }

        std::istringstream stream(input);
        csv::CSVReader reader(stream, csv::CSVFormat().delimiter(',').header_row(0).threading(false));
        std::vector<csv::CSVRow> rows(reader.begin(), reader.end());
        if (rows.size() != row_count) throw std::runtime_error("Unexpected row count");
        const csv::DataFrame<> frame(rows);
        const auto body = std::string_view(input).substr(header.size());

        measure(fixture, "try_write_row", body, [&](auto& writer, auto& error) {
            for (const auto& row : rows)
                if (!writer.try_write_row(error, row)) return false;
            return true;
        });
        measure(fixture, "try_write_rows", body, [&](auto& writer, auto& error) {
            return writer.try_write_rows(rows, error);
        });
        measure(fixture, "try_write_frame", input, [&](auto& writer, auto& error) {
            return writer.try_write_frame(frame, error);
        });
        measure(fixture, "write_rows", body, [&](auto& writer, auto&) {
            writer.write_rows(rows);
            return true;
        });
    }
}

int main() {
    std::cout << "fixture,api,bytes,ns\n";
    run("clean", ",Phoenix,blue cotton shirt,12.50\n");
    run("quoted", ",\"Portland, OR\",\"blue \"\"cotton\"\"\nshirt\",12.50\n");
}
