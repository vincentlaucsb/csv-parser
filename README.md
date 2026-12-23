# Vince's CSV Parser
[![CMake on Windows](https://github.com/vincentlaucsb/csv-parser/actions/workflows/cmake-multi-platform.yml/badge.svg)](https://github.com/vincentlaucsb/csv-parser/actions/workflows/cmake-multi-platform.yml) [![Memory and Thread Sanitizers](https://github.com/vincentlaucsb/csv-parser/actions/workflows/sanitizers.yml/badge.svg)](https://github.com/vincentlaucsb/csv-parser/actions/workflows/sanitizers.yml) [![codecov](https://codecov.io/gh/vincentlaucsb/csv-parser/graph/badge.svg?token=8gJtCOfP3d)](https://codecov.io/gh/vincentlaucsb/csv-parser)

I wanted a CSV library that was fast and reliable without forcing you into either:
 * A 1990s C-style API
 * A high-level wrapper that murders `malloc()` and your cache

This library tries to be **fast for developers** and **fast for your computer**.

- [Quick Start](#quick-start)
  - [Choosing a read API](#choosing-a-read-api)
  - [Load, edit and save a CSV](#load-edit-and-save-a-csv)
  - [Streaming large files with iterators](#streaming-large-files-with-iterators)
  - [Visiting borrowed rows](#visiting-borrowed-rows)
  - [Reading into local variables](#reading-into-local-variables)
  - [Reading into a struct](#reading-into-a-struct)
  - [Collecting records in a vector or deque](#collecting-records-in-a-vector-or-deque)
- [Performance and Memory Requirements](#performance-and-memory-requirements)
  - [DataFrame vs rapidcsv](#dataframe-vs-rapidcsv-dynamic-schema)
  - [Load a vector of native records](#load-a-vector-of-native-records-fixed-schema)
  - [Import profiling](#profile-a-csv-before-import-dynamic-schema)
  - [Frequency analysis](#count-values-in-two-columns-selected-columns)
  - [Aggregate vehicle listing IDs](#aggregate-vehicle-listing-ids-selected-columns)
- [Fully RFC 4180-Compliant (and Beyond) Parser](#fully-rfc-4180-compliant-and-beyond-parser)
- [Bug Reports](#bug-reports)
- [Documentation](#documentation)
- [Sponsors](#sponsors)
- [Related Projects](#related-projects)
- [Integration](#integration)
- [Features & Examples](#features--examples)

## Quick Start

### Choosing a read API

- [Bind local variables](#reading-into-local-variables) to sum a few known columns in a loop.
- [Read into a struct](#reading-into-a-struct) to pass related values to another function as one record.
- [Visit borrowed rows](#visiting-borrowed-rows) to inspect decoded fields during a callback.
- [Read a `CSVRow`](#streaming-large-files-with-iterators) to explore an unfamiliar schema or keep a complete row for later.

The [read API guide](https://vincentlaucsb.github.io/csv-parser/reading_apis.html)
compares bindings, structs and `CSVRow` with numbers, string views and owning strings at 1, 4 and 12 parser workers.

These examples use `trades.csv`.

```csv
price,symbol,quantity
189.25,AAPL,10
422.50,MSFT,5
```

### Load, edit and save a CSV

For a file that fits in memory, use a `DataFrame` to edit cells by row
and column name. Row numbers start at zero. This changes MSFT’s quantity
from `5` to `8` and writes the header and both rows to a new file.

```cpp
#include "csv.hpp"
#include <fstream>

int main() {
    csv::DataFrame<> trades("trades.csv");
    trades[1]["quantity"] = "8";
    csv::CSVWriter<std::ofstream>{"updated.csv"} << trades;
}
```

See the [DataFrame guide](https://vincentlaucsb.github.io/csv-parser/high_performance_etl.html#dataframe_keys)
and the [load, edit and save comparison with rapidcsv](benchmarks/comparisons/dataframe_roundtrip/README.md).

### Streaming large files with iterators

`CSVReader` reads the input in chunks. You can process files larger than RAM
by consuming each row as it arrives.

```cpp
#include "csv.hpp"
#include <iostream>

int main() {
    csv::CSVReader reader("trades.csv");
    for (const auto& row : reader) {
        std::cout << row["symbol"].get<>() << '\n';
    }
}
```

The reader infers the header and skips rows with a different field count by
default. For a headerless file, pass `csv::CSVFormat().no_header()` to keep the
first row and look up fields by position, such as `row[0]`.

The reader's iterator is single-pass. If you need to revisit rows, collect
them in a container or use a [DataFrame](#dataframes-for-random-access-and-editing).
For loops over the fields within a row, see [Field iteration and lifetimes](https://vincentlaucsb.github.io/csv-parser/row_iterators.html).

Saved rows own their decoded fields. Keep a row or field iterator alive
while using a borrowed field view. **API change** — `CSVRow::raw_str()`
was removed. Use `raw_length()` for the original byte count and
`byte_offset()` to locate the record in an unchanged source.
[Migration and record boundaries](https://vincentlaucsb.github.io/csv-parser/row_iterators.html)

### Visiting borrowed rows

Use `CSVReader::for_each_row` to inspect decoded text in source order. This example
counts empty fields without keeping any rows.

```cpp
#include "csv.hpp"

int main() {
    std::size_t empty = 0;
    csv::CSVReader reader("trades.csv");
    auto error = reader.for_each_row([&](csv::CSVRowView row) {
        for (auto field : row) empty += field.empty();
    });
    return error ? 1 : 0;
}
```

The view and all borrowed text expire when the callback returns. Copy text
you need later into a `std::string`. Check `row.size()` before indexing or
use `row.try_field(index, error)`. The callback always runs on the calling
thread, even with parallel parsing. Return `false` to stop successfully.
The next read on the same reader starts after the row you just visited.
For a full scan, prefer a `void` callback. Returning `bool` or `CSVError`
limits serial batching and disables parallel window prefetching, even
when the callback always continues.
See [callback controls and error handling](https://vincentlaucsb.github.io/csv-parser/reading_apis.html#row_callbacks).

### Reading into local variables

In C++11 and later, bind the columns you need once. Each successful
`read_row(binding)` updates the same local variables. Here the CSV header
`price` maps to `unit_price` and `quantity` maps to `shares`, even if the
columns are reordered.

```cpp
#include "csv.hpp"
#include <iostream>

int main() {
    csv::CSVReader reader("trades.csv");
    double unit_price = 0;
    int shares = 0;
    auto binding = reader.bind_columns(csv::column("price", unit_price),
                                       csv::column("quantity", shares));

    double total = 0;
    while (reader.read_row(binding)) {
        total += unit_price * shares;
    }
    std::cout << total << '\n';  // 4005 for trades.csv
}
```

For a fixed layout, pass the destinations in file order. With a
`std::string ticker` for the middle column in this file, the positional form is
`reader.bind_columns(unit_price, ticker, shares)`.

### Reading into a struct

With C++26 reflection enabled, the reader matches headers by name to public
data members declared directly in `Trade`. Each successful `read_row(trade)`
fills the same object. Here `price` comes first in the file and last in `Trade`.

```cpp
#include "csv.hpp"
#include <iostream>
#include <string>

struct Trade {
    std::string symbol;
    int quantity;
    double price;
};

int main() {
    csv::CSVReader reader("trades.csv");
    Trade trade{};
    while (reader.read_row(trade)) {
        std::cout << trade.symbol << ' ' << trade.quantity << ' '
                  << trade.price << '\n';
    }
}
```

For C++11 and later without reflection,
[map the columns with `csv::record_traits`](https://vincentlaucsb.github.io/csv-parser/high_performance_etl.html#typed_record_reads).
If a header differs from the member name, see
[header-name overrides](https://vincentlaucsb.github.io/csv-parser/high_performance_etl.html#binding_header_names).
For checked reads, including builds without exceptions, use
`reader.try_read_row(trade, error)`.

### Collecting records in a vector or deque

With `Trade` and `<vector>`, you can load the file in one line.

```cpp
std::vector<Trade> trades(csv::CSVReader{"trades.csv"});
```

With an open reader, `std::vector<Trade> trades(reader);` consumes the remaining
records in order. The conversion is explicit and requires exceptions. Use
`std::string` for mapped text. The vector conversion rejects borrowed
`csv::string_view` fields before consuming any records.

To keep every column without defining a mapping, construct a vector of
ordinary rows. Each row keeps its input storage alive after the reader
goes out of scope. Use bounded batches if the file is too large to retain.

```cpp
std::vector<csv::CSVRow> rows(csv::CSVReader{"trades.csv"});
```

For other containers, pass the iterators from `rows<Trade>()` to the
constructor. For example, with `<deque>` you can write

```cpp
csv::CSVReader reader("trades.csv");
auto rows = reader.rows<Trade>();
std::deque<Trade> trades(rows.begin(), rows.end());
```

Use owning strings here too. A `csv::string_view` member can be
invalidated by the next successful typed read, including an iterator advance.

You can also fill a vector directly with `read_chunk()`. Pass
`trades.max_size()` to collect the remaining records in one call, or call it
in a loop with a limit such as `4096` to process one batch at a time.

```cpp
csv::CSVReader reader("trades.csv");
std::vector<Trade> trades;
reader.read_chunk(trades, trades.max_size());
```

## Performance and Memory Requirements
This library combines SIMD-accelerated parsing, memory-mapped I/O, careful memory layout, minimal allocation, and parallel parsing to process large CSV files quickly, even when they exceed available RAM.

Specifically, this library implements a speculative parallel parsing algorithm based on the approach described by Ge, Li,
Eilebrecht, Chandramouli, and Kossmann in "Speculative Distributed CSV Data
Parsing for Big Data Analytics," SIGMOD '19, pp. 883-899,
[doi:10.1145/3299869.3319898](https://doi.org/10.1145/3299869.3319898).

### Show me the numbers
These [benchmarks](benchmarks/README.md) measure different jobs, from editing
a document to loading a vector of native records. We ran each comparison
with a warm file cache on an Intel Core i5-12400 (6 cores, 12 logical CPUs).
Throughput uses decimal MB/s or GB/s. In the box plots, the line marks the
median, the box spans the middle 50% of runs and the whiskers show the full range.

With a **dynamic schema**, readers discover the columns at runtime. With a
**fixed schema**, they populate a predefined record type. **Selected columns**
means the benchmark only uses the named fields. Apache Arrow C++ builds a
table of the requested columns. We include rapidcsv in the editable
document comparison.

#### DataFrame vs rapidcsv (Dynamic schema)

With one worker, csv-parser loaded, edited and saved five million rows in
**2.56 seconds**. With twelve workers the full round trip took **1.95 seconds**.
rapidcsv took 3.77 seconds to load the document and 10.30 seconds for the round trip.

![Load, edit and save five million records. Median round-trip times were 2.56 s and 1.95 s for csv-parser with one and twelve workers, and 10.30 s for rapidcsv.](docs/assets/dataframe-roundtrip.svg)

Both libraries changed the same two cells by column name and saved the
whole document. We checked every saved byte after timing.
[DataFrame and rapidcsv results](benchmarks/comparisons/dataframe_roundtrip/README.md)

#### Load a vector of native records (Fixed schema)

![File to native structs with 12 workers. csv-parser reached 758.2 MB/s and Apache Arrow reached 647.4 MB/s.](docs/assets/file-to-native-structs.svg)

Each reader loads the same 2.19 GB quoted CSV into a vector of 25 million structs,
retaining a decoded string, an integer, and a double per row. csv-parser uses
`std::vector<Trade>(reader)` with an explicit format. Arrow reads the three named
columns into a table and then fills the same owning C++ vector.
[Measurements and reproduction steps](benchmarks/comparisons/native_structs/README.md)

#### Profile a CSV before import (Dynamic schema)

How wide should each column be? Each reader discovers the schema at runtime
and visits all 40 million decoded fields. The profile counts records and
columns, tracks empty fields, maximum length and total bytes per column,
and finds the longest decoded record. csv-parser uses `for_each_row`
with one ordered callback on the calling thread. The results include
a separate `CSVRow` control in the [tables](benchmarks/comparisons/analysis/README.md).

![Import profile of five million quoted records. With 12 workers csv-parser reached 1,383.9 MB/s and Apache Arrow reached 824.3 MB/s.](docs/assets/import-profile.svg)

[Storage comparison with master](benchmarks/comparisons/analysis/compact/README.md) includes the cost of collecting rows and revisiting one column or every field.

#### Count values in two columns (Selected columns)

Which positions appear most often on California's state payroll?
Each reader builds separate frequency tables for `Entity Name` and
`Position` across 246,497 records.

![California payroll frequencies. With 12 workers csv-parser reached 871.7 MB/s and Apache Arrow reached 636.4 MB/s.](docs/assets/payroll-frequency.svg)

The five-million-row quoted file pairs a text column, `state`, with an
unsigned integer, `quantity`. Every reader uses the same C++ maps and
numeric conversion, including rust-csv through FFI.

![State and quantity frequencies. With 12 workers csv-parser reached 642.2 MB/s and Apache Arrow reached 611.0 MB/s.](docs/assets/quoted-frequency.svg)

[Import profiles, frequency tables and verification](benchmarks/comparisons/analysis/README.md)

#### Aggregate vehicle listing IDs (Selected columns)

![Vehicle ID aggregation. With 12 workers csv-parser reached 4.60 GB/s and Apache Arrow reached 2.67 GB/s.](docs/assets/vehicle-id-aggregation.svg)

With twelve workers csv-parser scanned a 1.45 GB Craigslist CSV in
**0.315 seconds (4.60 GB/s)** to compute the count, minimum,
maximum and sum of listing IDs. [Vehicle ID measurements](benchmarks/comparisons/vehicle_ids/README.md)

#### Load a small CSV into native structs

Glaze loaded the [30-row file](benchmarks/comparisons/small_files/mixed30.csv)
in 36.94 µs and csv-parser took 40.13 µs. On the 1,177-row file, csv-parser
took 241.1 µs and Glaze took 301.2 µs.

Both files have the same ten columns, including integers, floating-point
values, booleans, UTC timestamps, dates and strings.

![Median time per file for 30 and 1,177 rows. csv-parser took 40.13 and 241.1 µs, Glaze 36.94 and 301.2 µs, and fast-cpp-csv-parser* 410.7 and 715.7 µs.](docs/assets/small-files.svg)

\* fast-cpp-csv-parser rounded 4 prices in the smaller file and 100 in the
larger file to an adjacent `double`. For example, it returned
`-4.124999999999999` for `-4.125`. Glaze and csv-parser matched every value.

Each reader used one thread. Times include opening and closing the file,
matching the header, converting the fields and building the vector.
[Measurements, conversion adapters and reproduction steps](benchmarks/comparisons/small_files/README.md)

## Fully RFC 4180-Compliant (and Beyond) Parser
This CSV parser is a fully [RFC 4180](https://www.rfc-editor.org/rfc/rfc4180.txt)-compliant parser out of the box. We do not disable embedded newline detection by default just so we can look better on benchmarks.

Furthermore, this parser can:
 * Infer dialect (column names and delimiter)
 * Ignore comments in leading rows and elsewhere
 * Handle rows of different lengths
 * Handle Windows `\r\n`, Unix `\n`, and old Mac `\r` newlines seamlessly

By default:
 * Rows of variable length are silently ignored, although you may elect to keep them or report an error
 * ANSI/UTF-8 encoding is assumed, and UTF-8 byte-order marks (BOM) are automatically stripped
 * Files with UTF-16/32 BOMs are rejected with an error; run them through a transcoder first

## Bug Reports
This CSV parser has:
 * An extensive Catch2 test suite
 * Tests of various CMake and non-CMake builds across g++, clang, MSVC, and MinGW
 * Address, thread safety, and undefined behavior checks with ASan, TSan, and Valgrind (see [GitHub Actions](https://github.com/vincentlaucsb/csv-parser/actions))

With that being said, I welcome genuine bug reports brought in good faith. This includes:

- Crashes, memory leaks, data corruption, or race conditions
- Incorrect parsing of valid CSV files
- Performance regressions on real-world data
- API issues that affect practical use cases

When reporting compiler or integration issues, please mention which form of the library you're using:
- Single-header
- Regular headers + your own build system
- CMake

**Note:** Please keep reports focused on real-world problems.
Questions about extremely edge-case behavior (e.g. "what should `,,,` return?") do not belong in the issue tracker.

## Documentation

In addition to the [Features & Examples](#features--examples) below, an [extensive documentation site](https://vincentlaucsb.github.io/csv-parser/) contains more examples, details, interesting features, and instructions for less common use cases.

## Sponsors
If you use this library for work, please [become a sponsor](https://github.com/sponsors/vincentlaucsb). Your donation
will fund continued maintenance and development of the project.

## Related Projects

- [csvzall](https://github.com/vincentlaucsb/csvzall) is a command-line tool built on csv-parser for transforming CSV files and loading them into SQLite or PostgreSQL.
- [obsidian-csvzall](https://github.com/vincentlaucsb/obsidian-csvzall) brings csvzall into Obsidian so you can edit CSV files and chart data in your vault.
- [svgplot](https://github.com/vincentlaucsb/svgplot) is the C++ plotting library that generates this README's [benchmark charts](#show-me-the-numbers).

## Integration
While C++20 is recommended, C++11 is the minimum version required. This library makes extensive use of string views, and uses
[Martin Moene's string view library](https://github.com/martinmoene/string-view-lite) if `std::string_view` is not available.

SIMD acceleration is enabled by default when the build/compiler flags support it. If needed, you can force scalar-only parsing with `CSV_NO_SIMD=ON` in CMake or by defining `CSV_NO_SIMD 1` before including the library headers.

Exception support is detected automatically. Use `-DCSV_ENABLE_EXCEPTIONS=OFF`
with CMake, or your compiler's exception-disabled flags, to select the explicit-error
API. See the [Godot / no-exceptions guide](https://vincentlaucsb.github.io/csv-parser/no_exceptions.html)
for engine-owned resources, conversions, DataFrames, writing, and error semantics.

### Threading Modes

`CSVReader` automatically chooses a parser worker count for large files and
streams. Consume each reader from one thread. The default input budget is
10 MB per parser worker. For larger files, `CSVRow` normally requests half
that amount to leave room for decoded fields. A long record can still use the
full budget. Setting `chunk_size()` fixes the total input window shared by all
workers. It must fit your longest record.

For more details and how to tune the parser, see the [CSV Tuning guide](https://vincentlaucsb.github.io/csv-parser/csv_tuning.html).

### Emscripten / WebAssembly
On Emscripten, `CSV_ENABLE_THREADS` is forced off and memory-mapped parsing is replaced by the stream-based parser. The filename constructor (`CSVReader("file.csv")`) still works—it opens an `std::ifstream` internally instead of using mmap.

Emscripten builds support the same explicit-error APIs with exceptions disabled. CMake no longer forces exception handling on; use the compiler settings appropriate for the application.

### Single Header
**[📥 Download csv.hpp](https://vincentlaucsb.github.io/csv-parser/csv.hpp)** — Available on GitHub Pages

Or copy the URL:
```
https://vincentlaucsb.github.io/csv-parser/csv.hpp
```

 * The file is automatically generated and deployed on every commit to `master`, ensuring you always have the latest version
 * If you need a pinned version, check the **Releases** page

Please see the [single_header](https://github.com/vincentlaucsb/single_header) project if you are interested in using the same C++ amalgamator this library uses. It is a Clang-backed executable that supports stitching (collapsing a method's declaration and implementation), namespace collapsing, `#include` hoisting/deduplication and other optimizations.

### CMake Instructions
For an existing checkout, link the `csv` target. An ordinary clone skips the
`tests/data` submodule. Embedded builds leave tests, programs and benchmarks
out of the default build, even when the parent application builds its own tests.

```cmake
add_subdirectory(csv-parser)
target_link_libraries(my_app PRIVATE csv)
```

To skip downloading the benchmark files too, use a sparse clone for the core library.

```sh
git clone --depth 1 --filter=blob:none --sparse https://github.com/vincentlaucsb/csv-parser.git
git -C csv-parser sparse-checkout init --cone
git -C csv-parser sparse-checkout set cmake include third_party
```

CMake builds use fast_float for floating-point conversion. They reuse a compatible
fast_float 9.x target or installed package when available and bundle v9.0.0 for
offline builds. Set `CSV_USE_FAST_FLOAT=OFF` to use the same conversion paths as
the standalone header. [Bundled dependency details](third_party/fast_float/README.md)

`csv-parser` respects the normal CMake `CMAKE_CXX_STANDARD` variable. If no
standard is provided, it defaults to C++20. The project-specific
`CSV_CXX_STANDARD` option is also supported as an explicit override:

1. `CSV_CXX_STANDARD`, when set
2. `CMAKE_CXX_STANDARD`, when set
3. C++20 by default

For example:

```cmake
set(CMAKE_CXX_STANDARD 17)
add_subdirectory(csv-parser)
```

or, if you want the csv-parser subtree to use a specific standard regardless of
the parent project default:

```cmake
set(CSV_CXX_STANDARD 11)
add_subdirectory(csv-parser)
```

#### C++ modules

For a reader-only build, use CMake 3.28 or newer with a module-capable
compiler and generator. Include `src/modules` in a sparse checkout.

```cmake
set(CSV_ENABLE_READER_MODULE ON)
add_subdirectory(csv-parser EXCLUDE_FROM_ALL)
target_link_libraries(my_app PRIVATE csv::reader_module)
```

```cpp
#include <string>
#include <vector>
import csv.reader;

struct Reading { double value; std::string label; };

int main() {
    // C++26 reflection matches columns by name, in either order.
    std::vector<Reading> rows(csv::CSVReader{"readings.csv"});
}
```

The module works with C++20 for ordinary rows and explicit bindings. For
the example above, enable C++26 reflection for the parser, module and
consumer together (GCC 16 with `-std=c++26 -freflection`). Use the same
language standard and compiler flags across those targets.

With GCC 16 on MinGW the module targets enable link-time optimization
(`-flto`) for C++ consumers to avoid duplicate definitions of imported
lookup tables. This can increase link time.

`csv.reader` omits DataFrame, writers and free-standing utility functions.
For the full API, set `CSV_ENABLE_MODULE` to `ON`, link `csv::module` and
use `import csv;`. Enabling both options builds separate libraries.

#### FetchContent

Git source archives omit the benchmark tree and test data. Set
`CSV_PARSER_REVISION` to the commit you want to use.

```cmake
include(FetchContent)
FetchContent_Declare(csv_parser
    URL "https://github.com/vincentlaucsb/csv-parser/archive/${CSV_PARSER_REVISION}.tar.gz")
FetchContent_MakeAvailable(csv_parser)
target_link_libraries(my_app PRIVATE csv)
```

If you use `GIT_REPOSITORY` instead, add `GIT_SUBMODULES ""` to
`FetchContent_Declare` (CMake 3.16+) to skip test data. Git still checks
out tracked benchmarks. CMake build options take effect after the download.

#### Developing the library

For a standalone build, initialize the fixtures before configuring a fresh
build directory to enable developer settings, tests and programs by default.

```sh
git submodule update --init --recursive tests/data
cmake -S . -B build/dev
```

Use `-DCSV_DEVELOPER=OFF` for a fresh library-only build with fixtures present.
`CSV_BUILD_TESTS` and `CSV_BUILD_PROGRAMS` can be set separately. Use a full
checkout for [benchmark development](benchmarks/README.md).

### Bazel Instructions

This library is available on the Bazel Central Registry. To use it:

- Add the desired version from the [Bazel Central Registry](https://registry.bazel.build/modules/csv-parser) to your project's `MODULE.bazel`:
  ```bazel
  bazel_dep(name = "csv-parser", version = "1.2.3")
  ```
- Add `"@csv-parser"` to the `deps = []` section of your `cc_library` or `cc_binary` build rule.
- Include the `csv.hpp` header in your project.

### JavaScript Bindings

[`quail-csv` on npm](https://www.npmjs.com/package/quail-csv) brings the C++
parser and writer to browsers and Node.js as precompiled WebAssembly.
Try the [playground](https://vincentlaucsb.github.io/csv-parser/javascript/playground.html)
or see the [JavaScript documentation](https://vincentlaucsb.github.io/csv-parser/javascript/)
for installation, the single-file browser import and worker support.

### Python Bindings
Experimental Python bindings live under [`python/`](python/). See
[`python/README.md`](python/README.md) for build instructions, API notes, and
benchmarks.

## Features & Examples

### Memory-Mapped I/O and Streams
When passing in a file path to `CSVReader`, memory-mapped I/O is used as it is the most performant.

However, most finite streams implementing `std::istream`, such as `std::stringstream` and `std::ifstream`, are supported as well as non-seekable streams. `CSVReader` is capable of taking a stream by reference, although it is recommended to pass in an owning `std::unique_ptr<std::istream>` for memory safety.

Both memory-mapped and `std::istream` paths benefit from having a background parsing thread, unless disabled.

```cpp
CSVFormat format;
// custom formatting options go here

CSVReader mmap("some_file.csv", format);

std::unique_ptr<std::istream> infile_ptr(new std::ifstream("some_file.csv", std::ios::binary));
CSVReader ifstream_reader(std::move(infile_ptr), format);

std::stringstream my_csv;
CSVReader sstream_reader(my_csv, format);
```

### Indexing by Column Names
Retrieving values using a column name string is a cheap, constant time operation with `EXACT` matching; with `CASE_INSENSITIVE`, the key is normalized before lookup.

```cpp
# include "csv.hpp"

using namespace csv;

...

// Pass in a format to customize lookup behavior: defaults to EXACT matching
CSVFormat format;
format.column_names_policy(ColumnNamePolicy::CASE_INSENSITIVE);

CSVReader reader("very_big_file.csv", format);
double sum = 0;

for (const auto& row : reader) {
    // Note: Can also use index of column with [] operator
    sum += row["Total Salary"].get<double>();
}

...
```

### Reading Into Typed Fields

See [Reading into local variables](#reading-into-local-variables) for a complete loop or
[Reading into a struct](#reading-into-a-struct) for whole records.
To bind selected CSV columns to specific variables or members of an existing
object, use `bind_columns()`. For example, with the `Trade` type from the
Quick Start, you can read just `symbol` and `price` in C++11 and later.

```cpp
csv::CSVReader reader("trades.csv");
Trade trade{};
auto binding = reader.bind_columns(csv::column("symbol", trade.symbol),
                                   csv::column("price", trade.price));
while (reader.read_row(binding)) {
    std::cout << trade.symbol << ' ' << trade.price << '\n';
}
```

Use `reader.bind_columns(trade.price, trade.symbol, trade.quantity)` for the
first three physical columns of the Quick Start file, or use
`csv::column(index, destination)` for specific zero-based positions. File and
stream readers use the same header and delimiter inference as ordinary reads. Named bindings resolve once
against the reader's inferred or explicitly supplied column names.
If a vendor calls its symbol column `ticker`, bind `csv::column("ticker", trade.symbol)`.
See [header-name overrides](https://vincentlaucsb.github.io/csv-parser/high_performance_etl.html#binding_header_names)
for the C++26 reflected equivalent. Positional bindings skip the inferred header
just as ordinary reads do.
For headerless input, use `CSVFormat::no_header()` to read the first record
as data, or use `CSVFormat::column_names(...)` to also supply names for
named bindings.

Each read stages the selected values before updating the destinations in
binding argument order. A CSV conversion or width error preserves every
destination. See the [ETL guide](docs/source/high_performance_etl.md) for
explicit-error calls and string-view lifetimes.

### Numeric, Boolean, and Timestamp Conversions

Use `get<T>()` when the field must convert and `try_get(out)` when your code
handles empty or malformed values. Integer conversions check the target's
range and reject negative values for unsigned types.

```cpp
csv::CSVReader reader("trades.csv");
for (const auto& row : reader) {
    const int quantity = row["quantity"].get<int>();  // Throws on an invalid quantity.
    double price;
    if (row["price"].try_get(price)) {
        std::cout << quantity * price << '\n';
    }
}
```

| API | Behavior | Notes |
| --- | --- | --- |
| `get<T>()` | On success, returns `T`. On failure, throws `std::runtime_error`. | Supports integral, floating point, `bool`, and `std::chrono` targets. |
| `try_get<T>(out)` | On success, writes `out` and returns `true`. On failure, returns `false`. | Non-throwing equivalent to `get<T>()`. |
| `std::optional<T> value = field`<br>![C++17 or later](docs/assets/badges/cpp17.svg) | On success, returns a populated optional. On failure, returns `std::nullopt`. | Uses the same conversion rules as `try_get<T>()`. |
| `field.as<T>()`<br>![C++23 or later](docs/assets/badges/cpp23.svg) | On success, returns `std::expected<T, CSVConversionError>`. On failure, returns `std::unexpected(CSVConversionError)`. | See the [Scalar Conversion Reference](https://vincentlaucsb.github.io/csv-parser/scalar_conversions.html) for details. |
| `try_parse_hex<T>(out)` | On success, writes an integral `T` and returns `true`. On failure, returns `false`. | Allows hex with or without the `0x` prefix. |
| `try_parse_decimal(out, decimal_symbol)` | On success, writes `long double` and returns `true`. On failure, returns `false`. | Parses decimal numbers that use a non-`.` decimal separator. |
| `try_parse_timestamp<T>(out)` | On success, writes a timestamp/duration target and returns `true`. On failure, returns `false`. | `uint64_t` Unix timestamps and `std::chrono` targets work in all supported C++ versions. |

Additional conversion details:

| Target | Supported input |
| --- | --- |
| Integral types | Decimal numbers, plus hex notation with `0x` when using `get<T>()`; unsigned targets reject negative values. |
| Floating point types | Decimal and scientific notation; precision loss is not currently checked. |
| `bool` | `true` or `false`, case-insensitive. |
| `std::chrono::system_clock::time_point` / `std::chrono::duration` | ISO 8601 timestamps such as `2024-01-01T12:00:00Z`, plus compact forms such as `2024-01-01 12:00:00`. |

For hex, custom decimal separators, and timestamp examples, see the
[Scalar Conversion Reference](https://vincentlaucsb.github.io/csv-parser/scalar_conversions.html).
The same conversion rules are available outside csv-parser through [classify_scalar](https://github.com/vincentlaucsb/classify_scalar).

### Converting to JSON
You can serialize individual rows as JSON objects keyed by column name, or as plain JSON arrays.

All items are properly escaped, although it is up to you to construct larger JSON documents properly.

```cpp
# include <sstream>
# include "csv.hpp"

using namespace csv;

...

CSVReader reader("very_big_file.csv");
std::stringstream my_json;

for (const auto& row : reader) {
    my_json << row.to_json() << std::endl;
    my_json << row.to_json_array() << std::endl;

    // You can pass in a vector of column names to
    // slice or rearrange the output JSON
    my_json << row.to_json({ "A", "B", "C" }) << std::endl;
    my_json << row.to_json_array({ "C", "B", "A" }) << std::endl;
}

```

### Specifying the CSV Format
By default, `CSVReader` infers the delimiter and header row. Passing one delimiter
fixes it; passing a list supplies candidates. Header inference continues unless
`header_row()`, `no_header()`, or `column_names()` is set. Other omitted options
retain their defaults.

```cpp
# include "csv.hpp"
# include ...

using namespace csv;

CSVFormat format;
format.delimiter('\t')  // Fix the delimiter to tab
      .quote('~')
      .header_row(2);   // Header is on 3rd row (zero-indexed)
      // .no_header();  // Parse CSVs without a header row
      // .quote(false); // Turn off quoting

// Alternatively, use format.delimiter({ '\t', ',', ';' }) to guess among candidates.

CSVReader reader("weird_csv_dialect.csv", format);
```

#### Trimming Whitespace
```cpp
// Make sure you don't include your intended delimiter or newlines when calling trim()
CSVFormat format;
format.trim({ ' ', '\t'  });
```

#### Handling Variable Numbers of Columns and Empty Rows
Sometimes, the rows in a CSV are not all of the same length. Whether this was intentional or not,
this library is built to handle all use cases.

```cpp
CSVFormat format;

// Default: Silently ignoring rows with zero, missing or extraneous columns
format.variable_columns(false); // Shorthand
format.variable_columns(VariableColumnPolicy::IGNORE_ROW);

// Case 2a: Keeping variable-length rows and empty rows
format.variable_columns(true); // Shorthand
format.variable_columns(VariableColumnPolicy::KEEP);

// Case 2b: Keeping variable-length rows but dropping empty rows
format.variable_columns(VariableColumnPolicy::KEEP_NON_EMPTY);

// Case 3: Throwing an error if variable-length rows are encountered
format.variable_columns(VariableColumnPolicy::THROW);

```

#### Setting Column Names
If a CSV file does not have column names, you can specify your own:

```cpp
std::vector<std::string> col_names = { ... };
CSVFormat format;
format.column_names(col_names);
```

### Parsing an In-Memory String
`parse()` and `parse_unsafe()` are the canonical shorthands for parsing large in-memory `std::string` or `std::string_view`.
`parse_unsafe()` does **not** copy the string internally (unlike `parse()`), so make sure you materialize all the rows you need before your
source goes out of scope.

```cpp
# include "csv.hpp"

using namespace csv;

...

// Method 1: Using parse_unsafe()
std::string csv_string = "Actor,Character\r\n"
    "Will Ferrell,Ricky Bobby\r\n"
    "John C. Reilly,Cal Naughton Jr.\r\n"
    "Sacha Baron Cohen,Jean Giard\r\n";

auto rows = parse_unsafe(csv_string);
for (auto& r : rows) {
    // Do stuff with row here (should be safe as long as csv_string does not go out of scope)
}

// Method 2: Using _csv operator
auto literal_rows = "Actor,Character\r\n"
    "Will Ferrell,Ricky Bobby\r\n"
    "John C. Reilly,Cal Naughton Jr.\r\n"
    "Sacha Baron Cohen,Jean Giard\r\n"_csv;

for (auto& r : literal_rows) {
    // Do stuff with row here
}

```

### DataFrames for Random Access and Editing

For files that fit comfortably in memory, `DataFrame` provides fast and powerful keyed access, in-place updates, and grouping operations—all built on the same high-performance parser. It uses the same parsing pipeline as `CSVReader` but retains the results in memory for both row-wise and column-wise random access.

**Load, Edit, and Save a Document**

```cpp
#include <fstream>
#include "csv.hpp"

csv::DataFrame<> doc("data.csv");
doc.column_view("a")[1] = "new value"; // Second data row, column "a"
std::ofstream output("new.csv");
auto writer = csv::make_csv_writer(output);
writer << doc; // Writes the header row and all edits
```

The filename constructor creates an unkeyed frame and guesses the input format,
like `CSVReader`. An explicit `CSVFormat` can be passed as the second
argument, e.g. `DataFrame<>("data.csv", CSVFormat().delimiter(';').header_row(0))`.

In C++20, use `writer.write_rows(doc)` to append data rows to a file that already
has a header. For keyed lookups, duplicate-key policies, and grouping, see the
[DataFrame examples](https://vincentlaucsb.github.io/csv-parser/high_performance_etl.html#dataframe_keys).

### File-backed indexing and editing

Use the optional [indexed editor](docs/source/indexed_editor.md) to browse and
edit a seekable CSV without retaining every decoded cell in memory. The editor
can return the first page while the rest of the file remains unindexed. Saving
copies unchanged record ranges and encodes only affected records.
Enable `CSV_BUILD_INDEXED_EDITOR` in a source build, link `csv_indexed`, and
include `<csv_indexed.hpp>`.

### Batch ETL

Use `read_chunk()` to process a large file in bounded batches or
`chunk_parallel_apply()` to aggregate columns independently across batches.
See the [High Performance ETL guide](https://vincentlaucsb.github.io/csv-parser/high_performance_etl.html) for worked examples.

### Writing CSV Files
*For a more in-depth guide, check out the [Doxygen page on CSV writing](https://vincentlaucsb.github.io/csv-parser/csv_writing_guide.html).*

Writing CSVs is powered by the generic `DelimWriter`, with helpful factory functions like `make_csv_writer()` and `make_tsv_writer()` that cut down on boilerplate.

```cpp
#include "csv.hpp"
#include ...

using namespace csv;
using namespace std;

...

stringstream ss; // Can also use ofstream, etc.

auto writer = make_csv_writer(ss);
// auto writer = make_tsv_writer(ss);               // For tab-separated files
// DelimWriter<stringstream, '|', '"'> writer(ss);  // Your own custom format
// set_decimal_places(2);                           // How many places after the decimal will be written for floats
// writer.set_auto_flush(false);                    // Buffer writes until flush()/destructor

writer << vector<string>({ "A", "B", "C" })
    << deque<string>({ "I'm", "too", "tired" })
    << list<string>({ "to", "write", "documentation." });

// Uses compile-time templates
writer << array<string, 3>({ "The quick brown", "fox", "jumps over the lazy dog" });
writer << make_tuple(1, 2.0, "Three", "Quatro");

// write_row() accepts a row container/tuple or individual field arguments
writer.write_row(67, "six", "seven", 6.7, "mogged");
...
```

You can pass in arbitrary types into `DelimWriter` by defining a conversion function for that type to `std::string`.

#### C++20 Ranges: Efficient writing for `CSVRow`, `DataFrameRow`, and STL containers
With C++20 and exceptions enabled, `writer << row` accepts `CSVRow` and
`DataFrameRow` directly, and `writer.write_rows(rows)` accepts ranges of rows.
Native CSV fields can be read as string views; DataFrame fields preserve edits
and may own copied text.

In C++11 and later, `try_write_row(error, row)` writes one row and
`try_write_frame(frame, error)` writes an entire `DataFrame`, including its
header. C++20 adds `try_write_rows(rows, error)` for data rows only. These checked
APIs are available with exceptions enabled or disabled. Check each result before
making another checked call, then use `try_flush(error)` or an owned file's
`try_close(error)` to observe output errors.

An empty field is written as `""` (if standard `"` is used as the quoting character)
so a row containing a single empty field stays distinct from a row with no fields, which produces a blank line.
