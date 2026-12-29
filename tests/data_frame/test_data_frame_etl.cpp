#include "csv.hpp"

#if CSV_EXCEPTIONS_ENABLED
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <sstream>

#include <catch2/catch_all.hpp>
#include "csv.hpp"

using namespace csv;

namespace {
    std::istringstream make_people_stream() {
        return std::istringstream(
            "id,name,value\n"
            "1,Alice,10\n"
            "2,Bob,20\n"
            "1,Carol,30\n"
        );
    }

    const std::string PERSONS_CSV = "./tests/data/mimesis_data/persons.csv";

    struct ColumnStats {
        long double mean = 0;
        long double variance_accumulator = 0;
        long double min = NAN;
        long double max = NAN;
        long double count = 0;
        std::unordered_map<std::string, size_t> value_counts;
        std::unordered_map<DataType, size_t> type_counts;
    };

    struct ChunkStatsResult {
        std::vector<std::string> col_names;
        std::vector<ColumnStats> columns;

        std::vector<long double> means() const {
            std::vector<long double> out;
            out.reserve(columns.size());
            for (const auto& col : columns) {
                out.push_back(col.mean);
            }
            return out;
        }

        std::vector<long double> variances() const {
            std::vector<long double> out;
            out.reserve(columns.size());
            for (const auto& col : columns) {
                out.push_back(col.count > 1 ? col.variance_accumulator / (col.count - 1) : 0);
            }
            return out;
        }

        std::vector<long double> mins() const {
            std::vector<long double> out;
            out.reserve(columns.size());
            for (const auto& col : columns) {
                out.push_back(col.min);
            }
            return out;
        }

        std::vector<long double> maxes() const {
            std::vector<long double> out;
            out.reserve(columns.size());
            for (const auto& col : columns) {
                out.push_back(col.max);
            }
            return out;
        }
    };

    void observe_field(CSVField field, ColumnStats& stats) {
        stats.type_counts[field.type()]++;
        stats.value_counts[field.get<std::string>()]++;

        if (!field.is_num()) {
            return;
        }

        const long double x = field.get<long double>();
        stats.count++;

        if (stats.count == 1) {
            stats.mean = x;
            stats.min = x;
            stats.max = x;
            return;
        }

        const long double delta = x - stats.mean;
        stats.mean += delta / stats.count;
        const long double delta2 = x - stats.mean;
        stats.variance_accumulator += delta * delta2;

        if (x < stats.min) {
            stats.min = x;
        } else if (x > stats.max) {
            stats.max = x;
        }
    }

    ChunkStatsResult compute_chunk_stats(CSVReader& reader, size_t chunk_size = 5000) {
        ChunkStatsResult result;
        result.col_names = reader.get_col_names();
        result.columns.resize(result.col_names.size());
        DataFrameExecutor executor(2);

        chunk_parallel_apply(reader, executor, result.columns,
            [](DataFrame<>::column_type column, ColumnStats& stats) {
                for (size_t row_index = 0; row_index < column.size(); ++row_index) {
                    observe_field(CSVField(column[row_index].get_sv()), stats);
                }
            },
            chunk_size
        );

        return result;
    }
}

TEST_CASE("DataFrame ETL: chunk_parallel_apply uses the common path", "[data_frame][etl]") {
    auto input = make_people_stream();
    CSVReader reader(input);

    //! [Chunked Column Summary]
    struct ColumnSummary {
        std::string first_value;
        size_t non_empty = 0;
    };

    std::vector<ColumnSummary> summaries(reader.get_col_names().size());

    chunk_parallel_apply(reader, summaries,
        [](DataFrame<>::column_type column, ColumnSummary& summary) {
            for (size_t row_index = 0; row_index < column.size(); ++row_index) {
                const std::string value = column[row_index].get<std::string>();
                if (summary.first_value.empty()) {
                    summary.first_value = value;
                }

                if (!value.empty()) {
                    summary.non_empty++;
                }
            }
        },
        2
    );
    //! [Chunked Column Summary]

    REQUIRE(summaries.size() == 3);
    REQUIRE(summaries[0].first_value == "1");
    REQUIRE(summaries[1].first_value == "Alice");
    REQUIRE(summaries[2].first_value == "10");

    REQUIRE(summaries[0].non_empty == 3);
    REQUIRE(summaries[1].non_empty == 3);
    REQUIRE(summaries[2].non_empty == 3);
}

