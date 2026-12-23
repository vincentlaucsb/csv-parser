#include "csv.hpp"

#include <nlohmann/json.hpp>
#include <svgplot/box_plot/box_plot.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <locale>
#include <map>
#include <numeric>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using Json = nlohmann::json;
using Boxes = std::vector<svgplot::BoxPlotRow>;
using Rankings = std::vector<svgplot::RankedBarRow>;
using Samples = std::map<std::int64_t, double>;
constexpr auto zsv_case = "BM_zsv_collect_trade_8col/real_time";

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

std::string path_text(const fs::path& path) {
    const auto utf8 = path.u8string();
    return {reinterpret_cast<const char*>(utf8.data()), utf8.size()};
}

template<typename T>
T parse_number(std::string_view text) {
    T value{};
    const auto end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, value);
    require(result.ec == std::errc{} && result.ptr == end,
            "Invalid number: " + std::string(text));
    return value;
}

bool positive(double value) {
    return std::isfinite(value) && value > 0;
}

bool close(double left, double right) {
    return std::isfinite(left) && std::isfinite(right) &&
        std::abs(left - right) <= std::max(std::abs(left), std::abs(right)) * 1e-9;
}

double median(std::vector<double> values) {
    std::sort(values.begin(), values.end());
    return std::midpoint(values[(values.size() - 1) / 2], values[values.size() / 2]);
}

std::vector<double> timed_samples(const Samples& samples, std::int64_t first, std::int64_t count,
                                  const std::string& error) {
    require(count > 0 && static_cast<std::uint64_t>(count) == samples.size(), error);
    std::vector<double> values;
    for (const auto& [index, value] : samples) {
        require(index == first, error);
        ++first;
        values.push_back(value);
    }
    return values;
}

double sample_median(const Samples& samples, std::int64_t first, std::int64_t count,
                     const std::string& error) {
    return median(timed_samples(samples, first, count, error));
}

Json read_json(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    require(input.is_open(), "Cannot open " + path_text(path));
    try {
        return Json::parse(input);
    } catch (const Json::exception& error) {
        throw std::runtime_error(path_text(path) + ": " + error.what());
    }
}

double number_or_nan(const Json& object, std::string_view field) {
    const auto value = object.find(field);
    return value != object.end() && value->is_number()
        ? value->get<double>() : std::numeric_limits<double>::quiet_NaN();
}

std::int64_t integer(const Json& value) {
    if (value.is_string()) return parse_number<std::int64_t>(value.get_ref<const std::string&>());
    require(value.is_number_integer() &&
            (!value.is_number_unsigned() ||
             value.get<std::uint64_t>() <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())),
            "Expected a signed 64-bit integer");
    return value.get<std::int64_t>();
}

struct Reader {
    const char* id;
    const char* name;
    const char* language;
    int workers = 1;
    bool highlight = false;

    svgplot::RankedBarRow row(double rate, std::string peak = {}) const {
        return {.label = name,
                .sublabel = std::string(language) + " \xC2\xB7 " + std::to_string(workers) +
                    (workers == 1 ? " thread" : " workers"),
                .value = rate, .highlight = highlight, .extra = std::move(peak)};
    }

    std::string case_name(std::string_view workload, const char* timing = "/real_time") const {
        auto benchmark = "BM_" + std::string(id) + std::string(workload);
        if (highlight || std::string_view(id) == "arrow") benchmark += "/" + std::to_string(workers);
        return benchmark + timing;
    }
};

constexpr Reader arrow_readers[] = {
    {"arrow", "Apache Arrow", "C++", 1},
    {"arrow", "Apache Arrow", "C++", 4},
    {"arrow", "Apache Arrow", "C++", 12},
};
constexpr Reader parser_readers[] = {
    {"csv_parser", "csv-parser", "C++", 1, true},
    {"csv_parser", "csv-parser", "C++", 4, true},
    {"csv_parser", "csv-parser", "C++", 12, true},
};
constexpr Reader rust{"rust_csv", "rust-csv", "Rust"};
constexpr Reader strasser{"strasser", "fast-cpp-csv-parser", "C++"};
constexpr Reader glaze{"glaze", "Glaze", "C++"};
constexpr Reader rapidcsv{"rapidcsv", "rapidcsv", "C++"};
constexpr Reader zsv{"zsv", "libzsv compat", "C"};

