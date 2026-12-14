#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>
#include <vector>
#include "../csv_exceptions.hpp"
#include "../csv_row.hpp"
#include "../raw_csv_data.hpp"
#include "row_overlay.hpp"

namespace csv {
    namespace internals {
        namespace data_frame {
            // Concrete backend identity only: deliberately no virtual functions.
            struct RowBackend {};

            struct CellBinding {
                const RowOverlay* overlay;
                size_t physical_column;
            };

            template<typename Container>
            inline void reserve_next(Container& values) {
                const size_t required = values.size() + 1;
                if (required > values.capacity()) {
                    values.reserve(std::max(required, values.capacity() * 2));
                }
            }

            inline void validate_column(size_t index, size_t count) {
                CSV_DEBUG_ASSERT(index < count);
                (void)index; (void)count;
            }

            inline bool validate_row(const std::vector<std::string>& row, size_t columns, CSVError& error) {
                error.clear();
                if (columns == 0 && !row.empty()) {
                    return fail_static(error, CSVErrorCode::InvalidArgument, "cannot insert a non-empty row into a DataFrame without columns");
                }
                if (row.size() != columns) {
                    return fail_static(error, CSVErrorCode::InvalidArgument, "inserted row field count must match DataFrame column count");
                }
                return true;
            }

            inline std::vector<CSVRow> select_parsed_rows(
                const std::vector<CSVRow>& rows, const std::vector<std::uint8_t>& mask, CSVError& error
            ) {
                error.clear();
                if (mask.size() != rows.size()) {
                    fail_static(error, CSVErrorCode::InvalidArgument, "selected row mask size must match DataFrame row count");
                    return {};
                }
                std::vector<CSVRow> selected;
                selected.reserve(static_cast<size_t>(std::count_if(mask.begin(), mask.end(),
                    [](std::uint8_t value) { return value != 0; })));
                for (size_t i = 0; i < rows.size(); ++i) {
                    if (mask[i]) { selected.push_back(rows[i]); }
                }
                return selected;
            }

            /** Shared lossless owned-row construction for insertion and materialization. */
            class RowStorageBuilder {
            public:
                explicit inline RowStorageBuilder(ConstColNamesPtr names, size_t source_start = 0)
                    : names_(std::move(names)), source_start_(source_start) {}

                inline void begin_row(size_t expected_fields = (std::numeric_limits<size_t>::max)(), size_t bytes = 0) {
                    const bool known_width = expected_fields != (std::numeric_limits<size_t>::max)();
                    // Offsets are chunk-local. Rotate between rows instead of accumulating
                    // arbitrarily large offsets when rebuilding a large table.
                    if (!data_ || data_->quote_arena.size() >= CSV_CHUNK_SIZE_DEFAULT || data_->fields.size() >= CSV_CHUNK_SIZE_DEFAULT) {
                        const auto page_fields = PAGE_SIZE / sizeof(RawCSVField);
                        data_ = known_width
                            ? std::make_shared<RawCSVData>((std::min)(page_fields, expected_fields), bytes)
                            : std::make_shared<RawCSVData>();
                        data_->col_names = std::const_pointer_cast<ColNames>(names_);
                        data_->source_start = source_start_;
                    }
                    field_start_ = data_->fields.size();
                    const auto fields = known_width ? expected_fields : names_->size();
                    data_->fields.reserve_for_source_size(field_start_ + fields);
                }

                inline void append_field(csv::string_view value) {
                    const size_t offset = data_->quote_arena.append_unpublished(value);
                    data_->fields.emplace_back(offset, value.size(), true);
                }

                inline CSVRow finish_row() const {
                    return CSVRow(data_, 0, field_start_, data_->fields.size() - field_start_);
                }

                static inline CSVRow make_row(const std::vector<std::string>& values, ConstColNamesPtr names) {
                    RowStorageBuilder storage(std::move(names));
                    size_t bytes = 0;
                    for (const auto& value : values) { bytes += value.size(); }
                    storage.begin_row(values.size(), bytes);
                    for (const auto& value : values) { storage.append_field(csv::string_view(value)); }
                    return storage.finish_row();
                }

                template<typename FieldAt>
                static inline std::vector<CSVRow> insert_column(
                    size_t count, ConstColNamesPtr names, size_t index,
                    const std::string& default_value, const FieldAt& field_at
                ) {
                    std::vector<CSVRow> rebuilt;
                    rebuilt.reserve(count);
                    RowStorageBuilder storage(names);
                    for (size_t row = 0; row < count; ++row) {
                        storage.begin_row();
                        for (size_t column = 0; column < names->size(); ++column) {
                            if (column == index) { storage.append_field(csv::string_view(default_value)); }
                            else {
                                const auto value = field_at(row, column < index ? column : column - 1);
                                storage.append_field(csv::string_view(value));
                            }
                        }
                        rebuilt.push_back(storage.finish_row());
                    }
                    return rebuilt;
                }

            private:
                ConstColNamesPtr names_;
                size_t source_start_;
                RawCSVDataPtr data_;
                size_t field_start_ = 0;
            };
        }
    }
}