TEST_CASE("DataFrame ETL: column_parallel_apply sees edited values", "[data_frame][etl]") {
    auto input = make_people_stream();
    CSVReader reader(input);
    //! [Summarize edited columns]
    DataFrame<> frame(reader, "id", DataFrameOptions::DuplicateKeyPolicy::KEEP_FIRST);

    frame["1"]["name"] = "Alicia";
    frame["2"]["value"] = "22";

    struct ColumnSummary {
        std::string first_value;
        size_t non_empty = 0;
    };

    std::vector<ColumnSummary> summaries(frame.n_cols());
    DataFrameExecutor executor(2);

    frame.column_parallel_apply(executor, summaries,
        [](DataFrame<>::column_type column, ColumnSummary& summary) {
            for (size_t row_index = 0; row_index < column.size(); ++row_index) {
                const std::string value = column[row_index].get<std::string>();
                if (summary.first_value.empty()) {
                    summary.first_value = value;
                }

                if (!value.empty()) {
                    summary.non_empty++;
                }
            }
        }
    );
    //! [Summarize edited columns]

    REQUIRE(summaries.size() == 3);
    REQUIRE(summaries[0].first_value == "1");
    REQUIRE(summaries[1].first_value == "Alicia");
    REQUIRE(summaries[2].first_value == "10");

    REQUIRE(summaries[0].non_empty == 2);
    REQUIRE(summaries[1].non_empty == 2);
    REQUIRE(summaries[2].non_empty == 2);
}

TEST_CASE("DataFrame ETL: executor skips zero tasks", "[data_frame][etl]") {
    DataFrameExecutor executor(2);
    size_t calls = 0;

    executor.parallel_for(0, [&calls](size_t) {
        ++calls;
    });

    REQUIRE(calls == 0);
}

TEST_CASE("DataFrame ETL: column_parallel_apply selected columns use matching states", "[data_frame][etl]") {
    auto input = make_people_stream();
    CSVReader reader(input);
    DataFrame<> frame(reader);
    DataFrameExecutor executor(1);

    const std::vector<size_t> selected_columns{
        static_cast<size_t>(frame.index_of("name")),
        static_cast<size_t>(frame.index_of("value"))
    };
    std::vector<std::string> summaries(selected_columns.size());

    frame.column_parallel_apply(executor, selected_columns, summaries,
        [](DataFrame<>::column_type column, std::string& summary) {
            summary = column.name() + ":" + std::to_string(column.size());
        }
    );

    REQUIRE(summaries[0] == "name:3");
    REQUIRE(summaries[1] == "value:3");
}

