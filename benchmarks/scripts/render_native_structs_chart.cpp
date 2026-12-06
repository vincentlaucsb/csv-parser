#include <svgplot/svgplot.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace {

struct Result {
    const char* label;
    bool accent;
    double throughput = 0;
};

constexpr double label_x = 24;
constexpr double plot_left = 258;
constexpr double plot_right = 710;
constexpr double value_x = 796;
constexpr double plot_top = 51;
constexpr double row_height = 27;
constexpr double bar_height = 16;
constexpr int tick_count = 6;

auto read_rankings(std::istream& input) {
    std::array rankings{
        Result{"rust-csv (1 thread)", false},
        Result{"csv-parser (1 thread)", true},
        Result{"csv-parser (4 workers)", true},
        Result{"csv-parser (12 workers)", true},
        Result{"Glaze (1 thread)", false},
        Result{"fast-cpp-csv-parser (1 thread)", false},
    };
    for (auto& result : rankings) {
        if (!(input >> result.throughput) || !std::isfinite(result.throughput) || result.throughput <= 0) {
            throw std::runtime_error(std::string("Expected positive GB/s for ") + result.label);
        }
    }
    if (input >> std::ws && !input.eof()) {
        throw std::runtime_error("Unexpected data after the last benchmark result");
    }
    std::stable_sort(rankings.begin(), rankings.end(), [](const auto& a, const auto& b) {
        return a.throughput > b.throughput;
    });
    return rankings;
}

SVG::Text* add_text(SVG::SVG& chart, double x, double y, const std::string& text,
                    double size, const char* anchor = "start") {
    auto* label = chart.add_child<SVG::Text>(x, y, text);
    svgplot::detail::style_text(label, size, anchor);
    return label;
}

void style_chart(SVG::SVG& chart) {
    svgplot::detail::add_common_styles(chart);
    chart.style(".accent").set_attr("fill", "#0969da");
    chart.style(".peer-bar").set_attr("fill", "#7d8590");
    chart.style(".grid-line").set_attr("stroke", "var(--svgplot-grid)");
    chart.media_style("(prefers-color-scheme: dark)", ".accent").set_attr("fill", "#58a6ff");
    chart.media_style("(prefers-color-scheme: dark)", ".peer-bar").set_attr("fill", "#8b949e");
}

void add_axis(SVG::SVG& chart, const svgplot::LinearScale& scale, double bottom) {
    for (const double tick : scale.nice_ticks(tick_count)) {
        const double x = scale.map(tick);
        chart.add_child<SVG::Line>(x, x, plot_top, bottom)->set_attr("class", "grid-line");
        std::ostringstream label;
        label << std::setprecision(4) << (tick == 0 ? 0.0 : tick);
        add_text(chart, x, bottom + 19, label.str(), 13, "middle");
    }
    add_text(chart, value_x, bottom + 19, "GB/s", 13, "end");
}

void add_ranking(SVG::SVG& chart, const svgplot::LinearScale& scale, const Result& result, double center) {
    std::ostringstream value;
    if (result.throughput >= 0.001) {
        value << std::fixed << std::setprecision(3);
    } else {
        value << std::setprecision(2);
    }
    value << result.throughput;

    auto* bar = svgplot::detail::add_cartesian_bar(
        chart, scale, {0, result.throughput}, center - bar_height / 2, bar_height, true);
    bar->set_attr("class", result.accent ? "accent" : "peer-bar");
    bar->add_child<SVG::Title>(std::string(result.label) + " " + value.str() + " GB/s");
    auto* label = add_text(chart, label_x, center + 5, result.label, 15);
    auto* amount = add_text(chart, value_x, center + 5, value.str(), 15, "end");
    if (result.accent) {
        label->set_attr("font-weight", "600");
        amount->set_attr("font-weight", "600");
    }
}

} // namespace

int main() try {
    const auto rankings = read_rankings(std::cin);
    const svgplot::LinearScale scale(svgplot::LinearScale::nice_domain({0, rankings.front().throughput}, tick_count),
                                    {plot_left, plot_right});
    SVG::SVG chart(SVG::SVGAttrib{
        {"xmlns", "http://www.w3.org/2000/svg"},
        {"role", "img"},
        {"aria-label", "CSV file to native structs, ranked by throughput in GB/s"},
        {"width", "820"},
        {"height", "247"},
        {"viewBox", "0 0 820 247"},
    });
    style_chart(chart);
    add_text(chart, label_x, 32, "CSV file to native structs", 24)->set_attr("font-weight", "700");
    add_axis(chart, scale, plot_top + rankings.size() * row_height);
    double center = plot_top + row_height / 2;
    for (const auto& result : rankings) {
        add_ranking(chart, scale, result, center);
        center += row_height;
    }
    std::cout << svgplot::Chart(std::move(chart)).str();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
