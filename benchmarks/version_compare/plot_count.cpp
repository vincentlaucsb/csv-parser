#include <svgplot/svgplot.hpp>

#include <fstream>
#include <map>
#include <string>
#include <vector>

int main(int argc, char** argv) {
    if (argc != 3) return 1;
    std::ifstream data(argv[1]);
    std::map<std::string, std::vector<svgplot::Point>> series;
    std::string version;
    double workers, throughput;
    while (data >> version >> workers >> throughput) {
        series[version].push_back({workers, throughput});
    }

    svgplot::ChartOptions options;
    options.title = "vehicles.csv row and field count";
    options.x_label = "Parser workers";
    options.y_label = "Median throughput (GB/s)";
    options.width = 850;
    options.height = 430;
    options.legend.position = svgplot::LegendPosition::Top;
    options.x_domain = svgplot::Bounds{0, 13};
    for (int count : {1, 4, 8, 12}) {
        options.x_tick_labels.push_back({static_cast<double>(count), std::to_string(count)});
    }

    svgplot::LineChart chart;
    chart.series("5.0.0", series.at("5.0.0"), "#5c6877");
    chart.series("Per-window coordinator", series.at("per-window"), "#a95d15");
    chart.series("Persistent coordinator", series.at("persistent"), "#1672ad");
    chart.render(options).save(argv[2]);
}