struct BenchmarkReport {
    Json benchmarks;
    std::int64_t rows;
    std::int64_t bytes;
};

BenchmarkReport read_benchmark_report(const fs::path& path) {
    auto report = read_json(path);
    const auto& context = report.at("context");
    require(context.at("profile") == "quoted", path_text(path) + ": expected quoted profile");
    const auto rows = integer(context.at("fixture_rows"));
    const auto bytes = integer(context.at("input_bytes"));
    require(rows > 0 && bytes > 0, path_text(path) + ": expected positive fixture_rows and input_bytes");
    auto& benchmarks = report.at("benchmarks");
    require(benchmarks.is_array(), path_text(path) + ": expected a benchmarks array");
    return {std::move(benchmarks), rows, bytes};
}

double wall_seconds(const Json& result, const std::string& name) {
    static const std::map<std::string, double> seconds_per_unit{
        {"ns", 1e-9}, {"us", 1e-6}, {"ms", 1e-3}, {"s", 1.0},
    };
    const auto scale = seconds_per_unit.find(result.value("time_unit", ""));
    const auto time = number_or_nan(result, "real_time");
    require(scale != seconds_per_unit.end() && positive(time),
            name + ": invalid Google Benchmark wall time");
    return time * scale->second;
}

// Interpolate elapsed time first so the displayed rate agrees with
// file size divided by median time, including even-sized samples.
svgplot::BoxPlotRow distribution(svgplot::RankedBarRow reader, std::vector<double> times,
                                 double gigabytes = 0) {
    auto row = svgplot::box_plot_row(std::move(reader.label), std::move(times),
                                    std::move(reader.sublabel), reader.highlight);
    if (gigabytes) {
        std::swap(row.low, row.high);
        std::swap(row.q1, row.q3);
        for (auto* value : {&row.low, &row.q1, &row.median, &row.q3, &row.high})
            *value = gigabytes / *value;
    }
    return row;
}

svgplot::BoxPlotRow benchmark_throughput(const Reader& reader, const BenchmarkReport& report,
                                              const std::string& name) {
    Samples samples;
    double reported_median = 0;
    std::int64_t repetitions = 0;
    for (const auto& result : report.benchmarks) {
        if (result.value("run_name", "") != name) continue;
        require(!result.value("error_occurred", false), name + " failed: " + result.value("error_message", ""));
        const bool iteration = result.value("run_type", "") == "iteration";
        const bool aggregate_median = result.value("aggregate_name", "") == "median";
        if (!iteration && !aggregate_median) continue;
        require(number_or_nan(result, "rows") == static_cast<double>(report.rows),
                name + ": row count disagrees with context.fixture_rows");
        const auto seconds = wall_seconds(result, name);
        if (iteration) {
            const auto index = result.find("repetition_index");
            require(index != result.end() && index->is_number_integer() &&
                        samples.emplace(integer(*index), seconds).second,
                    name + ": missing or duplicate repetition index");
            require(close(number_or_nan(result, "bytes_per_second") * seconds,
                          static_cast<double>(report.bytes)),
                    name + ": measured byte count disagrees with context.input_bytes");
        } else {
            require(reported_median == 0, name + ": duplicate median");
            reported_median = seconds;
            repetitions = integer(result.at("repetitions"));
        }
    }

    auto times = timed_samples(samples, 0, repetitions,
                               name + ": missing median or incomplete repetition set");
    require(close(median(times), reported_median),
            name + ": reported median disagrees with recorded repetitions");
    return distribution(reader.row(0), std::move(times), report.bytes / 1e9);
}

Boxes struct_rankings(const fs::path& path, const fs::path& zsv_path, bool archived) {
    const auto report = read_benchmark_report(path);
    const auto separate_zsv = zsv_path.empty() ? BenchmarkReport{} : read_benchmark_report(zsv_path);
    const auto& zsv_report = zsv_path.empty() ? report : separate_zsv;
    require(report.rows == zsv_report.rows && report.bytes == zsv_report.bytes,
            path_text(zsv_path) + ": libzsv and other results used different fixtures");
    Boxes ranks;
    for (const auto& reader : {rust, parser_readers[0], parser_readers[1], parser_readers[2], glaze, strasser}) {
        const auto workload = std::string_view(reader.id) == "csv_parser"
            ? "_collect_trade_vector_8col" : "_collect_trade_8col";
        ranks.push_back(benchmark_throughput(reader, report, reader.case_name(workload)));
    }
    const bool arrow = std::any_of(report.benchmarks.begin(), report.benchmarks.end(), [](const Json& run) {
        return run.value("run_name", "").starts_with("BM_arrow_collect_trade_8col/");
    });
    if (archived || arrow) {
        for (const auto& reader : arrow_readers)
            ranks.push_back(benchmark_throughput(reader, report, reader.case_name("_collect_trade_8col")));
    }
    ranks.push_back(benchmark_throughput(zsv, zsv_report, zsv_case));
    return ranks;
}

