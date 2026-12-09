# Schema inspection with DuckDB

The PowerShell script compares csv-parser's full-file schema scan with DuckDB's
`read_csv_auto` followed by temporary table materialization and a row count.
It warms each executable once, alternates timing order and reports median,
average, minimum and maximum elapsed times. Supply the DuckDB CLI path if it is
outside `PATH`.

Run from the repository root in PowerShell.

```powershell
cmake -S . -B build/schema-info -DCSV_BUILD_PROGRAMS=ON -DCSV_BUILD_TESTS=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build build/schema-info --config Release --target csv_schema_info
benchmarks/comparisons/schema_info/compare_duckdb_schema_info.ps1 path/to/input.csv `
    -CsvSchemaInfo build/schema-info/programs/Release/csv_schema_info.exe -DuckDB duckdb -Runs 5
```