TEST_CASE("DataFrame ETL: read_chunk batch bridge can coerce null-ish values on selected columns", "[data_frame][etl]") {
    std::istringstream input(
        "id,name,title,responsibilities\n"
        "1,Ada,,Makes sure the framework can fit one more config file into your repo\n"
        "2,Brendan,n/a,Makes sure customers spend as much server compute as possible\n"
        "3,Casey,Platform SRE,NULL\n"
        "4,Drew,NULL,Reminds everyone that a build is not done until analytics can over-explain it\n"
        "5,Emery,Frontend Cloud Liaison,\n"
        "6,Fin,na,Writes dashboards that imply the outage was actually a growth event\n"
        "7,Gale,Deployment Therapist,n/a\n"
        "8,Harper,none,Convinces functions to run longer in the name of customer love\n"
        "9,Indy,Preview Environment Curator,none\n"
        "10,Jules,Performance Marketing Engineer,NA\n"
    );

    CSVReader reader(input);
    std::vector<CSVRow> rows;
    REQUIRE(reader.read_chunk(rows, 10));

    //! [High Performance ETL Batch Bridge Example]
    DataFrame<> batch(std::move(rows));

    // You can edit the DataFrame before processing
    batch[0]["title"] = "Developer Experience Engineer";
    batch[2]["responsibilities"] = "Keeps preview deployments alive through sheer caffeine density";
    batch[7]["responsibilities"] = "";

    auto is_nullish = [](std::string value) {
        std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
            return static_cast<char>(std::tolower(ch));
        });

        return value.empty() || value == "null" || value == "n/a" || value == "na" || value == "none";
    };

    auto normalize_nullish = [&is_nullish](const std::string& value) {
        return is_nullish(value) ? std::string() : value;
    };

    const DataFrame<>& read_only_batch = batch;
    const size_t title_index = batch.index_of("title");
    const size_t responsibilities_index = batch.index_of("responsibilities");
    const std::vector<size_t> selected_columns = { title_index, responsibilities_index };
    std::vector<std::vector<std::string>> coalesced(selected_columns.size());
    DataFrameExecutor executor(2);

    // Give each selected column its own output vector.
    batch.column_parallel_apply(executor, selected_columns,
        [&read_only_batch, &normalize_nullish, &coalesced, title_index](DataFrame<>::column_type column) {
            auto& resolved_values = coalesced[column.index() == title_index ? 0 : 1];
            resolved_values.reserve(column.size());
            for (size_t row_index = 0; row_index < column.size(); ++row_index) {
                resolved_values.push_back(normalize_nullish(
                    read_only_batch.at(row_index)[column.name()].get<std::string>()
                ));
            }
        }
    );
    //! [High Performance ETL Batch Bridge Example]

    const std::vector<std::string> expected_titles = {
        "Developer Experience Engineer",
        "",
        "Platform SRE",
        "",
        "Frontend Cloud Liaison",
        "",
        "Deployment Therapist",
        "",
        "Preview Environment Curator",
        "Performance Marketing Engineer"
    };

    const std::vector<std::string> expected_responsibilities = {
        "Makes sure the framework can fit one more config file into your repo",
        "Makes sure customers spend as much server compute as possible",
        "Keeps preview deployments alive through sheer caffeine density",
        "Reminds everyone that a build is not done until analytics can over-explain it",
        "",
        "Writes dashboards that imply the outage was actually a growth event",
        "",
        "",
        "",
        ""
    };

    REQUIRE(coalesced.size() == selected_columns.size());
    REQUIRE(coalesced[0] == expected_titles);
    REQUIRE(coalesced[1] == expected_responsibilities);

    REQUIRE(batch[0]["title"].get<std::string>() == "Developer Experience Engineer");
    REQUIRE(batch[2]["responsibilities"].get<std::string>() == "Keeps preview deployments alive through sheer caffeine density");
    REQUIRE(batch[7]["responsibilities"].get<std::string>().empty());
}

TEST_CASE("DataFrame ETL: column_parallel_apply without states sees edited values", "[data_frame][etl]") {
    auto input = make_people_stream();
    CSVReader reader(input);
    DataFrame<> frame(reader, "id", DataFrameOptions::DuplicateKeyPolicy::KEEP_FIRST);

    frame["1"]["name"] = "Alicia";
    frame["2"]["value"] = "22";

    struct ColumnSummary {
        std::string first_value;
        size_t non_empty = 0;
    };

    std::vector<ColumnSummary> summaries(frame.n_cols());
    DataFrameExecutor executor(2);

    frame.column_parallel_apply(executor,
        [&summaries](DataFrame<>::column_type column) {
            ColumnSummary& summary = summaries[column.index()];
            for (size_t row_index = 0; row_index < column.size(); ++row_index) {
                const std::string value = column[row_index].get<std::string>();
                if (summary.first_value.empty()) {
                    summary.first_value = value;
                }

                if (!value.empty()) {
                    summary.non_empty++;
                }
            }
        }
    );

    REQUIRE(summaries.size() == 3);
    REQUIRE(summaries[0].first_value == "1");
    REQUIRE(summaries[1].first_value == "Alicia");
    REQUIRE(summaries[2].first_value == "10");

    REQUIRE(summaries[0].non_empty == 2);
    REQUIRE(summaries[1].non_empty == 2);
    REQUIRE(summaries[2].non_empty == 2);
}

