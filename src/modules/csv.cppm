module;

#include "csv.hpp"

export module csv;

export namespace csv {
    using csv::CSVBinding;
    using csv::CSVError;
    using csv::CSVField;
    using csv::CSVFileInfo;
    using csv::CSVFormat;
    using csv::CSVGuessResult;
    using csv::CSVReader;
    using csv::CSVRow;
    using csv::CSVWriter;
    using csv::DataFrame;
    using csv::DataFrameCell;
    using csv::DataFrameColumn;
    using csv::DataFrameExecutor;
    using csv::DataFrameOptions;
    using csv::DataFrameRow;
    using csv::DelimWriter;
    using csv::RowOverlay;
    using csv::RowOverlaySlot;
    using csv::TSVWriter;

    using csv::is_invocable_returning;
    using csv::make_csv_writer;
    using csv::make_tsv_writer;
    using csv::record_traits;
    using csv::set_decimal_places;
    using csv::try_chunk_parallel_apply;
    using csv::try_csv_data_types;
    using csv::try_get_col_names;
    using csv::try_get_col_pos;
    using csv::try_get_file_info;
    using csv::try_parse;
    using csv::try_parse_unsafe;

    #ifdef CSV_HAS_REFLECTION
    using csv::Rename;
    using csv::Transient;
    using csv::Reflectable;
    using csv::rename;
    #endif

    #if CSV_EXCEPTIONS_ENABLED
    using csv::chunk_parallel_apply;
    using csv::csv_data_types;
    using csv::deserialize;
    using csv::get_col_names;
    using csv::get_col_pos;
    using csv::get_file_info;
    using csv::parse;
    using csv::parse_no_header;
    using csv::parse_unsafe;
    using csv::serialize;

    using csv::operator""_csv;
    using csv::operator""_csv_no_header;
    #endif
}
