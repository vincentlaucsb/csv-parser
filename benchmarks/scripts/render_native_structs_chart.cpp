#include <svgplot/svgplot.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr const char* profiles[] = {"Clean", "Quoted", "Multiline"};
constexpr struct {
    const char* label;
    bool accent;
} benchmark_cases[] = {
    {"rust-csv (1 thread)", false},
    {"csv-parser (1 thread)", true},
    {"csv-parser (4 workers)", true},
    {"csv-parser (12 workers)", true},
    {"Glaze (1 thread)", false},
    {"fast-cpp-csv-parser (1 thread)", false},
};

constexpr double chart_width = 820;
constexpr double label_x = 28;
constexpr double plot_left = 250;
constexpr double plot_right = 695;
constexpr double value_x = 792;
constexpr double row_height = 25;
constexpr double bar_height = 15;
constexpr int tick_count = 6;

struct Ranking {
    std::size_t series_index;
    double throughput;
};

using ProfileRankings = std::array<std::vector<Ranking>, std::size(profiles)>;

SVG::Text* add_text(SVG::SVG& chart, double x, double y, const std::string& text,
                    double size, const char* anchor = "start") {
    auto* label = chart.add_child<SVG::Text>(x, y, text);
    svgplot::detail::style_text(label, size, anchor);
    return label;
}

std::string throughput_label(double throughput) {
    std::ostringstream text;
    if (throughput < 0.001) {
        text << std::setprecision(2);
    } else {
        text << std::fixed << std::setprecision(3);
    }
    text << throughput;
    return text.str();
}

ProfileRankings read_rankings(std::istream& input) {
    ProfileRankings rankings;
    for (std::size_t profile = 0; profile < rankings.size(); ++profile) {
        // Strasser has no multiline result and is last in the other profiles.
        const auto count = std::size(benchmark_cases) - (profile == 2);
        for (std::size_t index = 0; index < count; ++index) {
            double throughput;
            if (!(input >> throughput) || !std::isfinite(throughput) || throughput <= 0) {
                throw std::runtime_error(std::string("Expected positive GB/s results for ") + profiles[profile]);
            }
            rankings[profile].push_back({index, throughput});
        }
        std::stable_sort(rankings[profile].begin(), rankings[profile].end(), [](const auto& a, const auto& b) {
            return a.throughput > b.throughput;
        });
    }
    if (input >> std::ws && !input.eof()) {
        throw std::runtime_error("Unexpected data after the last profile");
    }
    return rankings;
}

void style_chart(SVG::SVG& chart) {
    svgplot::detail::add_common_styles(chart);
    chart.style(".accent").set_attr("fill", "#0969da");
    chart.style(".peer-bar").set_attr("fill", "#7d8590");
    chart.style(".muted").set_attr("fill", "#57606a");
    chart.media_style("(prefers-color-scheme: dark)", ".accent").set_attr("fill", "#58a6ff");
    chart.media_style("(prefers-color-scheme: dark)", ".peer-bar").set_attr("fill", "#8b949e");
    chart.media_style("(prefers-color-scheme: dark)", ".muted").set_attr("fill", "#adbac7");
    chart.style(".grid-line").set_attr("stroke", "var(--svgplot-grid)");
}

void add_heading(SVG::SVG& chart, const svgplot::LinearScale& scale, const std::vector<double>& ticks) {
    add_text(chart, label_x, 35, "CSV file to native structs", 24)->set_attr("font-weight", "700");
    add_text(chart, label_x, 59, "GB/s (higher is faster)", 14)->set_attr("class", "muted");
    for (const double tick : ticks) {
        std::ostringstream label;
        label << std::setprecision(4) << (tick == 0 ? 0.0 : tick);
        add_text(chart, scale.map(tick), 92, label.str(), 13, "middle")
            ->set_attr("class", "muted");
    }
    add_text(chart, value_x, 92, "GB/s", 13, "end")->set_attr("class", "muted");
}

void add_grid_line(SVG::SVG& chart, double x1, double x2, double y1, double y2) {
    chart.add_child<SVG::Line>(x1, x2, y1, y2)->set_attr("class", "grid-line");
}

void add_ranking(SVG::SVG& chart, const svgplot::LinearScale& scale, const Ranking& rank, double center) {
    const auto& config = benchmark_cases[rank.series_index];
    auto* bar = svgplot::detail::add_cartesian_bar(
        chart, scale, {0, rank.throughput}, center - bar_height / 2, bar_height, true);
    bar->set_attr("class", config.accent ? "accent" : "peer-bar");
    const auto value = throughput_label(rank.throughput);
    bar->add_child<SVG::Title>(std::string(config.label) + " " + value + " GB/s");
    auto* label = add_text(chart, label_x, center + 5, config.label, 15);
    auto* amount = add_text(chart, value_x, center + 5, value, 15, "end");
    if (config.accent) {
        label->set_attr("font-weight", "600");
        amount->set_attr("font-weight", "600");
    }
}

double add_profile(SVG::SVG& chart, const svgplot::LinearScale& scale, const std::vector<double>& ticks,
                   const char* profile, const std::vector<Ranking>& rankings, double y) {
    add_grid_line(chart, label_x, value_x, y, y);
    add_text(chart, label_x, y + 23, profile, 16)->set_attr("font-weight", "700");

    const double top = y + 31;
    const double bottom = top + rankings.size() * row_height;
    for (const double tick : ticks) {
        const double x = scale.map(tick);
        add_grid_line(chart, x, x, top, bottom);
    }
    y = top + row_height / 2;
    for (const auto& rank : rankings) {
        add_ranking(chart, scale, rank, y);
        y += row_height;
    }
    return bottom + 12;
}

} // namespace

int main() try {
    const auto rankings = read_rankings(std::cin);
    const auto peak = std::max({rankings[0].front().throughput, rankings[1].front().throughput,
                                rankings[2].front().throughput});
    const svgplot::LinearScale scale(svgplot::LinearScale::nice_domain({0, peak}, tick_count),
                                    {plot_left, plot_right});
    const auto ticks = scale.nice_ticks(tick_count);

    SVG::SVG chart(SVG::SVGAttrib{
        {"xmlns", "http://www.w3.org/2000/svg"},
        {"role", "img"},
        {"aria-label", "CSV file to native structs, ranked by throughput for each fixture"},
    });
    style_chart(chart);
    add_heading(chart, scale, ticks);

    double y = 110;
    for (std::size_t profile = 0; profile < rankings.size(); ++profile) {
        y = add_profile(chart, scale, ticks, profiles[profile], rankings[profile], y);
    }
    add_text(chart, label_x, y + 5, "fast-cpp-csv-parser does not support multiline quoted fields.", 13)
        ->set_attr("class", "muted");
    const std::string height = SVG::to_string(y + 26);
    chart.set_attrs({
        {"width", SVG::to_string(chart_width)},
        {"height", height},
        {"viewBox", "0 0 " + SVG::to_string(chart_width) + " " + height},
    });
    std::cout << svgplot::Chart(std::move(chart)).str();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
