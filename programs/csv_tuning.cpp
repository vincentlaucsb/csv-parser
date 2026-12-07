// Explore csv-parser chunk size, speculative worker, and read-ahead tuning.

#include "csv.hpp"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
    enum class Workflow { Chunk, Bound };

    struct Options {
        std::vector<size_t> chunk_sizes{
            2 * 1024 * 1024, 4 * 1024 * 1024, 8 * 1024 * 1024,
            csv::internals::CSV_CHUNK_SIZE_DEFAULT, 16 * 1024 * 1024, 32 * 1024 * 1024
        };
        std::vector<size_t> thread_counts{1, 2, 4, 8, 0};
        std::vector<bool> read_ahead_modes{csv::CSVFormat::guess_csv().is_read_ahead_enabled()};
        size_t passes = 1;
        size_t batch_rows = 50000;
        bool speculative = true;
        Workflow workflow = Workflow::Chunk;
    };

    struct RunConfig {
        size_t chunk_size = csv::internals::CSV_CHUNK_SIZE_DEFAULT;
        size_t threads = 0;
        Workflow workflow = Workflow::Chunk;
        bool read_ahead = false;
    };

    struct RunResult {
        RunConfig config;
        double seconds = 0;
        double mib_per_second = 0;
        size_t rows = 0;
        size_t columns = 0;
        size_t parser_threads = 1;
        csv::internals::SpeculativeParseDiagnostics diagnostics;
    };

    void print_usage(const char* program) {
        std::cout
            << "Usage: " << program << " <file> [options]\n"
            << "\n"
            << "Options:\n"
            << "  --chunks <list>      Comma-separated chunk sizes, e.g. 2M,4M,8M,10M,16M\n"
            << "  --threads <list>     Comma-separated worker counts; 0 means auto\n"
            << "  --passes <n>         Repeated runs for each configuration (default: 1)\n"
            << "  --batch-rows <n>     Rows drained per read_chunk() call (default: 50000)\n"
            << "  --workflow <mode>   chunk or bound (default: chunk)\n"
            << "  --read-ahead <mode> on, off, or both (default: library setting)\n"
            << "  --no-speculative     Disable parser threading/speculative parsing\n"
            << "\n"
            << "Size suffixes use binary units: K=1024, M=1024^2, G=1024^3.\n";
    }

    std::string lower(std::string value) {
        for (size_t i = 0; i < value.size(); ++i) {
            value[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(value[i])));
        }
        return value;
    }

    Workflow parse_workflow(const std::string& value) {
        if (value == "chunk") return Workflow::Chunk;
        if (value == "bound") return Workflow::Bound;
        throw std::invalid_argument("--workflow expects chunk or bound");
    }

    std::vector<bool> parse_read_ahead(const std::string& value) {
        if (value == "on") return {true};
        if (value == "off") return {false};
        if (value == "both") return {false, true};
        throw std::invalid_argument("--read-ahead expects on, off, or both");
    }

    size_t parse_size(std::string text) {
        text = lower(text);
        if (text.empty()) {
            throw std::invalid_argument("empty size");
        }

        size_t multiplier = 1;
        const char suffix = text.back();
        if (suffix == 'k' || suffix == 'm' || suffix == 'g') {
            text.pop_back();
            if (suffix == 'k') {
                multiplier = 1024;
            }
            else if (suffix == 'm') {
                multiplier = 1024 * 1024;
            }
            else {
                multiplier = 1024 * 1024 * 1024;
            }
        }

        char* end = nullptr;
        const unsigned long long value = std::strtoull(text.c_str(), &end, 10);
        if (end == text.c_str() || *end != '\0') {
            throw std::invalid_argument("invalid size: " + text);
        }

        return static_cast<size_t>(value) * multiplier;
    }

    std::vector<size_t> parse_size_list(const std::string& text) {
        std::vector<size_t> values;
        std::stringstream stream(text);
        std::string item;
        while (std::getline(stream, item, ',')) {
            values.push_back(parse_size(item));
        }
        return values;
    }

    size_t file_size_bytes(const std::string& filename) {
        std::ifstream file(filename.c_str(), std::ios::binary | std::ios::ate);
        if (!file) {
            throw std::runtime_error("Cannot open file " + filename);
        }

        const std::ifstream::pos_type size = file.tellg();
        if (size < 0) {
            throw std::runtime_error("Cannot determine file size " + filename);
        }

        return static_cast<size_t>(size);
    }

    void drain_bound_rows(csv::CSVReader& reader) {
        std::string first_field;
        auto binding = reader.bind_columns(first_field);
        while (reader.read_row(binding)) {}
    }

    RunResult run_once(
        const std::string& filename,
        size_t file_size,
        const RunConfig& config,
        bool speculative,
        size_t batch_rows
    ) {
        csv::CSVFormat format = csv::CSVFormat::guess_csv();
        format.chunk_size(config.chunk_size).read_ahead(config.read_ahead);

        if (speculative) {
            format.speculative_parallel_min_bytes(1)
                .speculative_parallel_threads(config.threads);
        }
        else {
            format.threading(false);
        }

        const auto start = std::chrono::steady_clock::now();
        csv::CSVReader reader(filename, format);
        std::vector<csv::CSVRow> rows;
        if (config.workflow == Workflow::Bound) {
            drain_bound_rows(reader);
        }
        else {
            while (reader.read_chunk(rows, batch_rows)) {}
        }
        const auto end = std::chrono::steady_clock::now();

        const std::chrono::duration<double> elapsed = end - start;

        RunResult result;
        result.config = config;
        result.seconds = elapsed.count();
        result.mib_per_second = result.seconds > 0
            ? static_cast<double>(file_size) / (1024.0 * 1024.0) / result.seconds
            : 0;
        result.rows = reader.n_rows();
        result.columns = reader.get_col_names().size();
        result.parser_threads = reader.parse_worker_count();
        result.diagnostics = reader.speculative_diagnostics();
        return result;
    }

    void print_result_header() {
        std::cout
            << "chunk_bytes,requested_threads,parser_threads,seconds,MiB_per_s,"
            << "rows,columns,spec_chunks,ambiguous,probability_model,"
            << "size_heuristic,repairs,assumed_quoted,assumed_unquoted,"
            << "workflow,read_ahead\n";
    }

    void print_result(const RunResult& result) {
        std::cout
            << result.config.chunk_size << ','
            << result.config.threads << ','
            << result.parser_threads << ','
            << std::fixed << std::setprecision(6) << result.seconds << ','
            << std::fixed << std::setprecision(2) << result.mib_per_second << ','
            << result.rows << ','
            << result.columns << ','
            << result.diagnostics.chunks << ','
            << result.diagnostics.ambiguous_chunks << ','
            << result.diagnostics.probability_model_chunks << ','
            << result.diagnostics.record_size_heuristic_chunks << ','
            << result.diagnostics.validation_repairs << ','
            << result.diagnostics.assumed_quoted_chunks << ','
            << result.diagnostics.assumed_unquoted_chunks << ','
            << (result.config.workflow == Workflow::Chunk ? "chunk" : "bound") << ','
            << (result.config.read_ahead ? "on" : "off")
            << '\n';
    }

    bool parse_options(int argc, char** argv, Options& options) {
        for (int i = 2; i < argc; ++i) {
            const std::string arg = argv[i];
            if (arg == "--chunks" && i + 1 < argc) {
                options.chunk_sizes = parse_size_list(argv[++i]);
            }
            else if (arg == "--threads" && i + 1 < argc) {
                options.thread_counts = parse_size_list(argv[++i]);
            }
            else if (arg == "--passes" && i + 1 < argc) {
                options.passes = parse_size(argv[++i]);
            }
            else if (arg == "--batch-rows" && i + 1 < argc) {
                options.batch_rows = parse_size(argv[++i]);
            }
            else if (arg == "--workflow" && i + 1 < argc) {
                options.workflow = parse_workflow(argv[++i]);
            }
            else if (arg == "--read-ahead" && i + 1 < argc) {
                options.read_ahead_modes = parse_read_ahead(argv[++i]);
            }
            else if (arg == "--no-speculative") {
                options.speculative = false;
            }
            else if (arg == "--help" || arg == "-h") {
                return false;
            }
            else {
                throw std::invalid_argument("unknown or incomplete option: " + arg);
            }
        }
        return true;
    }

    void validate_options(Options& options) {
        if (options.passes == 0) {
            throw std::invalid_argument("--passes must be greater than zero");
        }
        if (options.batch_rows == 0) {
            throw std::invalid_argument("--batch-rows must be greater than zero");
        }

        auto& chunk_sizes = options.chunk_sizes;
        auto& thread_counts = options.thread_counts;
        chunk_sizes.erase(std::remove(chunk_sizes.begin(), chunk_sizes.end(), 0), chunk_sizes.end());
        thread_counts.erase(std::unique(thread_counts.begin(), thread_counts.end()), thread_counts.end());
        if (chunk_sizes.empty()) {
            throw std::invalid_argument("at least one non-zero chunk size is required");
        }
        if (thread_counts.empty()) {
            throw std::invalid_argument("at least one thread count is required");
        }
        for (size_t chunk_size : chunk_sizes) {
            if (chunk_size < csv::internals::CSV_CHUNK_SIZE_FLOOR) {
                throw std::invalid_argument("chunk size is below the parser minimum");
            }
        }
    }

    void run_matrix(const std::string& filename, const Options& options) {
        const size_t file_size = file_size_bytes(filename);
        std::cout << "file=" << filename
            << " bytes=" << file_size
            << " speculative=" << (options.speculative ? "on" : "off")
            << " passes=" << options.passes
            << '\n';

        print_result_header();
        RunConfig config;
        config.workflow = options.workflow;
        for (size_t pass = 0; pass < options.passes; ++pass) {
            for (size_t chunk_size : options.chunk_sizes) {
                config.chunk_size = chunk_size;
                for (size_t threads : options.thread_counts) {
                    config.threads = threads;
                    for (bool read_ahead : options.read_ahead_modes) {
                        config.read_ahead = read_ahead;
                        print_result(run_once(filename, file_size, config,
                            options.speculative, options.batch_rows));
                    }
                }
            }
        }
    }
}

int main(int argc, char** argv) {
    if (argc < 2 || std::string(argv[1]) == "--help" || std::string(argv[1]) == "-h") {
        print_usage(argv[0]);
        return argc < 2 ? 1 : 0;
    }

    try {
        Options options;
        if (!parse_options(argc, argv, options)) {
            print_usage(argv[0]);
            return 0;
        }
        validate_options(options);
        run_matrix(argv[1], options);
    }
    catch (const std::exception& error) {
        std::cerr << "csv_tuning: " << error.what() << '\n';
        return 1;
    }

    return 0;
}
