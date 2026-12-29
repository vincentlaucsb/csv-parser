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
                explicit inline RowStorageBuilder(ConstColNamesPtr names)
                {
                    arena_.reset(names, 0, 4096);
                }

                inline void begin_row(size_t fields) {
                    arena_.expect(fields);
                    count_ = 0;
                }

                inline void append_field(csv::string_view value) {
                    auto* p = arena_.prepare(count_, value.size());
                    if (!p) { ++count_; return; }
                    if (!value.empty()) std::memcpy(p, value.data(), value.size());
                    arena_.commit(count_++, value.size());
                }

                // Reordered rows can share a block while pointing into
                // unrelated parts of the source file.
                inline CSVRow finish_row(CSVError& error, size_t source_offset = 0) {
                    const auto record = arena_.finish(count_);
                    if (!record) {
                        packed_row_too_large(error);
                        return {};
                    }
                    return CSVRow(arena_.owner(), source_offset, record, count_, 0);
                }

                static inline CSVRow make_row(const std::vector<std::string>& values, ConstColNamesPtr names, CSVError& error) {
                    RowStorageBuilder storage(std::move(names));
                    storage.begin_row(values.size());
                    for (const auto& value : values) { storage.append_field(csv::string_view(value)); }
                    return storage.finish_row(error);
                }

                template<typename FieldAt>
                static inline std::vector<CSVRow> insert_column(
                    size_t count, ConstColNamesPtr names, size_t index,
                    const std::string& default_value, CSVError& error, const FieldAt& field_at
                ) {
                    std::vector<CSVRow> rebuilt;
                    rebuilt.reserve(count);
                    RowStorageBuilder storage(names);
                    for (size_t row = 0; row < count; ++row) {
                        storage.begin_row(names->size());
                        for (size_t column = 0; column < names->size(); ++column) {
                            if (column == index) { storage.append_field(csv::string_view(default_value)); }
                            else {
                                const auto value = field_at(row, column < index ? column : column - 1);
                                storage.append_field(csv::string_view(value));
                            }
                        }
                        rebuilt.push_back(storage.finish_row(error));
                        if (error) return {};
                    }
                    return rebuilt;
                }

            private:
                PackedWriter<false> arena_;
                size_t count_ = 0;
            };
        }
    }
}