std::vector<double> positive_samples(const Json& values, const std::string& name) {
    require(values.is_array() && !values.empty(), name + ": expected a nonempty sample array");
    std::vector<double> samples;
    for (const auto& value : values) {
        require(value.is_number() && positive(value.get<double>()), name + ": expected positive finite samples");
        samples.push_back(value.get<double>());
    }
    return samples;
}

Rankings checksum_rankings(const fs::path& path) {
    const auto report = read_json(path);
    constexpr double bytes = 2186286530;
    require(report.at("fixture_bytes") == bytes && report.at("rows") == 25000000 &&
            report.at("checksum") == "0xaa191d605448819e",
            path_text(path) + ": expected the verified 25-million-row quoted fixture");

    Rankings ranks;
    for (const auto& reader : {parser_readers[0], parser_readers[1], parser_readers[2], rust, strasser, glaze, rapidcsv}) {
        const auto name = reader.case_name("_checksum_all_8col");
        const auto& sample = report.at("benchmarks").at(name);
        auto times = positive_samples(sample.at("elapsed_seconds"), name);
        auto peaks = positive_samples(sample.at("peak_resident_bytes"), name);
        require(times.size() == peaks.size(), name + ": expected paired time and memory samples");
        std::ostringstream peak;
        peak.imbue(std::locale::classic());
        peak << std::fixed << std::setprecision(1) << median(std::move(peaks)) / (1 << 20);
        ranks.push_back(reader.row(bytes / 1e9 / median(std::move(times)), peak.str()));
    }
    return ranks;
}

void init_timing_chart(SVG::SVG& root, double width, double height, const std::string& title,
                       const std::string& subtitle, const std::string& metric) {
    namespace draw = svgplot::detail;
    draw::size_cartesian_plot(root, {0, width, 0, height});
    draw::add_ranked_styles(root, svgplot::Theme::Auto);
    root.add_child<SVG::Title>(title);
    draw::ranked_text(root, 20, 32, title, 22, "start", "ranked-title", true);
    draw::ranked_text(root, 20, 55, subtitle, 14, "start", "ranked-muted");
    draw::ranked_text(root, width - 20, 31, metric + " \xC2\xB7 lower is better", 15, "end", "ranked-muted");
}

std::string small_file_chart(const fs::path& path, const std::string& subtitle) {
    std::map<std::pair<std::string, int>, Samples> samples;
    std::map<std::string, bool> rounded;
    std::ifstream input(path, std::ios::binary);
    require(input.is_open(), "Cannot open " + path_text(path));
    csv::CSVReader csv_reader(input, csv::CSVFormat().variable_columns(csv::VariableColumnPolicy::THROW));
    for (const auto& row : csv_reader) {
        const auto round = row["round"].get<std::int64_t>();
        const auto reads = row["reads"].get<int>();
        const auto ns = row["ns"].get<double>();
        const auto name = row["reader"].get<std::string>();
        const auto count = row["rounded_prices"].get<int>();
        const auto rows = row["rows"].get<int>();
        require((rows == 30 || rows == 1177) && reads > 0 && positive(ns) &&
                count >= 0 && count <= static_cast<std::int64_t>(rows) * reads &&
                samples[{name, rows}].emplace(round, ns / reads / 1000).second,
                "Invalid small-file measurement or duplicate round");
        if (count) rounded[name] = true;
    }
    require(samples.size() == 6, "Expected three readers at both file sizes");
    const auto rounds = static_cast<std::int64_t>(samples.begin()->second.size());
    require(rounds % 6 == 0, "Incomplete small-file rotation");
    Boxes boxes;
    for (const auto rows : {30, 1177}) {
        // Keep each reader on the same line across both file sizes.
        for (const auto& reader : {parser_readers[0], glaze, strasser}) {
            auto label = reader.row(0);
            if (rounded[reader.id]) label.label += '*';
            label.sublabel.clear();
            boxes.push_back(distribution(label,
                timed_samples(samples.at({reader.id, rows}), 0, rounds, "Missing small-file measurements")));
        }
    }
    const double fastest = std::ranges::min_element(boxes, {}, &svgplot::BoxPlotRow::low)->low;
    const double slowest = std::ranges::max_element(boxes, {}, &svgplot::BoxPlotRow::high)->high;
    return svgplot::box_plot(boxes, {
        .title = "Load a small CSV into native structs", .subtitle = subtitle,
        .unit = "\xC2\xB5s", .note = "lower is better", .sample_label = "round means",
        .panel_titles = {"30 rows (2.3 KB)", "1,177 rows (100 KB)"}, .row_heading = "Reader",
        .logarithmic = slowest / fastest > 10
    }).str();
}

