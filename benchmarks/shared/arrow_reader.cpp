// Optional peer for the desktop comparisons. Arrow's native TableReader
// materializes the requested columns before the common consumer runs.
#include "arrow_reader.hpp"
#include "../comparisons/analysis/analysis.hpp"
#include "id_aggregation.hpp"
#include "trade_collection_bench_common.hpp"

#include <arrow/api.h>
#include <arrow/csv/api.h>
#include <arrow/io/api.h>
#include <arrow/util/thread_pool.h>
#include <initializer_list>
#include <memory>
#include <stdexcept>
#include <utility>

namespace csv_bench {
namespace {
    void check(const arrow::Status& status) {
        if (!status.ok()) throw std::runtime_error(status.ToString());
    }

    template<class T>
    T unwrap(arrow::Result<T> value) {
        check(value.status());
        return std::move(value).ValueOrDie();
    }

    using Column = std::pair<std::string, std::shared_ptr<arrow::DataType>>;

    std::shared_ptr<arrow::Table> load(const std::string& path, int workers,
                                       std::initializer_list<Column> columns) {
        check(arrow::SetCpuThreadPoolCapacity(workers));
        auto read = arrow::csv::ReadOptions::Defaults();
        read.use_threads = workers > 1;
        auto parse = arrow::csv::ParseOptions::Defaults();
        parse.newlines_in_values = true;
        auto convert = arrow::csv::ConvertOptions::Defaults();
        convert.check_utf8 = false;
        convert.strings_can_be_null = false;
        for (const auto& [name, type] : columns) {
            convert.column_types[name] = type;
            convert.include_columns.push_back(name);
        }
        if (columns.size() == 0) {
            // Profile every field as bytes, including numeric-looking text.
            // Keep the header as row zero and discover the width from Arrow.
            read.autogenerate_column_names = true;
            for (int i = 0; i < 28; ++i)
                convert.column_types["f" + std::to_string(i)] = arrow::utf8();
        }
        auto file = unwrap(arrow::io::ReadableFile::Open(path));
        auto reader = unwrap(arrow::csv::TableReader::Make(
            arrow::io::default_io_context(), file, read, parse, convert));
        return unwrap(reader->Read());
    }

    template<class Visit>
    void batches(const arrow::Table& table, Visit visit) {
        arrow::TableBatchReader reader(table);
        std::shared_ptr<arrow::RecordBatch> batch;
        for (;;) {
            check(reader.ReadNext(&batch));
            if (!batch) return;
            for (const auto& column : batch->columns())
                if (column->null_count()) throw std::runtime_error("Unexpected null");
            visit(*batch);
        }
    }
}

void arrow_analysis(const std::string& path, Analysis& result, int workers) {
    const auto table = result.first
        ? load(path, workers, {{result.first, arrow::utf8()}, {result.second, arrow::utf8()}})
        : load(path, workers, {});
    const int width = table->num_columns();
    if (!result.first) result.columns.resize(width);
    std::vector<Cell> fields(width);
    std::vector<const arrow::StringArray*> columns(width);
    bool header = !result.first;
    batches(*table, [&](const arrow::RecordBatch& batch) {
        for (int i = 0; i < width; ++i) {
            const auto column = batch.column(i);
            if (column->type_id() != arrow::Type::STRING)
                throw std::runtime_error("Unexpected inferred profile column");
            columns[i] = static_cast<const arrow::StringArray*>(column.get());
        }
        for (std::int64_t row = 0; row < batch.num_rows(); ++row) {
            if (header) {
                header = false;
                continue;
            }
            for (int i = 0; i < width; ++i) {
                const auto value = columns[i]->GetView(row);
                fields[i] = {value.data(), value.size()};
            }
            result.add(fields.data(), width);
        }
    });
}

IdAggregation arrow_ids(const std::string& path, int workers) {
    const auto table = load(path, workers, {{"id", arrow::uint64()}});
    IdAggregation result;
    batches(*table, [&](const arrow::RecordBatch& batch) {
        const auto ids = std::static_pointer_cast<arrow::UInt64Array>(batch.column(0));
        for (std::int64_t row = 0; row < batch.num_rows(); ++row)
            result.add(ids->Value(row));
    });
    return result;
}

std::vector<Trade> arrow_trades(const std::string& path, int workers) {
    const auto table = load(path, workers, {{"note", arrow::utf8()}, {"quantity", arrow::int32()},
                                            {"amount", arrow::float64()}});
    std::vector<Trade> trades;
    trades.reserve(table->num_rows());
    batches(*table, [&](const arrow::RecordBatch& batch) {
        const auto notes = std::static_pointer_cast<arrow::StringArray>(batch.column(0));
        const auto quantities = std::static_pointer_cast<arrow::Int32Array>(batch.column(1));
        const auto amounts = std::static_pointer_cast<arrow::DoubleArray>(batch.column(2));
        for (std::int64_t row = 0; row < batch.num_rows(); ++row)
            trades.emplace_back(notes->GetString(row), quantities->Value(row), amounts->Value(row));
    });
    return trades;
}
}
