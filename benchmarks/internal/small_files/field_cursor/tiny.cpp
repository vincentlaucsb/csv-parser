#include "mixed_record.hpp"
#include <iostream>
#include <iomanip>
#include <vector>

// Time one open, vector collection, and reader teardown per iteration.
int main(int argc, char** argv) {
    if (argc != 3) return 2;
    using Clock = std::chrono::steady_clock;
    auto format = csv::CSVFormat().delimiter(',').header_row(0);
    const auto expected = std::stoul(argv[2]);
    const std::string file = argv[1];
    double elapsed = 0;
    for (int round = -10; round < 250; ++round) {
        auto start = Clock::now();
        std::vector<Mixed> rows = [&] {
            csv::CSVReader reader(file, format);
            return std::vector<Mixed>(reader);
        }();
        if (round >= 0)
            elapsed += std::chrono::duration<double>(Clock::now() - start).count();
        if (rows.size() != expected) return 3;
        int index = 0;
        for (const auto& row : rows)
            if (!verify_mixed(row, ++index)) return 4;
    }
    std::cout << std::setprecision(16) << elapsed / 250 << " " << expected;
#ifdef PROBE
    for (const auto& count : csv::internals::parser::counts) std::cout << " " << count.load();
#endif
    std::cout << "\n";
}