Boxes vehicle_rankings(const fs::path& path, bool require_all_peers) {
    constexpr std::int64_t bytes = 1447955215;
    using Engine = std::pair<std::string, int>;
    const std::vector<std::pair<Engine, Reader>> readers{
        {{"cpp", 1}, parser_readers[0]}, {{"cpp", 4}, parser_readers[1]},
        {{"cpp", 12}, parser_readers[2]}, {{"rust", 1}, rust},
        {{"arrow", 1}, arrow_readers[0]}, {{"arrow", 4}, arrow_readers[1]}, {{"arrow", 12}, arrow_readers[2]},
        {{"glaze", 1}, glaze}, {{"rapidcsv", 1}, rapidcsv}, {{"zsv", 1}, zsv}, {{"strasser", 1}, strasser},
    };
    std::map<Engine, Samples> samples;
    for (const auto& [engine, reader] : readers) samples.emplace(engine, Samples{});

    std::ifstream input(path, std::ios::binary);
    require(input.is_open(), "Cannot open " + path_text(path));
    csv::CSVFormat format;
    format.delimiter(',').variable_columns(csv::VariableColumnPolicy::THROW);
    csv::CSVReader csv_reader(input, format);
    for (const auto& row : csv_reader) {
        if (row["dataset"].get_sv() != "vehicles" || row["workload"].get_sv() != "id") continue;
        require(parse_number<std::int64_t>(row["bytes"].get_sv()) == bytes &&
                parse_number<std::int64_t>(row["rows"].get_sv()) == 426880 &&
                parse_number<std::int64_t>(row["min"].get_sv()) == 7207408119 &&
                parse_number<std::int64_t>(row["max"].get_sv()) == 7317101084 &&
                parse_number<std::int64_t>(row["sum"].get_sv()) == 3121127414417683,
                path_text(path) + ": vehicle ID aggregate differs from the reference");
        const Engine engine{row["engine"].get<std::string>(), parse_number<int>(row["workers"].get_sv())};
        const auto runs = samples.find(engine);
        require(runs != samples.end(), path_text(path) + ": unknown vehicle engine or worker count");
        const auto run = parse_number<std::int64_t>(row["run"].get_sv());
        const auto seconds = parse_number<double>(row["seconds"].get_sv());
        require(positive(seconds) && runs->second.emplace(run, seconds).second,
                path_text(path) + ": invalid vehicle timing or duplicate run");
    }

    // Allow previous eight- and sixteen-round reports via --results.
    const auto runs_per_reader = samples.at({"cpp", 1}).size();
    require(runs_per_reader == 10 || (!require_all_peers && (runs_per_reader == 8 || runs_per_reader == 16)),
            path_text(path) + ": unexpected vehicle ID repetition count");
    Boxes ranks;
    for (const auto& [engine, reader] : readers) {
        if (engine.first == "rapidcsv" && samples.at(engine).empty()) continue;
        // Earlier comparison archives contain only csv-parser and rust-csv.
        if (!require_all_peers && samples.at(engine).empty() && engine.first != "cpp" && engine.first != "rust") continue;
        auto times = timed_samples(samples.at(engine), 1, static_cast<std::int64_t>(runs_per_reader),
            path_text(path) + ": missing or inconsistent vehicle ID aggregation runs");
        ranks.push_back(distribution(reader.row(0), std::move(times), bytes / 1e9));
    }
    return ranks;
}

