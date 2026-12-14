#include "csv.hpp"

#include <nlohmann/json.hpp>
#include <svgplot/bar_chart/ranked.hpp>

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

double sample_median(const Samples& samples, std::int64_t first, std::int64_t count,
                     const std::string& error) {
    require(count > 0 && static_cast<std::uint64_t>(count) == samples.size(), error);
    std::vector<double> values;
    for (const auto& [index, value] : samples) {
        require(index == first, error);
        ++first;
        values.push_back(value);
    }
    return median(std::move(values));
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

    svgplot::RankedBarRow row(double rate, std::string peak = {}, const char* operation = nullptr) const {
        return {.label = name,
                .sublabel = std::string(operation ? operation : language) + " \xC2\xB7 " + std::to_string(workers) +
                    (workers == 1 ? " thread" : " workers"),
                .value = rate, .highlight = highlight, .extra = std::move(peak)};
    }

    std::string case_name(std::string_view workload) const {
        auto benchmark = "BM_" + std::string(id) + std::string(workload);
        if (highlight) benchmark += "/" + std::to_string(workers);
        return benchmark + "/real_time";
    }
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

double benchmark_throughput(const BenchmarkReport& report, const std::string& name) {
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

    const auto measured_median = sample_median(samples, 0, repetitions,
                                               name + ": missing median or incomplete repetition set");
    require(close(measured_median, reported_median),
            name + ": reported median disagrees with recorded repetitions");
    return static_cast<double>(report.bytes) / 1e9 / reported_median;
}

Rankings struct_rankings(const fs::path& path, const fs::path& zsv_path) {
    const auto report = read_benchmark_report(path);
    const auto separate_zsv = zsv_path.empty() ? BenchmarkReport{} : read_benchmark_report(zsv_path);
    const auto& zsv_report = zsv_path.empty() ? report : separate_zsv;
    require(report.rows == zsv_report.rows && report.bytes == zsv_report.bytes,
            path_text(zsv_path) + ": libzsv and other results used different fixtures");
    Rankings ranks;
    for (const auto& reader : {rust, parser_readers[0], parser_readers[1], parser_readers[2], glaze, strasser}) {
        const auto workload = std::string_view(reader.id) == "csv_parser"
            ? "_collect_trade_vector_8col" : "_collect_trade_8col";
        ranks.push_back(reader.row(benchmark_throughput(report, reader.case_name(workload))));
    }
    ranks.push_back(zsv.row(benchmark_throughput(zsv_report, zsv_case)));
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

Rankings vehicle_rankings(const fs::path& path, bool require_all_peers) {
    constexpr std::int64_t bytes = 1447955215;
    using Engine = std::pair<std::string, int>;
    const std::vector<std::pair<Engine, Reader>> readers{
        {{"cpp", 1}, parser_readers[0]}, {{"cpp", 4}, parser_readers[1]},
        {{"cpp", 12}, parser_readers[2]}, {{"rust", 1}, rust},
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

    // The current archive rotates all eight configurations in both directions.
    // Earlier reports supplied with --results used eight passes.
    const auto runs_per_reader = samples.at({"cpp", 1}).size();
    require(runs_per_reader == 16 || (!require_all_peers && runs_per_reader == 8),
            path_text(path) + ": unexpected vehicle ID repetition count");
    Rankings ranks;
    for (const auto& [engine, reader] : readers) {
        // Earlier comparison archives contain only csv-parser and rust-csv.
        if (!require_all_peers && samples.at(engine).empty() && engine.first != "cpp" && engine.first != "rust") continue;
        const auto seconds = sample_median(samples.at(engine), 1, static_cast<std::int64_t>(runs_per_reader),
            path_text(path) + ": missing or inconsistent vehicle ID aggregation runs");
        ranks.push_back(reader.row(static_cast<double>(bytes) / 1e9 / seconds));
    }
    return ranks;
}

// The document and analysis reports use round zero for warmup and four
// balanced process runs. Preserve the full precision of wall times.
double measured_seconds(const Json& report, const std::string& name, const std::string& task = {}) {
    Samples samples;
    for (const auto& run : report.at("samples")) {
        const auto frame = task.empty();
        if (frame ? run.at("name") != name : (run.at("engine") != name || run.at("task") != task))
            continue;
        const auto round = integer(run.at("round"));
        const auto seconds = frame ? wall_seconds(run, name) : number_or_nan(run, "seconds");
        if (frame) {
            require(run.at("rows") == report.at("rows"), "Incorrect document row count");
            if (name.find("save") != std::string::npos)
                require(run.at("saved_sha256") == report.at("expected_sha256"), "Saved CSV digest mismatch");
        }
        require(positive(seconds) && samples.emplace(round, seconds).second,
                "Invalid timing or repeated round for " + name);
    }
    require(samples.erase(0) == 1, "Missing warmup for " + name);
    return sample_median(samples, 1, 4, "Incomplete measurements for " + name);
}

Rankings frame_rankings(const fs::path& path) {
    const auto report = read_json(path);
    const auto bytes = integer(report.at("input_bytes"));
    require(bytes == 431812901 && integer(report.at("rows")) == 5000000, "Unexpected DataFrame fixture");
    Rankings ranks;
    for (const auto& reader : {parser_readers[0], parser_readers[2], rapidcsv}) {
        for (const bool save : {false, true}) {
            const auto suffix = reader.highlight
                ? (save ? "_dataframe_load_and_csvwriter_save" : "_dataframe_load")
                : (save ? "_document_load_and_save" : "_document_load");
            const auto seconds = measured_seconds(report, reader.case_name(suffix));
            std::ostringstream elapsed;
            elapsed << std::fixed << std::setprecision(2) << seconds;
            ranks.push_back(reader.row(bytes / 1e9 / seconds, elapsed.str(), save ? "Load, edit, save" : "Load"));
        }
    }
    return ranks;
}

Rankings analysis_rankings(const fs::path& path, const std::string& dataset, bool profile) {
    const auto report = read_json(path);
    const auto bytes = integer(report.at("input_bytes"));
    require(report.at("dataset") == dataset && bytes > 0 && integer(report.at("rows")) > 0,
            "Unexpected analysis dataset");
    const auto task = profile ? "profile" : dataset;
    const std::map<std::string, Reader> readers{
        {"cpp1", parser_readers[0]}, {"cpp4", parser_readers[1]}, {"cpp12", parser_readers[2]},
        {"rust", rust}, {"glaze", glaze}, {"rapidcsv", rapidcsv}, {"zsv", zsv}, {"strasser", strasser},
    };
    Rankings ranks;
    for (const auto& [name, reader] : readers) {
        if (profile && name == "strasser") continue; // Requires a fixed column count.
        ranks.push_back(reader.row(bytes / 1e9 / measured_seconds(report, name, task)));
    }
    return ranks;
}


constexpr std::string_view usage =
    "Usage: render_benchmark_charts [--chart structs|checksum|vehicles|dataframe|import-profile|payroll-frequency|quoted-frequency]\n"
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
            args.chart == "dataframe" || args.chart == "import-profile" ||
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

void write_chart(Rankings ranks, std::string title, std::string subtitle, const fs::path& output,
                 std::string extra_heading = {}) {
    std::map<std::string_view, double> fastest_by_library;
    for (const auto& row : ranks) {
        auto& fastest = fastest_by_library[row.label];
        fastest = std::max(fastest, row.value);
    }
    const auto slower = std::count_if(fastest_by_library.begin(), fastest_by_library.end(),
                                      [](const auto& library) { return library.second < 1.0; });
    const bool use_megabytes = static_cast<std::size_t>(slower) > fastest_by_library.size() / 2;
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
    if (output.has_parent_path()) fs::create_directories(output.parent_path());
    std::ofstream file(output, std::ios::binary);
    file << svg;
    file.close();
    require(!file.fail(), "Cannot write " + path_text(output));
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
        auto ranks = frame_rankings(args.results.empty()
            ? comparisons / "dataframe_roundtrip/results/desktop.json" : args.results);
        write_chart(std::move(ranks), "Load and edit an entire CSV", chart_subtitle(args, generated.c_str()),
                    args.output.empty() ? assets / "dataframe-roundtrip.svg" : args.output, "Seconds");
    }
    const auto analysis = [&](const char* chart, const char* dataset, const char* title, bool profile) {
        if (!args.chart.empty() && args.chart != chart) return;
        const auto file = comparisons / "analysis/results" / (std::string(dataset) + ".json");
        auto ranks = analysis_rankings(args.results.empty() ? file : args.results, dataset, profile);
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
            args.zsv_results);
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
    return 0;
} catch (const std::exception& error) {
    std::cerr << "render_benchmark_charts: " << error.what() << '\n';
    return 1;
}