TEST_CASE("DataFrame ETL: sparse overlay edits from parallel column workers remain stable", "[data_frame][etl]") {
    std::ostringstream csv_text;
    csv_text << "id,name,value\n";
    for (int i = 0; i < 64; ++i) {
        csv_text << i << ",Employee" << i << "," << (i + 1) << "\n";
    }

    std::istringstream input(csv_text.str());
    CSVReader reader(input);
    DataFrame<> frame(reader);
    DataFrameExecutor executor(2);
    const std::vector<size_t> selected_columns = {
        static_cast<size_t>(frame.index_of("name")),
        static_cast<size_t>(frame.index_of("value"))
    };

    frame.column_parallel_apply(executor, selected_columns,
        [&frame](DataFrame<>::column_type column) {
            const std::string column_name = column.name();
            for (size_t row_index = 0; row_index < column.size(); ++row_index) {
                if (column_name == "name") {
                    frame.at(row_index)["name"] = "WorkerName" + std::to_string(row_index);
                } else {
                    frame.at(row_index)["value"] = std::to_string(row_index * 10);
                }
            }
        }
    );

    for (size_t row_index = 0; row_index < frame.n_rows(); ++row_index) {
        REQUIRE(frame.at(row_index)["name"].get<std::string>() == "WorkerName" + std::to_string(row_index));
        REQUIRE(frame.at(row_index)["value"].get<std::string>() == std::to_string(row_index * 10));
    }
}

TEST_CASE("DataFrame ETL: column_parallel_apply subset overload validates input", "[data_frame][etl]") {
    auto input = make_people_stream();
    CSVReader reader(input);
    DataFrame<> frame(reader);
    DataFrameExecutor executor(1);

    std::vector<int> bad_states(1, 0);

    REQUIRE_THROWS_AS(
        frame.column_parallel_apply(executor, std::vector<size_t>{0, 1}, bad_states,
            [](DataFrame<>::column_type, int&) {}
        ),
        std::invalid_argument
    );

    REQUIRE_THROWS_AS(
        frame.column_parallel_apply(executor, std::vector<size_t>{frame.n_cols()},
            [](DataFrame<>::column_type) {}
        ),
        std::out_of_range
    );
}

TEST_CASE("DataFrame ETL: column_parallel_apply validates state count", "[data_frame][etl]") {
    auto input = make_people_stream();
    CSVReader reader(input);
    DataFrame<> frame(reader);

    std::vector<int> bad_states(frame.n_cols() - 1, 0);
    DataFrameExecutor executor(1);

    REQUIRE_THROWS_AS(
        frame.column_parallel_apply(executor, bad_states,
            [](DataFrame<>::column_type, int&) {}
        ),
        std::invalid_argument
    );
}

TEST_CASE("DataFrame ETL: chunk_parallel_apply validates state count", "[data_frame][etl]") {
    auto input = make_people_stream();
    CSVReader reader(input);

    std::vector<int> bad_states(reader.get_col_names().size() - 1, 0);

    REQUIRE_THROWS_AS(
        chunk_parallel_apply(reader, bad_states,
            [](DataFrame<>::column_type, int&) {},
            2
        ),
        std::invalid_argument
    );
}

TEST_CASE("DataFrame ETL: column_parallel_apply propagates worker exceptions", "[data_frame][etl]") {
    auto input = make_people_stream();
    CSVReader reader(input);
    DataFrame<> frame(reader);
    DataFrameExecutor executor(2);
    std::vector<int> states(frame.n_cols(), 0);

    REQUIRE_THROWS_AS(
        frame.column_parallel_apply(executor, states,
            [](DataFrame<>::column_type column, int&) {
                if (column.name() == "name") {
                    throw std::runtime_error("column failure");
                }
            }
        ),
        std::runtime_error
    );

    std::vector<size_t> row_counts(frame.n_cols(), 0);
    REQUIRE_NOTHROW(
        frame.column_parallel_apply(executor, row_counts,
            [](DataFrame<>::column_type column, size_t& count) {
                count = column.size();
            }
        )
    );

    REQUIRE(row_counts.size() == frame.n_cols());
    REQUIRE(row_counts[0] == frame.n_rows());
    REQUIRE(row_counts[1] == frame.n_rows());
    REQUIRE(row_counts[2] == frame.n_rows());
}