// Analysis reports use round zero for warmup and four balanced process runs.
std::vector<double> measured_seconds(const Json& report, const std::string& name, const std::string& task) {
    Samples samples;
    for (const auto& run : report.at("samples")) {
        if (run.at("engine") != name || run.at("task") != task) continue;
        const auto seconds = number_or_nan(run, "seconds");
        require(positive(seconds) && samples.emplace(integer(run.at("round")), seconds).second,
                "Invalid timing or repeated round for " + name);
    }
    require(samples.erase(0) == 1, "Missing warmup for " + name);
    return timed_samples(samples, 1, 4, "Incomplete measurements for " + name);
}

struct DocumentTime {
    Reader reader;
    double load;
    double total;
};

DocumentTime document_time(const Json& report, const Reader& reader) {
    const auto name = reader.case_name(reader.highlight ? "_dataframe_load_and_csvwriter_save"
                                                        : "_document_load_and_save", "/manual_time");
    Samples loads, totals;
    for (const auto& run : report.at("samples")) {
        if (run.at("name") != name) continue;
        const auto round = integer(run.at("round"));
        const auto total = wall_seconds(run, name);
        const auto load = number_or_nan(run, "load_ms") / 1000;
        const auto rest = number_or_nan(run, "edit_save_teardown_ms") / 1000;
        require(run.at("rows") == report.at("rows") && run.at("iterations") == 1 &&
                run.at("saved_sha256") == report.at("expected_sha256"), "Invalid document output for " + name);
        require(positive(load) && positive(rest) && close(load + rest, total) &&
                totals.emplace(round, total).second, "Invalid split or repeated round for " + name);
        loads.emplace(round, load);
    }
    require(totals.erase(0) == 1, "Missing warmup or split timings for " + name);
    loads.erase(0);
    const auto error = "Expected six measured round trips for " + name;
    return {reader, sample_median(loads, 1, 6, error), sample_median(totals, 1, 6, error)};
}

std::string document_chart(const fs::path& path, const std::string& subtitle) {
    const auto report = read_json(path);
    require(integer(report.at("input_bytes")) == 431812901 && integer(report.at("rows")) == 5000000,
            "Unexpected DataFrame fixture");
    const auto baseline = document_time(report, rapidcsv);
    const DocumentTime bars[] = {document_time(report, parser_readers[0]),
                                 document_time(report, parser_readers[2]), baseline};
    const auto label = [](double value, const char* suffix = " s") {
        std::ostringstream text;
        text.imbue(std::locale::classic());
        text << std::fixed << std::setprecision(2) << value << suffix;
        return text.str();
    };

    // Use svgplot's drawing primitives so both measured endpoints can
    // carry labels. A ranked chart would sort the six endpoints apart.
    namespace draw = svgplot::detail;
    draw::ranked_validate_text(subtitle);
    const double width = std::max(800.0, draw::ranked_text_width(subtitle, 14) + 40);
    constexpr double bottom = 485;
    const svgplot::LinearScale y({0, std::ranges::max(bars, {}, &DocumentTime::total).total}, {bottom, 165});
    SVG::SVG root;
    const auto title = "Load, edit and save a CSV";
    init_timing_chart(root, width, bottom + 60, title, subtitle, "Seconds");
    root.style(".ranked-chart .load").set_attr("fill", "#1764ad");
    root.style(".ranked-chart .save").set_attr("fill", "#75cfbc");
    root.style(".ranked-chart .load-label").set_attr("fill", "#ffffff");
    root.style(".ranked-chart .speedup").set_attr("fill", "var(--ranked-highlight)");
    for (const auto* css : {".ranked-chart .speedup", ".ranked-chart .total"}) {
        root.style(css).set_attrs({{"stroke", "var(--ranked-background)"}, {"stroke-width", "5px"},
                                   {"paint-order", "stroke"}, {"stroke-linejoin", "round"}});
    }
    root.add_child<SVG::Rect>(20, 75, 16, 16)->set_attr("class", "load");
    root.add_child<SVG::Rect>(110, 75, 16, 16)->set_attr("class", "save");
    draw::ranked_text(root, 44, 88, "Load", 15, "start", "key");
    draw::ranked_text(root, 134, 88, "Edit, save and close", 15, "start", "key");
    draw::ranked_text(root, width - 20, 88, "Speedup vs. rapidcsv for the full round trip",
                      14, "end", "speedup", true);
    for (const auto tick : y.nice_ticks(5)) {
        root.add_child<SVG::Line>(54, width - 20, y.map(tick), y.map(tick))->set_attr("class", "ranked-grid");
        draw::ranked_text(root, 43, y.map(tick) + 5, draw::ranked_value(tick, {}), 14, "end", "ranked-muted");
    }

    std::string description = title;
    const double slot = (width - 74) / std::size(bars);
    for (std::size_t i = 0; i < std::size(bars); ++i) {
        const auto& [reader, load, total] = bars[i];
        const double x = 54 + (i + 0.5) * slot;
        const auto workers = std::to_string(reader.workers) +
            (reader.workers > 1 ? " workers" : reader.highlight ? " worker" : " thread");
        // Stack to the median total, since the two phase medians need
        // not sum to the median of the complete runs.
        draw::add_cartesian_bar(root, y, {0, load}, x - 74, 148, false)->set_attr("class", "load");
        draw::add_cartesian_bar(root, y, {load, total}, x - 74, 148, false)->set_attr("class", "save");
        const auto total_label = label(total);
        const auto load_label = label(load);
        draw::ranked_text(root, x, y.map(total) - 10, total_label + " total", 18, "middle", "total", true);
        const bool fits = bottom - y.map(load) >= 18;
        draw::ranked_text(root, x, fits ? std::midpoint(bottom, y.map(load)) + 5 : bottom + 16,
                          load_label, 15, "middle", fits ? "load-label" : "ranked-muted", true);
        draw::ranked_text(root, x, bottom + (fits ? 24 : 34), reader.name, 17, "middle", "reader", true);
        draw::ranked_text(root, x, bottom + (fits ? 44 : 53), workers, 15, "middle", "ranked-muted");
        description += std::string(". ") + reader.name + ", " + workers + ", load " +
                       load_label + ", total " + total_label;
        if (reader.highlight) {
            const auto speedup = label(baseline.total / total, "\xC3\x97");
            draw::ranked_text(root, x, y.map(total) - 39, speedup, 24, "middle", "speedup", true);
            description += ", " + speedup + " speedup vs. rapidcsv for the full round trip";
        }
    }
    root.set_attrs({{"role", "img"}, {"aria-label", description}});
    return svgplot::Chart(std::move(root)).str();
}

