#include <svgplot/svgplot.hpp>

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <utility>
#include <vector>

int main() try {
    constexpr const char* profiles[] = {"Clean", "Quoted", "Multiline"};
    constexpr struct {
        const char* label;
        const char* color;
    } series[] = {
        {"rust-csv (1 thread)", "#b65d32"},
        {"csv-parser (1 thread)", "#6379bd"},
        {"csv-parser (4 workers)", "#278995"},
        {"csv-parser (12 workers)", "#63a64f"},
    };

    svgplot::BarChart plot;
    for (const auto* profile : profiles) {
        std::vector<svgplot::BarSegment> bars;
        for (const auto& config : series) {
            double milliseconds;
            if (!(std::cin >> milliseconds) || !std::isfinite(milliseconds) || milliseconds <= 0) {
                throw std::runtime_error("Expected four positive timings in milliseconds per profile");
            }
            bars.push_back({config.label, milliseconds, config.color});
        }
        plot.grouped_bar(profile, std::move(bars));
    }
    if (std::cin >> std::ws && !std::cin.eof()) {
        throw std::runtime_error("Unexpected data after the last profile");
    }

    svgplot::ChartOptions options;
    options.title = "CSV file to native Trade structs";
    options.y_label = "Median wall time (ms)";
    options.width = 820;
    options.height = 395;
    options.legend.position = svgplot::LegendPosition::Top;
    options.legend.font_size = 13;
    options.y_tick_mode = svgplot::TickMode::Continuous;
    std::cout << plot.render(options).str();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