#ifndef __EMSCRIPTEN__
TEST_CASE("DataFrame ETL: csv_data_types uses chunked executor path", "[data_frame][etl][csv_data_types]") {
    auto dtypes = csv_data_types(PERSONS_CSV);

    REQUIRE(dtypes["Full Name"] == DataType::CSV_STRING);
    REQUIRE(dtypes["Age"] == DataType::CSV_INT8);
    REQUIRE(dtypes["Occupation"] == DataType::CSV_STRING);
    REQUIRE(dtypes["Email"] == DataType::CSV_STRING);
    REQUIRE(dtypes["Telephone"] == DataType::CSV_STRING);
    REQUIRE(dtypes["Nationality"] == DataType::CSV_STRING);
}
#endif

TEST_CASE("DataFrame ETL: csv_data_types forwards CSVReader constructor arguments", "[data_frame][etl][csv_data_types]") {
    std::istringstream input(
        "name,age,score\n"
        "Alice,30,1.5\n"
        "Bob,41,2.0\n"
    );

    CSVFormat format;
    format.delimiter(',').header_row(0);

    auto dtypes = csv_data_types(input, format);

    REQUIRE(dtypes["name"] == DataType::CSV_STRING);
    REQUIRE(dtypes["age"] == DataType::CSV_INT8);
    REQUIRE(dtypes["score"] == DataType::CSV_DOUBLE);
}

TEST_CASE("DataFrame ETL: csv_data_types recognizes bool timestamp and null-only columns", "[data_frame][etl][csv_data_types]") {
    std::istringstream input(
        "active,created_at,empty\n"
        "true,2024-01-02,\n"
        "false,2024-01-03,\n"
    );

    CSVFormat format;
    format.delimiter(',').header_row(0);

    auto dtypes = csv_data_types(input, format);

    REQUIRE(dtypes["active"] == DataType::CSV_BOOL);
    REQUIRE(dtypes["created_at"] == DataType::CSV_TIMESTAMP);
    REQUIRE(dtypes["empty"] == DataType::CSV_NULL);
}

#ifndef __EMSCRIPTEN__
TEST_CASE("ETL stats helper: missing file surfaces reader error", "[data_frame][etl][stats]") {
    const std::string missing = "./tests/data/fake_data/etl_missing_directory/missing.csv";
    REQUIRE_FALSE(std::ifstream(missing).is_open());
    bool error_caught = false;

    try {
        auto dtypes = csv_data_types(missing);
        (void)dtypes;
    }
    catch (std::runtime_error& err) {
        error_caught = true;
        REQUIRE(err.what() == internals::make_prefixed_message(
            internals::ERROR_CANNOT_OPEN_FILE,
            missing
        ));
    }

    REQUIRE(error_caught);
}
#endif

TEST_CASE("ETL stats helper: direct input", "[data_frame][etl][stats]") {
    std::string int_str;
    std::stringstream int_list;
    for (int i = 1; i < 101; i++) {
        int_str = std::to_string(i);
        int_list << int_str << "," << int_str << "," << int_str << "\r\n";
    }

    CSVFormat format;
    format.column_names({ "A", "B", "C" });

    CSVReader reader(int_list, format);
    auto stats = compute_chunk_stats(reader);

    std::vector<long double> means = { 50.5, 50.5, 50.5 };
    std::vector<long double> mins = { 1, 1, 1 };
    std::vector<long double> maxes = { 100, 100, 100 };

    REQUIRE(stats.mins() == mins);
    REQUIRE(stats.maxes() == maxes);
    REQUIRE(stats.means() == means);
    REQUIRE(ceill(stats.variances()[0]) == 842);

    for (int i = 1; i < 101; i++) {
        REQUIRE(stats.columns[0].value_counts[std::to_string(i)] == 1);
    }

    REQUIRE(stats.columns[0].type_counts[DataType::CSV_INT8] == 100);
}