Boxes analysis_rankings(const fs::path& path, const std::string& dataset, bool profile, bool archived) {
    const auto report = read_json(path);
    const auto bytes = integer(report.at("input_bytes"));
    require(report.at("dataset") == dataset && bytes > 0 && integer(report.at("rows")) > 0,
            "Unexpected analysis dataset");
    const auto task = profile ? "profile" : dataset;
    Boxes ranks;
    const auto add = [&](const std::string& name, const Reader& reader) {
        auto times = measured_seconds(report, name, task);
        ranks.push_back(distribution(reader.row(0), std::move(times), bytes / 1e9));
    };
    // Custom reports can predate callbacks or omit optional libraries.
    // Require complete worker series whenever a reader is present.
    const auto& samples = report.at("samples");
    const auto includes = [&](std::string_view prefix) {
        return std::any_of(samples.begin(), samples.end(), [&](const Json& run) {
            return run.at("task") == task && run.at("engine").get<std::string>().starts_with(prefix);
        });
    };
    const bool callback = profile && (archived || includes("callback"));
    for (const auto& reader : parser_readers)
        add((callback ? "callback" : "cpp") + std::to_string(reader.workers), reader);
    if (archived || includes("arrow")) {
        for (const auto& reader : arrow_readers)
            add("arrow" + std::to_string(reader.workers), reader);
    }
    if (includes("rapidcsv")) add("rapidcsv", rapidcsv);
    add("rust", rust);
    add("glaze", glaze);
    add("zsv", zsv);
    if (!profile) add("strasser", strasser);
    return ranks;
}


constexpr std::string_view usage =
    "Usage: render_benchmark_charts [--chart structs|checksum|vehicles|small-files|dataframe|import-profile|payroll-frequency|quoted-frequency]\n"
    "       [--results FILE] [--zsv-results FILE] [--output FILE] [--subtitle TEXT]\n"
    "Run from the repository root. The default generates the README charts.\n"
    "Overrides require --chart. --zsv-results applies only to structs.\n";

struct Arguments {
    std::string chart;
    fs::path results;
    fs::path zsv_results;
    fs::path output;
    std::optional<std::string> subtitle;
};

Arguments parse_arguments(int argc, fs::path::value_type** argv) {
    Arguments args;
    const fs::path option_prefix("--");
    for (int i = 1; i < argc; ++i) {
        const auto option = path_text(argv[i]);
        require(i + 1 < argc && !fs::path(argv[i + 1]).native().starts_with(option_prefix.native()),
                "Expected a value for " + option);
        const fs::path value(argv[++i]);
        if (option == "--chart") args.chart = path_text(value);
        else if (option == "--results") args.results = value;
        else if (option == "--zsv-results") args.zsv_results = value;
        else if (option == "--output") args.output = value;
        else if (option == "--subtitle") args.subtitle = path_text(value);
        else throw std::runtime_error("Unknown option " + option);
    }
    require(args.chart.empty() || args.chart == "structs" || args.chart == "checksum" || args.chart == "vehicles" ||
            args.chart == "dataframe" || args.chart == "import-profile" || args.chart == "small-files" ||
            args.chart == "payroll-frequency" || args.chart == "quoted-frequency",
            "Unknown chart " + args.chart);
    require(!args.chart.empty() ||
                (args.results.empty() && args.zsv_results.empty() && args.output.empty() && !args.subtitle),
            "Overrides require --chart");
    require(args.zsv_results.empty() || args.chart == "structs", "--zsv-results applies only to structs");
    return args;
}

std::string chart_subtitle(const Arguments& args, const char* archived_subtitle) {
    return args.subtitle.value_or(args.results.empty() && args.zsv_results.empty() ? archived_subtitle : "");
}

void write_svg(const fs::path& output, const std::string& svg) {
    if (output.has_parent_path()) fs::create_directories(output.parent_path());
    std::ofstream file(output, std::ios::binary);
    file << svg;
    file.close();
    require(!file.fail(), "Cannot write " + path_text(output));
}

bool display_megabytes(const auto& ranks, auto metric) {
    std::map<std::string_view, double> fastest_by_library;
    for (const auto& row : ranks) {
        auto& fastest = fastest_by_library[row.label];
        fastest = std::max(fastest, row.*metric);
    }
    const auto slower = std::count_if(fastest_by_library.begin(), fastest_by_library.end(),
                                      [](const auto& library) { return library.second < 1.0; });
    return static_cast<std::size_t>(slower) > fastest_by_library.size() / 2;
}

void write_chart(Boxes rows, const std::string& title, const std::string& subtitle, const fs::path& output) {
    const bool megabytes = display_megabytes(rows, &svgplot::BoxPlotRow::median);
    if (megabytes) {
        for (auto& row : rows) {
            row.low *= 1000;
            row.q1 *= 1000;
            row.median *= 1000;
            row.q3 *= 1000;
            row.high *= 1000;
        }
    }
    std::stable_sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.median > b.median; });
    write_svg(output, svgplot::box_plot(rows, {
        .title = title, .subtitle = subtitle, .unit = megabytes ? "MB/s" : "GB/s",
        .note = "higher is better", .sample_label = "runs"
    }).str());
}

void write_chart(Rankings ranks, std::string title, std::string subtitle, const fs::path& output,
                 std::string extra_heading = {}) {
    const bool use_megabytes = display_megabytes(ranks, &svgplot::RankedBarRow::value);
    if (use_megabytes) {
        for (auto& row : ranks) row.value *= 1000.0;
    }
    auto svg = svgplot::ranked_bar_chart(std::move(ranks), {
        .title = std::move(title), .subtitle = std::move(subtitle), .unit = use_megabytes ? "MB/s" : "GB/s",
        .extra_heading = std::move(extra_heading),
    }).str();
    // GitHub scales the whole SVG to the README column. Keep secondary text legible
    // in the image itself so the same styles apply in light and dark mode.
    svg.insert(svg.rfind("</svg>"), R"(<style>
    .ranked-label { font-size: 17px; transform: translateY(-2px); }
    .ranked-value, .ranked-extra { font-size: 16px; }
    .ranked-subtitle { font-size: 14px; }
    .ranked-sublabel, .ranked-extra-heading, .ranked-tick { font-size: 13px; }
    .ranked-sublabel { transform: translateY(1px); }
</style>
)");
    write_svg(output, svg);
}

} // namespace