#ifndef __EMSCRIPTEN__
TEST_CASE("ETL stats helper: integer rows", "[data_frame][etl][stats]") {
    auto file = GENERATE(as<std::string> {},
        "./tests/data/fake_data/ints.csv",
        "./tests/data/fake_data/ints_newline_sep.csv"
    );

    CSVReader reader(file);
    auto stats = compute_chunk_stats(reader);

    std::vector<long double> means = {
        50.5, 50.5, 50.5, 50.5, 50.5,
        50.5, 50.5, 50.5, 50.5, 50.5
    };

    REQUIRE(stats.means() == means);
    REQUIRE(stats.mins()[0] == 1);
    REQUIRE(stats.maxes()[0] == 100);
    REQUIRE(ceill(stats.variances()[0]) == 842);
}

TEST_CASE("ETL stats helper: persons.csv", "[data_frame][etl][stats]") {
    CSVReader reader(PERSONS_CSV);
    auto stats = compute_chunk_stats(reader);

    REQUIRE(stats.maxes()[0] == 49999);
    REQUIRE(ceill(stats.means()[2]) == 42);
}
#endif
#endif

#include "../shared/explicit_error_helpers.hpp"

using namespace csv;
using namespace csv_test::explicit_errors;

TEST_CASE("Type inference stops after the first failed batch", "[explicit_errors][chunk_boundary]") {
    // A short KEEP row must fail inference before consuming the remaining
    // 500K-row source, including when a worker has parsed more resident rows.
    const std::string& filename = large_csv(false, true);
    CSVFormat format;
    format.header_row(0).variable_columns(VariableColumnPolicy::KEEP);
    CSVError error;
    const auto validate = [&](CSVReader& reader) {
        auto types = try_csv_data_types(reader, error);
        REQUIRE(types.empty());
        REQUIRE(error.code == CSVErrorCode::IndexOutOfBounds);
        REQUIRE(reader.n_rows() <= 5000);
    };
    SECTION("Memory-mapped file") {
        auto reader = CSVReader::try_open(filename, error, format);
        REQUIRE(reader);
        validate(*reader);
    }
    SECTION("Stream") {
        std::ifstream input(filename, std::ios::binary);
        auto reader = CSVReader::try_open(input, error, format);
        REQUIRE(reader);
        validate(*reader);
    }
}

TEST_CASE("Checked reads reject zero chunks without consuming rows", "[explicit_errors]") {
    CSVError error;
    auto reader = try_parse("a,b\n3,7\n", error);
    REQUIRE(reader);
    std::vector<CSVRow> rows;
    REQUIRE_FALSE(reader->try_read_chunk(rows, 0, error));
    REQUIRE(error.code == CSVErrorCode::InvalidArgument);
    std::vector<size_t> states(2);
    const auto count = [](const DataFrameColumn<std::string>& column, size_t& state) {
        state += column.size();
    };
    REQUIRE_FALSE(try_chunk_parallel_apply(*reader, states, count, error, 0));
    REQUIRE(error.code == CSVErrorCode::InvalidArgument);
    REQUIRE(reader->n_rows() == 0);
    REQUIRE(try_chunk_parallel_apply(*reader, states, count, error, 1));
    REQUIRE_FALSE(error);
    REQUIRE(states == std::vector<size_t>{1, 1});
}