#if defined(_WIN32) && !defined(__CYGWIN__)
int wmain(int argc, wchar_t** argv) try {
#else
int main(int argc, char** argv) try {
#endif
    if (argc == 2 && fs::path(argv[1]) == "--help") {
        std::cout << usage;
        return 0;
    }
    const auto args = parse_arguments(argc, argv);
    const fs::path comparisons("benchmarks/comparisons");
    const fs::path quoted("results/25000000_rows/quoted");
    const fs::path assets("docs/assets");
    // svgplot sizes ranked charts to fit the subtitle. A compact hardware line
    // leaves more of the README width for the labels and the measurements.
    constexpr auto quoted_subtitle =
        "2.19 GB quoted CSV \xC2\xB7 warm cache \xC2\xB7 i5-12400 \xC2\xB7 WD40EZAZ HDD"
        " \xC2\xB7 MSVC 19.51 / rustc 1.95.0";
    constexpr auto vehicle_subtitle =
        "1.45 GB vehicles.csv \xC2\xB7 warm cache \xC2\xB7 i5-12400 \xC2\xB7 WD40EZAZ HDD"
        " \xC2\xB7 MSVC 19.51 / rustc 1.95.0";
    constexpr auto desktop =
        " \xC2\xB7 warm cache \xC2\xB7 i5-12400 \xC2\xB7 WD40EZAZ HDD \xC2\xB7 MSVC 19.51";
    const std::string generated = std::string("5M quoted records") + desktop;
    if (args.chart.empty() || args.chart == "dataframe") {
        const auto path = args.results.empty() ? comparisons / "dataframe_roundtrip/results/desktop-split.json" : args.results;
        write_svg(args.output.empty() ? assets / "dataframe-roundtrip.svg" : args.output,
                  document_chart(path, chart_subtitle(args, generated.c_str())));
    }
    const auto analysis = [&](const char* chart, const char* dataset, const char* title, bool profile) {
        if (!args.chart.empty() && args.chart != chart) return;
        const auto file = comparisons / "analysis/results" / (std::string(dataset) + ".json");
        auto ranks = analysis_rankings(args.results.empty() ? file : args.results, dataset, profile, args.results.empty());
        const std::string subtitle = (std::string_view(dataset) == "quoted" ? generated
            : std::string("246,497 CA payroll records") + desktop) + " / rustc 1.95.0";
        write_chart(std::move(ranks), title, chart_subtitle(args, subtitle.c_str()),
                    args.output.empty() ? assets / (std::string(chart) + ".svg") : args.output);
    };
    analysis("import-profile", "quoted", "Profile every field before import", true);
    analysis("payroll-frequency", "payroll", "Count entities and positions", false);
    analysis("quoted-frequency", "quoted", "Count states and quantities", false);

    if (args.chart.empty() || args.chart == "structs") {
        auto ranks = struct_rankings(
            args.results.empty() ? comparisons / "native_structs" / quoted / "native_structs_vector.json" : args.results,
            args.zsv_results, args.results.empty());
        write_chart(std::move(ranks), "CSV file to native structs", chart_subtitle(args, quoted_subtitle),
                    args.output.empty() ? assets / "file-to-native-structs.svg" : args.output);
    }
    if (args.chart == "checksum") {
        auto ranks = checksum_rankings(args.results.empty()
            ? comparisons / "all_columns_checksum" / quoted / "all_columns_checksum.json" : args.results);
        write_chart(std::move(ranks), "Checksum of all CSV fields", chart_subtitle(args, quoted_subtitle),
                    args.output.empty() ? assets / "all-fields-checksum.svg" : args.output, "Peak MiB");
    }
    if (args.chart.empty() || args.chart == "vehicles") {
        const bool archived = args.results.empty();
        auto ranks = vehicle_rankings(archived ? comparisons / "vehicle_ids/results/vehicle-id-aggregation.csv" : args.results, archived);
        write_chart(std::move(ranks), "Aggregate vehicle listing IDs", chart_subtitle(args, vehicle_subtitle),
                    args.output.empty() ? assets / "vehicle-id-aggregation.svg" : args.output);
    }
    if (args.chart.empty() || args.chart == "small-files") {
        const auto path = args.results.empty() ? comparisons / "small_files/results/mixed.csv" : args.results;
        const auto subtitle = std::string("10 fields per row, 1 thread") + desktop;
        write_svg(args.output.empty() ? assets / "small-files.svg" : args.output,
                  small_file_chart(path, chart_subtitle(args, subtitle.c_str())));
    }
    return 0;
} catch (const std::exception& error) {
    std::cerr << "render_benchmark_charts: " << error.what() << '\n';
    return 1;
}