TEST_CASE("Failed chunk processing leaves later rows available", "[etl][source_budget]") {
    const size_t first_id = 1000000;
    const size_t row_bytes = 32;
    const size_t chunk_bytes = 1024 * 1024;
    const std::string header = "id,note\n";
    const std::string note = "abcdefghijklmnopqrstuvw";
    static csv_test::GeneratedFile fixture("tests/data/fake_data/interrupted_chunk_callback.csv");
    const auto& filename = fixture.path([&](std::ostream& out) {
        out << header;
        for (size_t i = 0; i < large_row_count; ++i) out << first_id + i << ',' << note << '\n';
    });
    CSVFormat format = large_format(true);
    format.speculative_parallel_threads(2).speculative_parallel_min_bytes(0);
    CSVError error;
    REQUIRE(format.try_chunk_size(chunk_bytes, error));
    // Leave unread rows in the first data window when the callback fails.
    const size_t preview_rows = (internals::CSV_HEAD_PREVIEW_SIZE - header.size()) / row_bytes;
    const size_t skipped = preview_rows + chunk_bytes / 2 / row_bytes;
    const size_t batch_size = 32;
    const auto validate = [&](CSVReader& reader, std::ifstream* source) {
        std::vector<CSVRow> rows;
        REQUIRE(reader.try_read_chunk(rows, skipped, error));
        DataFrameExecutor executor(2);
#if CSV_EXCEPTIONS_ENABLED
        std::vector<size_t> states(2);
        struct InterruptedBatch {};
        const auto fail_batch = [](const DataFrameColumn<std::string>& column, size_t&) {
            if (column.index() == 0) throw InterruptedBatch{};
        };
        REQUIRE_THROWS_AS(try_chunk_parallel_apply(reader, executor, states, fail_batch,
            error, batch_size), InterruptedBatch);
#else
        std::vector<size_t> states(1);
        const auto count = [](const DataFrameColumn<std::string>&, size_t&) {};
        REQUIRE_FALSE(try_chunk_parallel_apply(reader, executor, states, count, error, batch_size));
        REQUIRE(error.code == CSVErrorCode::InvalidArgument);
#endif
        const size_t consumed = skipped + batch_size;
        REQUIRE(reader.n_rows() == consumed);

        // Moving synchronizes the reader before checking the stream position.
        CSVReader moved(std::move(reader));
        if (source) {
            CHECK(source->tellg() == std::streampos(static_cast<std::streamoff>(header.size() + chunk_bytes)));
        }
        REQUIRE(moved.try_has_next_row(error));
        REQUIRE_FALSE(error);
        CHECK(moved.n_rows() == consumed);
        size_t first = 0;
        std::string second;
        auto binding = moved.try_bind_columns(error, column(0, first), column(1, second));
        REQUIRE_FALSE(error);
        REQUIRE(moved.try_read_row(binding, error));
        CHECK(first == first_id + consumed);
        CHECK(second == note);

        size_t expected = consumed + 1;
        while (moved.try_read_chunk(rows, 5000, error)) {
            for (const auto& row : rows) {
                size_t value = 0;
                CSVError field_error;
                const auto field = row.try_field(0, field_error);
                if (field_error || !field.try_get(value) || value != first_id + expected) {
                    CAPTURE(value, expected);
                    FAIL("The resumed reader must return every record in order");
                }
                ++expected;
            }
        }
        REQUIRE_FALSE(error);
        CHECK(expected == large_row_count);
        CHECK(moved.n_rows() == large_row_count);
    };
#ifndef __EMSCRIPTEN__
    SECTION("Memory-mapped file") {
        auto reader = CSVReader::try_open(filename, error, format);
        REQUIRE(reader);
        validate(*reader, nullptr);
    }
#endif
    SECTION("Stream") {
        std::ifstream input(filename, std::ios::binary);
        auto reader = CSVReader::try_open(input, error, format);
        REQUIRE(reader);
        validate(*reader, &input);
    }
}

TEST_CASE("Type inference returns a type that holds every value in a mixed column", "[data_frame][etl][csv_data_types]") {
    struct TypeCase {
        const char* first;
        const char* second;
        DataType expected;
    };
    const std::vector<TypeCase> cases = {
        // Ordinary integers widen to floating point beside a decimal
        { "3", "70000", DataType::CSV_INT32 },
        { "3", "2.5", DataType::CSV_DOUBLE },
        { "9223372036854775807", "2.5", DataType::CSV_DOUBLE },
        { "3", "9223372036854775808", DataType::CSV_BIGINT },
        { "9223372036854775808", "9223372036854775809", DataType::CSV_BIGINT },
        { "9223372036854775809", "2.5", DataType::CSV_STRING },
        // Only text holds values of unrelated types
        { "true", "3", DataType::CSV_STRING },
        { "true", "2.5", DataType::CSV_STRING },
        { "true", "2024-01-02", DataType::CSV_STRING },
        { "2024-01-02", "3", DataType::CSV_STRING },
        { "2024-01-02", "2.5", DataType::CSV_STRING },
        // No numeric DataType holds a value outside the double range
        { "3", "1e999", DataType::CSV_STRING },
        { "1e999", "1e999", DataType::CSV_STRING },
        // Empty fields do not affect the type
        { "", "2.5", DataType::CSV_DOUBLE },
        { "", "true", DataType::CSV_BOOL }
    };

    for (const auto& item : cases) {
        CAPTURE(item.first, item.second);
        std::istringstream input(std::string("forward,reverse\n")
            + item.first + "," + item.second + "\n"
            + item.second + "," + item.first + "\n");
        CSVFormat format;
        format.header_row(0);

        CSVError error;
        auto types = try_csv_data_types(input, error, format);
        REQUIRE_FALSE(error);
        CHECK(types["forward"] == item.expected);
        CHECK(types["reverse"] == item.expected);
    }
}

TEST_CASE("Type inference preserves big integers mixed with decimals across batches", "[data_frame][etl][csv_data_types]") {
    // The odd ID cannot be read as a double. Put the conflicting values in separate batches.
    static csv_test::GeneratedFile fixture("tests/data/fake_data/mixed_bigint_decimal.csv");
    const auto& filename = fixture.path([](std::ostream& out) {
        out << "bigint_first,decimal_first,id,price\n"
            << "9223372036854775809,2.5,3,4\n";
        for (size_t i = 1; i < large_row_count; ++i) out << "1,2,3,4\n";
        out << "1.5,9223372036854775809,9223372036854775809,4.5\n";
    });

    CSVError error;
    const auto validate = [&](CSVReader& reader) {
        auto types = try_csv_data_types(reader, error);
        REQUIRE_FALSE(error);
        CHECK(types.at("bigint_first") == DataType::CSV_STRING);
        CHECK(types.at("decimal_first") == DataType::CSV_STRING);
        CHECK(types.at("id") == DataType::CSV_BIGINT);
        CHECK(types.at("price") == DataType::CSV_DOUBLE);
    };
#ifndef __EMSCRIPTEN__
    SECTION("Memory-mapped file") {
        auto reader = CSVReader::try_open(filename, error);
        REQUIRE(reader);
        validate(*reader);
    }
#endif
    SECTION("Stream") {
        std::ifstream input(filename, std::ios::binary);
        auto reader = CSVReader::try_open(input, error);
        REQUIRE(reader);
        validate(*reader);
    }
}

TEST_CASE("Type inference combines types from different batches", "[data_frame][etl][csv_data_types]") {
    // Inference reads 5000 rows at a time, so the decimals are in the last batch.
    std::ostringstream rows;
    rows << "id,price\n";
    for (int i = 0; i < 12000; ++i) rows << i << "," << i % 100 << "\n";
    rows << "12000,2.5\n";

    std::istringstream input(rows.str());
    CSVError error;
    auto types = try_csv_data_types(input, error);
    REQUIRE_FALSE(error);
    CHECK(types["id"] == DataType::CSV_INT16);
    CHECK(types["price"] == DataType::CSV_DOUBLE);
}

TEST_CASE("Type inference reports columns without values as null", "[data_frame][etl][csv_data_types]") {
    CSVFormat format;
    format.header_row(0);
    CSVError error;
    std::istringstream input("a,b\n");
    auto types = try_csv_data_types(input, error, format);
    REQUIRE_FALSE(error);
    CHECK(types["a"] == DataType::CSV_NULL);
    CHECK(types["b"] == DataType::CSV_NULL);
}
