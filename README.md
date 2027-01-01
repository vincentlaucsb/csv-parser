# Vince's CSV Parser
[![CMake on Windows](https://github.com/vincentlaucsb/csv-parser/actions/workflows/cmake-multi-platform.yml/badge.svg)](https://github.com/vincentlaucsb/csv-parser/actions/workflows/cmake-multi-platform.yml) [![Memory and Thread Sanitizers](https://github.com/vincentlaucsb/csv-parser/actions/workflows/sanitizers.yml/badge.svg)](https://github.com/vincentlaucsb/csv-parser/actions/workflows/sanitizers.yml) [![codecov](https://codecov.io/gh/vincentlaucsb/csv-parser/graph/badge.svg?token=8gJtCOfP3d)](https://codecov.io/gh/vincentlaucsb/csv-parser)

I wanted a CSV library that was fast and reliable without forcing you into either:
 * A 1990s C-style API
 * A high-level wrapper that murders `malloc()` and your cache

This library tries to be **fast for developers** and **fast for your computer**.

Just want to open a file? [**Try Quail CSV in your browser**](https://vincentlaucsb.github.io/csv-parser/web-viewer/).
Drop in a CSV or TSV, edit a few cells and save a copy. Your file stays
on your device. You can install Quail and use it offline, too.
You can also [open a local CSV in the csvzall viewer](https://vincentlaucsb.github.io/csvzall/viewer/).

- [Quick Start](#quick-start)
  - [Streaming large files with iterators](#streaming-large-files-with-iterators)
  - [Choosing a read API](#choosing-a-read-api)
  - [Visiting borrowed rows](#visiting-borrowed-rows)
  - [Reading into local variables](#reading-into-local-variables)
  - [Reading into a struct](#reading-into-a-struct)
  - [Collecting records in a vector or deque](#collecting-records-in-a-vector-or-deque)
  - [Load, edit and save a CSV](#load-edit-and-save-a-csv)
- [Performance and Memory Requirements](#performance-and-memory-requirements)
  - [DataFrame vs rapidcsv](#dataframe-vs-rapidcsv-dynamic-schema)
  - [Load a vector of native records](#load-a-vector-of-native-records-fixed-schema)
  - [Import profiling](#profile-a-csv-before-import-dynamic-schema)
  - [Frequency analysis](#count-values-in-two-columns-selected-columns)
  - [Aggregate vehicle listing IDs](#aggregate-vehicle-listing-ids-selected-columns)
  - [Load a small CSV into native structs](#load-a-small-csv-into-native-structs)
- [Fully RFC 4180-Compliant (and Beyond) Parser](#fully-rfc-4180-compliant-and-beyond-parser)
- [Bug Reports](#bug-reports)
- [Documentation](#documentation)
- [Sponsors](#sponsors)
- [Related Projects](#related-projects)
- [Integration](#integration)
- [Features & Examples](#features--examples)
- [Acknowledgments](#acknowledgments)

## Quick Start

### Streaming large files with iterators

A range-based `for` is all you need. `CSVReader` reads in chunks, so the
file can be bigger than your RAM.

Here's `trades.csv`, the file we'll use throughout the Quick Start.

```csv
price,symbol,quantity
189.25,AAPL,10
422.50,MSFT,5
```

```cpp
#include "csv.hpp"
#include <iostream>

int main() {
    csv::CSVReader reader("trades.csv");
    for (const auto& row : reader) {
        std::cout << row["symbol"].get<>() << " x " << row["quantity"].get<int>() << '\n';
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

### Choosing a read API

- [Iterate over rows](#streaming-large-files-with-iterators) to explore the file or keep a row for later.
- [Visit borrowed rows](#visiting-borrowed-rows) to inspect decoded fields in a callback.
- [Bind local variables](#reading-into-local-variables) to sum a few known columns.
- [Read into a struct](#reading-into-a-struct) to pass related values to another function.
- [Collect a vector](#collecting-records-in-a-vector-or-deque) to keep the records in memory.
- [Edit a DataFrame](#load-edit-and-save-a-csv) or [page through a large file](#file-backed-indexing-and-editing) to change cells and save a copy.

The [CSV tuning guide](https://vincentlaucsb.github.io/csv-parser/csv_tuning.html#reading_apis)
compares read APIs and shows how to try different worker counts on your own data.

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
See [callback controls and error handling](https://vincentlaucsb.github.io/csv-parser/csv_tuning.html#row_callbacks).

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
data members declared directly in `Trade`. Here `price` comes first in the
file and last in `Trade`.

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
    for (const auto& trade : reader.rows<Trade>()) {
        std::cout << trade.symbol << ' ' << trade.quantity << ' '
                  << trade.price << '\n';
    }
}
```

For C++11 and later without reflection,
[map the columns with `csv::record_traits`](https://vincentlaucsb.github.io/csv-parser/customizing_reflection.html#typed_record_reads).
If a header differs from the member name, see
[header-name overrides](https://vincentlaucsb.github.io/csv-parser/customizing_reflection.html#binding_header_names).

Already have a `Trade trade{}`? Use `while (reader.read_row(trade))` to
refill it. For checked reads, including builds without exceptions, use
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

What if you only need to fix two typos in a five-million-row file?

![Load, edit and save five million records. Median round-trip times were 2.17 s and 1.75 s for csv-parser with one and twelve workers, and 8.95 s for rapidcsv.](docs/assets/dataframe-roundtrip.svg)

Both libraries loaded the full document, changed the same two cells by
column name and saved it. We checked every saved byte after timing.
[DataFrame and rapidcsv results](benchmarks/comparisons/dataframe_roundtrip/README.md)

If you only need a few rows in memory, try the
[indexed editor](#file-backed-indexing-and-editing).

#### Load a vector of native records (Fixed schema)

![File to native structs with 12 workers. csv-parser reached 1,024.1 MB/s and Apache Arrow reached 690.5 MB/s.](docs/assets/file-to-native-structs.svg)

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

![Import profile of five million quoted records. With 12 workers csv-parser reached 1,562.9 MB/s and Apache Arrow reached 975.3 MB/s.](docs/assets/import-profile.svg)

[Storage comparison with master](benchmarks/comparisons/analysis/compact/README.md) includes the cost of collecting rows and revisiting one column or every field.

#### Count values in two columns (Selected columns)

Which positions appear most often on California's state payroll?
Each reader builds separate frequency tables for `Entity Name` and
`Position` across 246,497 records.

![California payroll frequencies. With 12 workers csv-parser reached 1,117.6 MB/s and Apache Arrow reached 737.8 MB/s.](docs/assets/payroll-frequency.svg)

The five-million-row quoted file pairs a text column, `state`, with an
unsigned integer, `quantity`. Every reader uses the same C++ maps and
numeric conversion, including rust-csv through FFI.

![State and quantity frequencies. With 12 workers csv-parser reached 809.4 MB/s and Apache Arrow reached 756.5 MB/s.](docs/assets/quoted-frequency.svg)

[Import profiles, frequency tables and verification](benchmarks/comparisons/analysis/README.md)

#### Aggregate vehicle listing IDs (Selected columns)

![Vehicle ID aggregation. With 12 workers csv-parser reached 5.29 GB/s and Apache Arrow reached 3.01 GB/s.](docs/assets/vehicle-id-aggregation.svg)

We only need one column from this 1.45 GB Craigslist export. Each reader
counts the listing IDs and computes their minimum, maximum and sum.
[Vehicle ID measurements](benchmarks/comparisons/vehicle_ids/README.md)

#### Load a small CSV into native structs

csv-parser is fast on small files, too.

The [30-row file](benchmarks/comparisons/small_files/mixed30.csv) and its
1,177-row sibling have the same ten columns, including integers,
floating-point values, booleans, UTC timestamps, dates and strings.

![Median time per file for 30 and 1,177 rows. csv-parser took 30.98 and 208.3 µs, Glaze 30.44 and 281.8 µs, and fast-cpp-csv-parser* 408.4 and 705.9 µs.](docs/assets/small-files.svg)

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

[Step through a CSV record](https://vincentlaucsb.github.io/csv-parser/trace.html)
to see how the reader handles quoted commas and fills a struct. The
[trace guide](tools/trace/README.md) shows how to record a local file.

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

##### Reviewing unused functions locally

With [Cppcheck](https://cppcheck.sourceforge.io/manual.html) on your PATH
and CMake 3.20+ with Ninja or Makefiles, use a separate build directory.
The analysis uses the alternate floating-point backend because Cppcheck
can skip entire source files when it misses the fast_float adapter include.

```sh
cmake -S . -B build/check -G Ninja -DCSV_DEVELOPER=OFF -DCSV_ENABLE_CPPCHECK=ON -DCSV_USE_FAST_FLOAT=OFF
cmake --build build/check --target csv_cppcheck
```

Only the explicit target runs Cppcheck. It analyzes library source files
together so a test-only call cannot hide an unused helper. Treat
`unusedFunction` findings as leads. Public APIs can have downstream callers,
and Cppcheck may miss templates, header-only paths and compiler macros.
Check for preprocessing errors even if the command succeeds.

Repeat in a fresh directory with relevant options such as
`-DCSV_ENABLE_THREADS=OFF` or `-DCSV_ENABLE_EXCEPTIONS=OFF`. Search the
source for callers and macro guards, including the default fast_float path.
Keep any function used in a supported production configuration.

### Bazel Instructions

This library is available on the Bazel Central Registry. To use it:

- Add the desired version from the [Bazel Central Registry](https://registry.bazel.build/modules/csv-parser) to your project's `MODULE.bazel`:
  ```bazel
  bazel_dep(name = "csv-parser", version = "1.2.3")
  ```
- Add `"@csv-parser"` to the `deps = []` section of your `cc_library` or `cc_binary` build rule.
- Include the `csv.hpp` header in your project.

### JavaScript Bindings

[Quail CSV](https://www.npmjs.com/package/quail-csv) brings the C++
parser and writer to browsers and Node.js as precompiled WebAssembly.
Run `npm install quail-csv` and use the same import in Node.js, Vite and Webpack.

```js
import { createCSV } from 'quail-csv';

const csv = await createCSV();
const rows = csv.parse('city,count\nTucson,7', { header: true, dynamicTyping: true });
console.log(rows[0].count); // 7
```

Vite and Webpack bundle the WebAssembly and worker code for you.
Try the [playground](https://vincentlaucsb.github.io/csv-parser/javascript/playground.html),
[open the CSV viewer and editor](https://vincentlaucsb.github.io/csv-parser/web-viewer/)
or see the [JavaScript documentation](https://vincentlaucsb.github.io/csv-parser/javascript/)
for examples and the [v1 API](https://vincentlaucsb.github.io/csv-parser/javascript/api.html).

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
See [header-name overrides](https://vincentlaucsb.github.io/csv-parser/customizing_reflection.html#binding_header_names)
for the C++26 reflected equivalent. Positional bindings skip the inferred header
just as ordinary reads do.
For headerless input, use `CSVFormat::no_header()` to read the first record
as data, or use `CSVFormat::column_names(...)` to also supply names for
named bindings.

Each read stages the selected values before updating the destinations in
binding argument order. A CSV conversion or width error preserves every
destination. See [bound column reads](https://vincentlaucsb.github.io/csv-parser/csv_tuning.html#bound_column_reads)
for explicit-error calls and string-view lifetimes.

#### Reading 128-bit IDs with Boost.Int128

An ID like `18446744073709551617` is one past 2⁶⁴. Round it through a
`double` and you lose the last bit. In C++14 and up, put the
[Boost.Int128 conversion](https://vincentlaucsb.github.io/csv-parser/scalar_conversions.html#boost_int128)
in a shared header, then use it on a field.

```cpp
const csv::CSVField field("18446744073709551617");
boost::int128::int128 id = 0;
csv::CSVConversionError error;
if (!field.try_get(id, error)) {
    std::cerr << csv::csv_conversion_error_message(error) << '\n';
    return 1;
}
```

The [complete example](tests/boost_int128.cpp) specializes the two-argument
`CSVField::try_get` for your application. It also works with
`row["id"].get<boost::int128::int128>()` when exceptions are enabled.
Only your application needs Boost. This customization applies to field
access. `bind_columns()` uses its own conversions.

### Numeric, Boolean, and Timestamp Conversions

Use `get<T>()` when the field must convert and `try_get(out)` when your code
handles empty or malformed values. Integer conversions check the target's
range and reject negative values for unsigned types.

Decimal integers outside the signed 64-bit range are classified as
`CSV_BIGINT`. Numeric conversions report `CSVConversionError::Overflow`
even for `long double`. Both `try_get` and `try_parse_decimal` return
`false` and leave the destination unchanged. Decimals too large or too small
for `double`, such as `1e400` and `3.2e-350`, report the same error. Use
`get_sv()` to read the original digits.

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

Enable `CSV_BUILD_INDEXED_EDITOR` in a source build and link `csv_indexed`
to edit a seekable CSV without retaining every decoded cell. Use
`<csv_document.hpp>` for positional DataFrame access and
`<csv_indexed.hpp>` for the lower-level record index.

```cpp
#include <csv_document.hpp>

csv::Document doc("orders.csv");
auto page = doc.read_rows(0, 500);
if (!page.empty()) doc[0]["status"] = "reviewed";
doc.write("orders-edited.csv");  // Destination must be new
```

Page reads index only as far as requested. `available_rows()` reports
progress. An exact `n_rows()`, column insertion or save may scan to EOF.
Sparse saves copy unchanged source ranges. Column changes apply lazily
to pages and are written as ordinary CSV on save. See the
[indexed editor guide](docs/source/indexed_editor.md) for proxy lifetimes,
format restrictions and error handling.

[Quail CSV](https://vincentlaucsb.github.io/csv-parser/web-viewer/) runs
this index in a browser worker. Give it your biggest CSV and jump to the
last row.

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

## Acknowledgments

Thank you to everyone who has helped make csv-parser better!

- [@Sherifelshryf](https://github.com/Sherifelshryf) fixed overflow reporting for decimals outside the range of `double`. [#417](https://github.com/vincentlaucsb/csv-parser/pull/417)
- [@Zeyphers](https://github.com/Zeyphers) fixed gzip, ZIP and redirected stdin reads in fastpycsv. [#428](https://github.com/vincentlaucsb/csv-parser/pull/428) [Git co-author Claude Opus 5.6](https://github.com/vincentlaucsb/csv-parser/commit/a0e51abbcd512371e5f53a14d00bd6c21dade380) They also fixed fractional digits at high decimal precision in `CSVWriter`. [#383](https://github.com/vincentlaucsb/csv-parser/pull/383) [Git co-author Claude Opus 5.6](https://github.com/vincentlaucsb/csv-parser/commit/c394a7dde1ac676b475a50e65cc67092d7fa0cb4)
- [@ZhenyangZent](https://github.com/ZhenyangZent) made JSON export write boolean fields as booleans. [#419](https://github.com/vincentlaucsb/csv-parser/pull/419)
- [@senarais](https://github.com/senarais) added equivalence tests for ordinary, bound and typed reads, corrected DataFrame iterator categories and preserved buffered rows during writer move assignment. [#425](https://github.com/vincentlaucsb/csv-parser/pull/425) [#413](https://github.com/vincentlaucsb/csv-parser/pull/413) [#382](https://github.com/vincentlaucsb/csv-parser/pull/382)
- [@EZA2405](https://github.com/EZA2405) fixed the lifetime of DataFrame row and column range proxies. [#415](https://github.com/vincentlaucsb/csv-parser/pull/415)
- [@conorbronsdon](https://github.com/conorbronsdon) made header and delimiter detection respect the configured quote character. [#416](https://github.com/vincentlaucsb/csv-parser/pull/416) [Git co-author Claude Opus 5.6](https://github.com/vincentlaucsb/csv-parser/commit/b5710f24f14762938847485c07ef7a509073d304)
- [@RahifMansoor](https://github.com/RahifMansoor) fixed case-insensitive column selection in JSON export. [#418](https://github.com/vincentlaucsb/csv-parser/pull/418)
- [@judelahage](https://github.com/judelahage) fixed dangling string views when converting a DataFrame column to a vector. [#412](https://github.com/vincentlaucsb/csv-parser/pull/412)
- [@priyanshukumawat33374-oss](https://github.com/priyanshukumawat33374-oss) added a checked record header writer and caught positional mappings before they could leave a partial header. [#394](https://github.com/vincentlaucsb/csv-parser/pull/394)
- [@mislam09](https://github.com/mislam09) fixed type inference for columns that mix integers, decimals and empty fields. [#391](https://github.com/vincentlaucsb/csv-parser/pull/391)
- [@algabis](https://github.com/algabis) added a fallback for failed `snprintf` calls when writing numbers. [#386](https://github.com/vincentlaucsb/csv-parser/pull/386) [Git co-author Claude Opus 5.6](https://github.com/vincentlaucsb/csv-parser/commit/207419ee8f72fa69195f482ebbbc46941d55b287)
- [@slcode](https://github.com/slcode) fixed an MSVC build failure when `CSVWriter` met a class template named `Index`. [#390](https://github.com/vincentlaucsb/csv-parser/pull/390)
- [@snoopyzak](https://github.com/snoopyzak) documented which delimiters and quote characters can break numeric fields. [#384](https://github.com/vincentlaucsb/csv-parser/pull/384)
- [@imeerkhurram](https://github.com/imeerkhurram) fixed how `CSVWriter` writes large floating-point values, infinity and NaN. [#375](https://github.com/vincentlaucsb/csv-parser/pull/375)
- [@mikomikotaishi](https://github.com/mikomikotaishi) added C++20 module support and reflection annotations for renaming or skipping fields. [#367](https://github.com/vincentlaucsb/csv-parser/pull/367) [#362](https://github.com/vincentlaucsb/csv-parser/pull/362)
- [@g4lb](https://github.com/g4lb) accelerated short-field copies with a single fixed-size copy. [#368](https://github.com/vincentlaucsb/csv-parser/pull/368)
- [@emincan2000](https://github.com/emincan2000) preserved a lone empty field when writing a record. [#350](https://github.com/vincentlaucsb/csv-parser/pull/350)
- [@al0fdf](https://github.com/al0fdf) reported the build failure that led to support for disabling exceptions. [#342](https://github.com/vincentlaucsb/csv-parser/pull/342) [#296](https://github.com/vincentlaucsb/csv-parser/issues/296)
- [@ac1982](https://github.com/ac1982) added whole-file DataFrame loading and writing with headers and edits. [#341](https://github.com/vincentlaucsb/csv-parser/pull/341)
- [@youdie006](https://github.com/youdie006) fixed serialization of the smallest signed integers and invalid JSON numbers. [#336](https://github.com/vincentlaucsb/csv-parser/pull/336) [#334](https://github.com/vincentlaucsb/csv-parser/pull/334)
- [@fhgffy](https://github.com/fhgffy) preserved sparse edits when selecting DataFrame rows. [#332](https://github.com/vincentlaucsb/csv-parser/pull/332)
- [@toxicbloud](https://github.com/toxicbloud) requested consistent v-prefixed release tags. [#330](https://github.com/vincentlaucsb/csv-parser/pull/330) [#320](https://github.com/vincentlaucsb/csv-parser/issues/320)
- [@Lonely-Dream](https://github.com/Lonely-Dream) added a compile check for floating-point `std::from_chars` support. [#328](https://github.com/vincentlaucsb/csv-parser/pull/328) [#327](https://github.com/vincentlaucsb/csv-parser/issues/327)
- [@Quplet](https://github.com/Quplet) contributed JSON nulls for empty cells and reported invalid leading zeros in numeric output. [#325](https://github.com/vincentlaucsb/csv-parser/pull/325) [#324](https://github.com/vincentlaucsb/csv-parser/pull/324) [#323](https://github.com/vincentlaucsb/csv-parser/issues/323) [#322](https://github.com/vincentlaucsb/csv-parser/issues/322) [Git author Jonathan Hart](https://github.com/vincentlaucsb/csv-parser/commit/6010f468e6752d5e57d63778abb668e0251cbb67)
- [@illusionyy](https://github.com/illusionyy) updated the CMake minimum for MSVC runtime selection. [#318](https://github.com/vincentlaucsb/csv-parser/pull/318)
- [@Grufoony](https://github.com/Grufoony) reported Apple Clang failures that led to macOS coverage and a floating-point fallback fix, and removed a stray semicolon. [#316](https://github.com/vincentlaucsb/csv-parser/pull/316) [#314](https://github.com/vincentlaucsb/csv-parser/pull/314) [#313](https://github.com/vincentlaucsb/csv-parser/issues/313) [#291](https://github.com/vincentlaucsb/csv-parser/pull/291)
- [@gistrec](https://github.com/gistrec) fixed column lookup for string views without a trailing null. [#315](https://github.com/vincentlaucsb/csv-parser/pull/315)
- [@phaedon](https://github.com/phaedon) documented how to use the library with Bazel. [#263](https://github.com/vincentlaucsb/csv-parser/pull/263)
- [@michaeleisel](https://github.com/michaeleisel) requested runtime control over single-threaded parsing. [#312](https://github.com/vincentlaucsb/csv-parser/pull/312) [#301](https://github.com/vincentlaucsb/csv-parser/pull/301) [#276](https://github.com/vincentlaucsb/csv-parser/issues/276)
- [@kburchfiel](https://github.com/kburchfiel) identified a gap in the guide to reading, editing and writing CSV data. [#308](https://github.com/vincentlaucsb/csv-parser/pull/308) [#270](https://github.com/vincentlaucsb/csv-parser/issues/270)
- [@chi-Dev04](https://github.com/chi-Dev04) asked how to preserve blank lines, prompting changes to empty-row handling. [#307](https://github.com/vincentlaucsb/csv-parser/pull/307) [#242](https://github.com/vincentlaucsb/csv-parser/issues/242)
- [@Mindavi](https://github.com/Mindavi) reported that delimiter guessing overrode an explicit header row. [#306](https://github.com/vincentlaucsb/csv-parser/pull/306) [#195](https://github.com/vincentlaucsb/csv-parser/issues/195)
- [@sjoubert](https://github.com/sjoubert) improved blank-row handling, proposed a fix for oversized records and diagnosed an iterator counting error. [#271](https://github.com/vincentlaucsb/csv-parser/pull/271) [#288](https://github.com/vincentlaucsb/csv-parser/pull/288) [#218](https://github.com/vincentlaucsb/csv-parser/issues/218) [d51f9e46](https://github.com/vincentlaucsb/csv-parser/commit/d51f9e467529a55e32789ac61fc8b8fa0d35c14d) [#173](https://github.com/vincentlaucsb/csv-parser/issues/173)
- [@mattday](https://github.com/mattday) requested support for general input streams. [#305](https://github.com/vincentlaucsb/csv-parser/pull/305) [#162](https://github.com/vincentlaucsb/csv-parser/issues/162)
- [@MichaelSteffens](https://github.com/MichaelSteffens) explained why rewinding fails for some streams and narrowed down corruption at chunk boundaries. [#305](https://github.com/vincentlaucsb/csv-parser/pull/305) [#162](https://github.com/vincentlaucsb/csv-parser/issues/162#issuecomment-1023022813) [#180](https://github.com/vincentlaucsb/csv-parser/issues/180#issuecomment-1025739843)
- [@mnorfolk03](https://github.com/mnorfolk03) requested parsing string views without copying them into a string stream. [#303](https://github.com/vincentlaucsb/csv-parser/pull/303) [#250](https://github.com/vincentlaucsb/csv-parser/issues/250)
- [@hsdk123](https://github.com/hsdk123) reported Emscripten build failures and missing include paths for CMake consumers. [#301](https://github.com/vincentlaucsb/csv-parser/pull/301) [#138](https://github.com/vincentlaucsb/csv-parser/issues/138) [#220](https://github.com/vincentlaucsb/csv-parser/pull/220) [#133](https://github.com/vincentlaucsb/csv-parser/issues/133)
- [@addy90](https://github.com/addy90) proposed fixes for noncopyable input streams and MSVC language detection. [#300](https://github.com/vincentlaucsb/csv-parser/pull/300) [#295](https://github.com/vincentlaucsb/csv-parser/issues/295) [#288](https://github.com/vincentlaucsb/csv-parser/pull/288) [#259](https://github.com/vincentlaucsb/csv-parser/issues/259)
- [@alastairUK](https://github.com/alastairUK) documented 32-bit MSVC conversion warnings. [#300](https://github.com/vincentlaucsb/csv-parser/pull/300) [#136](https://github.com/vincentlaucsb/csv-parser/issues/136)
- [@YamingPei](https://github.com/YamingPei) fixed a race between queue shutdown and worker notifications. [#298](https://github.com/vincentlaucsb/csv-parser/pull/298)
- [@jharwell](https://github.com/jharwell) reproduced crashes that exposed lifetime bugs in large-file parsing. [#294](https://github.com/vincentlaucsb/csv-parser/pull/294) [#293](https://github.com/vincentlaucsb/csv-parser/issues/293) [#286](https://github.com/vincentlaucsb/csv-parser/pull/286) [#278](https://github.com/vincentlaucsb/csv-parser/issues/278)
- [@Plukers](https://github.com/Plukers) reported an extra stream row after a final newline, prompting an EOF regression test. [#294](https://github.com/vincentlaucsb/csv-parser/pull/294) [#149](https://github.com/vincentlaucsb/csv-parser/issues/149)
- [@digimap2000](https://github.com/digimap2000) explicitly deleted an unusable reader move assignment operator. [#292](https://github.com/vincentlaucsb/csv-parser/pull/292)
- [@jerome2024](https://github.com/jerome2024) documented a GCC warning in a report closed after stricter CI checks were added. [#291](https://github.com/vincentlaucsb/csv-parser/pull/291) [#233](https://github.com/vincentlaucsb/csv-parser/issues/233)
- [@g199209](https://github.com/g199209) diagnosed a read past EOF for files whose size exactly matched a multiple of the chunk size. [#290](https://github.com/vincentlaucsb/csv-parser/pull/290) [#267](https://github.com/vincentlaucsb/csv-parser/issues/267)
- [@kfiring](https://github.com/kfiring) corrected the stream type used when constructing a writer from a filename. [#251](https://github.com/vincentlaucsb/csv-parser/pull/251)
- [@RUSLoker](https://github.com/RUSLoker) updated the minimum CMake version for newer toolchains. [#284](https://github.com/vincentlaucsb/csv-parser/pull/284)
- [@distractor](https://github.com/distractor) reported unwanted coverage linkage in Linux debug builds. [#287](https://github.com/vincentlaucsb/csv-parser/pull/287) [#279](https://github.com/vincentlaucsb/csv-parser/issues/279)
- [@oschonrock](https://github.com/oschonrock) reported coverage linkage, initialization and move warnings, ignored reader settings and incorrect decimal output. [#287](https://github.com/vincentlaucsb/csv-parser/pull/287) [#184](https://github.com/vincentlaucsb/csv-parser/issues/184) [#161](https://github.com/vincentlaucsb/csv-parser/pull/161) [#145](https://github.com/vincentlaucsb/csv-parser/issues/145) [65dae066](https://github.com/vincentlaucsb/csv-parser/commit/65dae066d0a2375e1b1d01eb0f8a57f1135bbca7) [#142](https://github.com/vincentlaucsb/csv-parser/issues/142) [#137](https://github.com/vincentlaucsb/csv-parser/pull/137) [#143](https://github.com/vincentlaucsb/csv-parser/issues/143) [#78](https://github.com/vincentlaucsb/csv-parser/pull/78) [#65](https://github.com/vincentlaucsb/csv-parser/issues/65)
- [@willson556](https://github.com/willson556) proposed limiting coverage flags to development builds. [#287](https://github.com/vincentlaucsb/csv-parser/pull/287) [#277](https://github.com/vincentlaucsb/csv-parser/pull/277)
- [@belzebuu](https://github.com/belzebuu) reported failures with empty files and headerless input during delimiter detection. [#286](https://github.com/vincentlaucsb/csv-parser/pull/286) [#285](https://github.com/vincentlaucsb/csv-parser/issues/285) [#126](https://github.com/vincentlaucsb/csv-parser/pull/126) [#116](https://github.com/vincentlaucsb/csv-parser/issues/116)
- [@fs273](https://github.com/fs273) reported a read failure that terminated the process instead of propagating the error. [#286](https://github.com/vincentlaucsb/csv-parser/pull/286) [#252](https://github.com/vincentlaucsb/csv-parser/issues/252)
- [@MortenMacFly](https://github.com/MortenMacFly) provided a failing wide-header example for delimiter detection. [#286](https://github.com/vincentlaucsb/csv-parser/pull/286) [#283](https://github.com/vincentlaucsb/csv-parser/issues/283)
- [@CrustyAuklet](https://github.com/CrustyAuklet) reported a stream chunk-boundary error and an earlier crash on files with comment lines. [#282](https://github.com/vincentlaucsb/csv-parser/pull/282) [#180](https://github.com/vincentlaucsb/csv-parser/issues/180) [#20](https://github.com/vincentlaucsb/csv-parser/pull/20) [#13](https://github.com/vincentlaucsb/csv-parser/issues/13)
- [@jimbeveridge](https://github.com/jimbeveridge) isolated the chunk-boundary failure to stream reads on Visual Studio. [#282](https://github.com/vincentlaucsb/csv-parser/pull/282) [#180](https://github.com/vincentlaucsb/csv-parser/issues/180#issuecomment-1001301798)
- [@kiyoshi0205](https://github.com/kiyoshi0205) supplied a failing input that exposed an uncaught worker error. [#282](https://github.com/vincentlaucsb/csv-parser/pull/282) [#264](https://github.com/vincentlaucsb/csv-parser/issues/264)
- [@lamorlette-cintoo](https://github.com/lamorlette-cintoo) reproduced the stream failure on inputs larger than the default chunk size. [#282](https://github.com/vincentlaucsb/csv-parser/pull/282) [#202](https://github.com/vincentlaucsb/csv-parser/issues/202) [#180](https://github.com/vincentlaucsb/csv-parser/issues/180)
- [@xing-cg](https://github.com/xing-cg) fixed stream corruption across chunks and propagated memory-mapping errors from worker threads. [#282](https://github.com/vincentlaucsb/csv-parser/pull/282) [#281](https://github.com/vincentlaucsb/csv-parser/issues/281) [#280](https://github.com/vincentlaucsb/csv-parser/issues/280)
- [@jungjin09](https://github.com/jungjin09) provided a header corruption example for unsigned-character platforms. [#260](https://github.com/vincentlaucsb/csv-parser/pull/260) [#222](https://github.com/vincentlaucsb/csv-parser/issues/222)
- [@txemaotero](https://github.com/txemaotero) fixed lookup-table bounds on platforms where `char` is unsigned. [#260](https://github.com/vincentlaucsb/csv-parser/pull/260)
- [@arashbm](https://github.com/arashbm) made `CSVReader` a C++20 input range and added range tests and CI coverage. [#275](https://github.com/vincentlaucsb/csv-parser/pull/275)
- [@pratzl](https://github.com/pratzl) identified why the reader failed the C++20 input range requirements. [#275](https://github.com/vincentlaucsb/csv-parser/pull/275) [#191](https://github.com/vincentlaucsb/csv-parser/issues/191)
- [@Markuu-s](https://github.com/Markuu-s) fixed delimiter detection for stream input. [#274](https://github.com/vincentlaucsb/csv-parser/pull/274) [#273](https://github.com/vincentlaucsb/csv-parser/issues/273)
- [@sangoblin](https://github.com/sangoblin) supplied a file that reproduced incorrect numeric reads during stream delimiter detection. [#274](https://github.com/vincentlaucsb/csv-parser/pull/274) [#272](https://github.com/vincentlaucsb/csv-parser/issues/272)
- [@hirohira9119](https://github.com/hirohira9119) reset stream parser state between reads, supported string views without a trailing null and investigated unsigned-character indexing. [#245](https://github.com/vincentlaucsb/csv-parser/pull/245) [#248](https://github.com/vincentlaucsb/csv-parser/pull/248) [#247](https://github.com/vincentlaucsb/csv-parser/pull/247)
- [@UltimateEvil](https://github.com/UltimateEvil) demonstrated that parsing a substring could read beyond the view. [#248](https://github.com/vincentlaucsb/csv-parser/pull/248) [#232](https://github.com/vincentlaucsb/csv-parser/issues/232)
- [@aluaces](https://github.com/aluaces) corrected the array size in an example. [#246](https://github.com/vincentlaucsb/csv-parser/pull/246)
- [@cailtin](https://github.com/cailtin) reported a GCC 10 compilation failure. [#239](https://github.com/vincentlaucsb/csv-parser/pull/239) [#194](https://github.com/vincentlaucsb/csv-parser/issues/194)
- [@cxwx](https://github.com/cxwx) reported unavailable floating-point `from_chars` overloads in the macOS benchmark build. [#239](https://github.com/vincentlaucsb/csv-parser/pull/239) [#257](https://github.com/vincentlaucsb/csv-parser/issues/257)
- [@Montage-eloise](https://github.com/Montage-eloise) submitted the GCC 10 compilation fix. [#239](https://github.com/vincentlaucsb/csv-parser/pull/239) [Git co-author tianxing](https://github.com/vincentlaucsb/csv-parser/commit/02750927897dbc7e2ebd1a8e35e349a202f8e381)
- [@vulder](https://github.com/vulder) removed deprecated whitespace in the `_sv` literal declaration. [#258](https://github.com/vincentlaucsb/csv-parser/pull/258)
- [@ssg-aero](https://github.com/ssg-aero) replaced the `NAN` macro with a typed quiet NaN for column statistics. [#265](https://github.com/vincentlaucsb/csv-parser/pull/265)
- [@OliverWangData](https://github.com/OliverWangData) corrected the preprocessor checks that detect the C++ standard. [#268](https://github.com/vincentlaucsb/csv-parser/pull/268)
- [@JonasKellerer](https://github.com/JonasKellerer) provided the AddressSanitizer report that exposed a use-after-free on large files. [#237](https://github.com/vincentlaucsb/csv-parser/pull/237) [#217](https://github.com/vincentlaucsb/csv-parser/issues/217)
- [@ludovicdelfau](https://github.com/ludovicdelfau) fixed Windows header casing for cross-compilers and diagnosed a field-storage use-after-free. [#237](https://github.com/vincentlaucsb/csv-parser/pull/237) [#235](https://github.com/vincentlaucsb/csv-parser/pull/235#issuecomment-2165690067)
- [@rajgoel](https://github.com/rajgoel) removed a format copy in delimiter scoring that triggered a GCC warning. [#236](https://github.com/vincentlaucsb/csv-parser/pull/236) [#234](https://github.com/vincentlaucsb/csv-parser/issues/234)
- [@nbarrios1337](https://github.com/nbarrios1337) identified a case-sensitive Windows header path that broke MinGW cross-compilation. [#235](https://github.com/vincentlaucsb/csv-parser/pull/235) [#204](https://github.com/vincentlaucsb/csv-parser/issues/204)
- [@wilfz](https://github.com/wilfz) added decimal parsing with a configurable decimal separator. [#226](https://github.com/vincentlaucsb/csv-parser/pull/226)
- [@msrd0](https://github.com/msrd0) reproduced parsing failures with mixed carriage returns and line feeds. [0abcfad5](https://github.com/vincentlaucsb/csv-parser/commit/0abcfad5df69e3ab216168cc9503ba753c6bf051) [#223](https://github.com/vincentlaucsb/csv-parser/issues/223)
- [@PabloElSegundo](https://github.com/PabloElSegundo) diagnosed lost signs when writing negative fractions between zero and minus one. [25a4f7a3](https://github.com/vincentlaucsb/csv-parser/commit/25a4f7a30ff7fb57bea92c214ebac34e16dc82a5) [#230](https://github.com/vincentlaucsb/csv-parser/issues/230)
- [@Starfa](https://github.com/Starfa) reported a dropped final record ending in an empty field. [44ba3e77](https://github.com/vincentlaucsb/csv-parser/commit/44ba3e77a04f304a78c0239baedc4b20e4df5f8f) [#151](https://github.com/vincentlaucsb/csv-parser/issues/151)
- [@goranobradovic1](https://github.com/goranobradovic1) reported that a leading plus sign prevented numeric recognition. [11378ab7](https://github.com/vincentlaucsb/csv-parser/commit/11378ab7930b0acaee92ca32f618ce33e05dad89) [#213](https://github.com/vincentlaucsb/csv-parser/issues/213)
- [@melton1968](https://github.com/melton1968) supplied a regression case combining embedded newlines with an empty last column. [11378ab7](https://github.com/vincentlaucsb/csv-parser/commit/11378ab7930b0acaee92ca32f618ce33e05dad89) [#221](https://github.com/vincentlaucsb/csv-parser/issues/221)
- [@rtolsma](https://github.com/rtolsma) found a declared iterator decrement operator that lacked an implementation. [11378ab7](https://github.com/vincentlaucsb/csv-parser/commit/11378ab7930b0acaee92ca32f618ce33e05dad89) [#192](https://github.com/vincentlaucsb/csv-parser/issues/192)
- [@BaptisteLemarcis](https://github.com/BaptisteLemarcis) made building the command-line programs optional in CMake. [#148](https://github.com/vincentlaucsb/csv-parser/pull/148) [Git co-author Baptiste Lemarcis](https://github.com/vincentlaucsb/csv-parser/commit/35f1849ea18dd31ccaaa344e4c5a21eb6445cf0f)
- [@chrishappy](https://github.com/chrishappy) reported a crash in statistics on empty input that led to a regression test. [#228](https://github.com/vincentlaucsb/csv-parser/pull/228) [#208](https://github.com/vincentlaucsb/csv-parser/issues/208)
- [@macdew](https://github.com/macdew) identified narrowing conversions in hexadecimal parsing on MSVC. [#227](https://github.com/vincentlaucsb/csv-parser/pull/227) [#136](https://github.com/vincentlaucsb/csv-parser/issues/136#issuecomment-893304201)
- [@roussec](https://github.com/roussec) identified compiler warnings in hexadecimal parsing. [#227](https://github.com/vincentlaucsb/csv-parser/pull/227) [#200](https://github.com/vincentlaucsb/csv-parser/issues/200)
- [@aayush749](https://github.com/aayush749) reported a broken documentation link in the README. [ed5a1f60](https://github.com/vincentlaucsb/csv-parser/commit/ed5a1f60a75c0d6f44a990fdea5ff00903984a3a) [#210](https://github.com/vincentlaucsb/csv-parser/issues/210)
- [@agribov](https://github.com/agribov) identified the second broken documentation URL in the README. [ed5a1f60](https://github.com/vincentlaucsb/csv-parser/commit/ed5a1f60a75c0d6f44a990fdea5ff00903984a3a) [#210](https://github.com/vincentlaucsb/csv-parser/issues/210#issuecomment-1789316375)
- [@adisidev](https://github.com/adisidev) reported missing include directories when using the library as a CMake subproject. [#220](https://github.com/vincentlaucsb/csv-parser/pull/220) [#135](https://github.com/vincentlaucsb/csv-parser/issues/135)
- [@gdmsl](https://github.com/gdmsl) demonstrated how to expose the library's headers through its CMake target. [#220](https://github.com/vincentlaucsb/csv-parser/pull/220) [#135](https://github.com/vincentlaucsb/csv-parser/issues/135#issuecomment-942353506)
- [@grosscol](https://github.com/grosscol) exported the header directory through the CMake target. [#220](https://github.com/vincentlaucsb/csv-parser/pull/220)
- [@robertcampion](https://github.com/robertcampion) traced the CMake integration failure to include paths that did not propagate to dependents. [#220](https://github.com/vincentlaucsb/csv-parser/pull/220) [#135](https://github.com/vincentlaucsb/csv-parser/issues/135#issuecomment-782428480)
- [@ClancyWalters](https://github.com/ClancyWalters) spotted an error in a README example. [227b0051](https://github.com/vincentlaucsb/csv-parser/commit/227b00518343eb76ff657d95fd08cfab1f9baa02) [#225](https://github.com/vincentlaucsb/csv-parser/issues/225)
- [@ahoarau](https://github.com/ahoarau) provided a failing writer test and proposed a correction for digit counting. [fdcafe30](https://github.com/vincentlaucsb/csv-parser/commit/fdcafe3038944527d18be593306fa9d8c17e4f10) [#216](https://github.com/vincentlaucsb/csv-parser/pull/216)
- [@jleugeri](https://github.com/jleugeri) reproduced incorrect floating-point output near powers of ten. [fdcafe30](https://github.com/vincentlaucsb/csv-parser/commit/fdcafe3038944527d18be593306fa9d8c17e4f10) [#188](https://github.com/vincentlaucsb/csv-parser/issues/188)
- [@DoozyX](https://github.com/DoozyX) fixed numeric classification of text containing a dash and updated the test framework. [#206](https://github.com/vincentlaucsb/csv-parser/pull/206) [#207](https://github.com/vincentlaucsb/csv-parser/pull/207) [#205](https://github.com/vincentlaucsb/csv-parser/issues/205)
- [@jamiecook](https://github.com/jamiecook) resolved two MSVC warnings. [#215](https://github.com/vincentlaucsb/csv-parser/pull/215)
- [@7s9n](https://github.com/7s9n) contributed the original Python bindings. [#183](https://github.com/vincentlaucsb/csv-parser/pull/183)
- [@berthubert](https://github.com/berthubert) reported a floating-point serialization error in the writer. [#179](https://github.com/vincentlaucsb/csv-parser/pull/179) [#146](https://github.com/vincentlaucsb/csv-parser/issues/146)
- [@ganler](https://github.com/ganler) requested hexadecimal field parsing. [#179](https://github.com/vincentlaucsb/csv-parser/pull/179) [#169](https://github.com/vincentlaucsb/csv-parser/issues/169)
- [@max-509](https://github.com/max-509) reported a compiler compatibility problem with parser static assertions. [#179](https://github.com/vincentlaucsb/csv-parser/pull/179) [#163](https://github.com/vincentlaucsb/csv-parser/issues/163)
- [@viniciusjl](https://github.com/viniciusjl) documented a single-header compilation failure. [#179](https://github.com/vincentlaucsb/csv-parser/pull/179) [#75](https://github.com/vincentlaucsb/csv-parser/issues/75)
- [@xgdgsc](https://github.com/xgdgsc) corrected C++ standard selection in CI and added Clang builds. [#178](https://github.com/vincentlaucsb/csv-parser/pull/178) [#175](https://github.com/vincentlaucsb/csv-parser/pull/175) [Git co-author sgao](https://github.com/vincentlaucsb/csv-parser/commit/f7db370c258cb51c4a238fdc2e3752f647d4a9aa)
- [@grunk](https://github.com/grunk) reproduced C++11 compatibility failures in the 2.x releases. [#177](https://github.com/vincentlaucsb/csv-parser/pull/177) [#141](https://github.com/vincentlaucsb/csv-parser/issues/141)
- [@Holt59](https://github.com/Holt59) demonstrated incorrect output for large floating-point values. [#177](https://github.com/vincentlaucsb/csv-parser/pull/177) [#170](https://github.com/vincentlaucsb/csv-parser/issues/170)
- [@lunar-seal](https://github.com/lunar-seal) reported that minimal quoting missed fields containing line breaks. [#177](https://github.com/vincentlaucsb/csv-parser/pull/177) [#171](https://github.com/vincentlaucsb/csv-parser/issues/171)
- [@artpaul](https://github.com/artpaul) fixed reader move construction and Clang warnings. [#161](https://github.com/vincentlaucsb/csv-parser/pull/161) [#160](https://github.com/vincentlaucsb/csv-parser/pull/160)
- [@alandefreitas](https://github.com/alandefreitas) explained why the reader's defaulted move operations were ill-formed. [#160](https://github.com/vincentlaucsb/csv-parser/pull/160) [#153](https://github.com/vincentlaucsb/csv-parser/issues/153)
- [@rpadrela](https://github.com/rpadrela) fixed decoding of escaped quotes at either end of a field. [#158](https://github.com/vincentlaucsb/csv-parser/pull/158)
- [@TobyEalden](https://github.com/TobyEalden) fixed statistics that stopped after the first 5,000 rows. [#156](https://github.com/vincentlaucsb/csv-parser/pull/156) [#155](https://github.com/vincentlaucsb/csv-parser/issues/155)
- [@stlsoft](https://github.com/stlsoft) guarded the Windows lean-header macro when the build already defines it. [#154](https://github.com/vincentlaucsb/csv-parser/pull/154)
- [@LukasKerk](https://github.com/LukasKerk) added buffered writers that can skip flushing after each row. [#147](https://github.com/vincentlaucsb/csv-parser/pull/147) [Git co-author Lukas Kerkemeier](https://github.com/vincentlaucsb/csv-parser/commit/e4dd256b3a0dc76235084fce54e463bb7a98848f)
- [@genshen](https://github.com/genshen) removed a broken SQLite submodule. [#134](https://github.com/vincentlaucsb/csv-parser/pull/134)
- [@bigerl](https://github.com/bigerl) initialized the reader with the supplied file format. [#137](https://github.com/vincentlaucsb/csv-parser/pull/137)
- [@JoshuaKast](https://github.com/JoshuaKast) demonstrated that a reader ignored the requested headerless format. [#137](https://github.com/vincentlaucsb/csv-parser/pull/137) [#132](https://github.com/vincentlaucsb/csv-parser/issues/132)
- [@Magiczne](https://github.com/Magiczne) reported a compilation failure involving `back_inserter`. [#130](https://github.com/vincentlaucsb/csv-parser/pull/130) [#129](https://github.com/vincentlaucsb/csv-parser/issues/129)
- [@marcobusemann](https://github.com/marcobusemann) requested a way to parse a single record of unknown width without a header. [#130](https://github.com/vincentlaucsb/csv-parser/pull/130) [#102](https://github.com/vincentlaucsb/csv-parser/issues/102)
- [@Dkapps](https://github.com/Dkapps) reported that the README link to the online documentation was unavailable. [#127](https://github.com/vincentlaucsb/csv-parser/pull/127) [#111](https://github.com/vincentlaucsb/csv-parser/issues/111)
- [@fakuivan](https://github.com/fakuivan) requested support for writing rows from `std::array`. [#127](https://github.com/vincentlaucsb/csv-parser/pull/127) [#118](https://github.com/vincentlaucsb/csv-parser/issues/118)
- [@alongL](https://github.com/alongL) found an invalid iterator on header-only files. [#126](https://github.com/vincentlaucsb/csv-parser/pull/126) [#121](https://github.com/vincentlaucsb/csv-parser/issues/121)
- [@f3rm4rf3r](https://github.com/f3rm4rf3r) restored compatibility with older CMake versions and provided a regression case for single-column files. [#126](https://github.com/vincentlaucsb/csv-parser/pull/126) [#105](https://github.com/vincentlaucsb/csv-parser/issues/105) [#104](https://github.com/vincentlaucsb/csv-parser/pull/104) [Git co-author Fernando Martin](https://github.com/vincentlaucsb/csv-parser/commit/8df0cba98045e08216aabe3e9241c2074aeca581)
- [@foolnotion](https://github.com/foolnotion) reported a single-header compilation error and incorrect parsing of fractional numbers. [#113](https://github.com/vincentlaucsb/csv-parser/pull/113) [#112](https://github.com/vincentlaucsb/csv-parser/issues/112) [#16](https://github.com/vincentlaucsb/csv-parser/pull/16) [#15](https://github.com/vincentlaucsb/csv-parser/issues/15)
- [@nhanders](https://github.com/nhanders) corrected remaining math calls in the single-header build. [#113](https://github.com/vincentlaucsb/csv-parser/pull/113)
- [@scottfurry](https://github.com/scottfurry) flagged a broken documentation link and a certificate problem. [b7bb4720](https://github.com/vincentlaucsb/csv-parser/commit/b7bb4720783c86b436ced3d765e96ad98f702002) [#120](https://github.com/vincentlaucsb/csv-parser/issues/120)
- [@yosefl20](https://github.com/yosefl20) fixed compilation when `isnan` was unavailable in the global namespace. [#110](https://github.com/vincentlaucsb/csv-parser/pull/110) [Git author Yosef Lin](https://github.com/vincentlaucsb/csv-parser/commit/009cda5e7c6154a171b64fb3d7b51881595f9f07)
- [@peza8](https://github.com/peza8) switched math includes to `<cmath>` for GCC 9 compatibility. [#108](https://github.com/vincentlaucsb/csv-parser/pull/108) [Git co-author Josh Perry](https://github.com/vincentlaucsb/csv-parser/commit/140a1bc6b0b734dbc40dd4a62de68246327afcbd)
- [@RyanMarcus](https://github.com/RyanMarcus) guarded MSVC region pragmas on other compilers. [#107](https://github.com/vincentlaucsb/csv-parser/pull/107)
- [@onurtemizkan](https://github.com/onurtemizkan) avoided a collision with the system `PAGE_SIZE` macro. [#101](https://github.com/vincentlaucsb/csv-parser/pull/101)
- [@MarcelRoelofs](https://github.com/MarcelRoelofs) identified the missing inline marker that caused multiple definitions across translation units. [d94e9010](https://github.com/vincentlaucsb/csv-parser/commit/d94e90101d80603e69b68fc083f0e8d6589628e1) [#99](https://github.com/vincentlaucsb/csv-parser/issues/99)
- [@andvalb](https://github.com/andvalb) reproduced build failures when Windows headers preceded the parser. [#98](https://github.com/vincentlaucsb/csv-parser/pull/98) [#82](https://github.com/vincentlaucsb/csv-parser/issues/82)
- [@bangusi](https://github.com/bangusi) supplied a large-file crash case, identified a Windows macro conflict and requested an option to disable quoting. [#98](https://github.com/vincentlaucsb/csv-parser/pull/98) [#96](https://github.com/vincentlaucsb/csv-parser/issues/96) [#90](https://github.com/vincentlaucsb/csv-parser/issues/90) [#83](https://github.com/vincentlaucsb/csv-parser/issues/83)
- [@OzanCansel](https://github.com/OzanCansel) supplied the long-record example used to test a parsing fix. [#95](https://github.com/vincentlaucsb/csv-parser/pull/95) [#92](https://github.com/vincentlaucsb/csv-parser/issues/92)
- [@omezrich](https://github.com/omezrich) contributed a failing test for trimming whitespace-only fields. [#94](https://github.com/vincentlaucsb/csv-parser/pull/94) [#85](https://github.com/vincentlaucsb/csv-parser/issues/85)
- [@kimwalisch](https://github.com/kimwalisch) removed a stray semicolon that triggered a pedantic warning. [#93](https://github.com/vincentlaucsb/csv-parser/pull/93)
- [@toge](https://github.com/toge) requested read access to fields through const references. [#88](https://github.com/vincentlaucsb/csv-parser/pull/88) [#86](https://github.com/vincentlaucsb/csv-parser/issues/86)
- [@LinuxDevon](https://github.com/LinuxDevon) narrowed the missing `<charconv>` build failure to older GCC toolchains. [#87](https://github.com/vincentlaucsb/csv-parser/pull/87) [#74](https://github.com/vincentlaucsb/csv-parser/issues/74#issuecomment-608967598)
- [@madGambol](https://github.com/madGambol) reported that the build assumed `<charconv>` was available. [#87](https://github.com/vincentlaucsb/csv-parser/pull/87) [#74](https://github.com/vincentlaucsb/csv-parser/issues/74)
- [@rpavlik](https://github.com/rpavlik) made single-header generation reproducible, linked its test with threads and isolated nonmovable synchronization state. [#79](https://github.com/vincentlaucsb/csv-parser/pull/79) [#78](https://github.com/vincentlaucsb/csv-parser/pull/78) [#77](https://github.com/vincentlaucsb/csv-parser/pull/77)
- [@edgimar](https://github.com/edgimar) reported truncated unsigned ranges and incorrect header detection after leading comments. [#76](https://github.com/vincentlaucsb/csv-parser/pull/76) [#73](https://github.com/vincentlaucsb/csv-parser/issues/73) [#69](https://github.com/vincentlaucsb/csv-parser/pull/69) [#67](https://github.com/vincentlaucsb/csv-parser/issues/67)
- [@jgbradley1](https://github.com/jgbradley1) adjusted test builds for C++11 and systems without Python. [#60](https://github.com/vincentlaucsb/csv-parser/pull/60) [#58](https://github.com/vincentlaucsb/csv-parser/issues/58) [Git author Josh Bradley](https://github.com/vincentlaucsb/csv-parser/commit/1a1c6d497697756ede6768d95bd9a2615a001568)
- [@zingdle](https://github.com/zingdle) demonstrated a crash when converting an empty row to JSON. [#70](https://github.com/vincentlaucsb/csv-parser/pull/70) [#68](https://github.com/vincentlaucsb/csv-parser/issues/68)
- [@codewithrajranjan](https://github.com/codewithrajranjan) corrected the documented method name for setting column names. [6c3859f5](https://github.com/vincentlaucsb/csv-parser/commit/6c3859f5cb0c378413944ac78e48a3023f4a543a) [#59](https://github.com/vincentlaucsb/csv-parser/issues/59)
- [@arwer13](https://github.com/arwer13) reported incorrect values when records began with empty fields. [#57](https://github.com/vincentlaucsb/csv-parser/pull/57) [#56](https://github.com/vincentlaucsb/csv-parser/issues/56)
- [@tamaskenez](https://github.com/tamaskenez) fixed Clang diagnostics and CMake handling of threads, compiler flags, Python and Doxygen. [#55](https://github.com/vincentlaucsb/csv-parser/pull/55) [#54](https://github.com/vincentlaucsb/csv-parser/pull/54) [#52](https://github.com/vincentlaucsb/csv-parser/pull/52) [#50](https://github.com/vincentlaucsb/csv-parser/pull/50) [#49](https://github.com/vincentlaucsb/csv-parser/pull/49)
- [@elfring](https://github.com/elfring) identified thread configuration problems and unsafe manual memory management. [#52](https://github.com/vincentlaucsb/csv-parser/pull/52) [#6](https://github.com/vincentlaucsb/csv-parser/issues/6) [#9](https://github.com/vincentlaucsb/csv-parser/pull/9) [#7](https://github.com/vincentlaucsb/csv-parser/issues/7) [#8](https://github.com/vincentlaucsb/csv-parser/issues/8)
- [@amlatyrngom](https://github.com/amlatyrngom) reported that delimiter guessing overwrote user-supplied column names. [#46](https://github.com/vincentlaucsb/csv-parser/pull/46) [#44](https://github.com/vincentlaucsb/csv-parser/issues/44)
- [@promgamer](https://github.com/promgamer) moved includes outside internal namespaces to prevent symbol conflicts. [#45](https://github.com/vincentlaucsb/csv-parser/pull/45)
- [@7starsea](https://github.com/7starsea) requested C++11 support and explored alternatives to C++17 string views. [#19](https://github.com/vincentlaucsb/csv-parser/pull/19) [#14](https://github.com/vincentlaucsb/csv-parser/issues/14)
- [@Kvaz1r](https://github.com/Kvaz1r) recommended the string-view library adopted for C++11 compatibility. [#19](https://github.com/vincentlaucsb/csv-parser/pull/19) [#14](https://github.com/vincentlaucsb/csv-parser/issues/14#issuecomment-475945434)
- [@gexclaude](https://github.com/gexclaude) corrected a README code example. [#12](https://github.com/vincentlaucsb/csv-parser/pull/12)
- [@nlohmann](https://github.com/nlohmann) added syntax highlighting to the README examples. [#5](https://github.com/vincentlaucsb/csv-parser/pull/5)
- [@bryceschober](https://github.com/bryceschober) fixed GCC 4.8 build failures and warnings. [#4](https://github.com/vincentlaucsb/csv-parser/pull/4) [#3](https://github.com/vincentlaucsb/csv-parser/issues/3) [Git author Bryce Schober](https://github.com/vincentlaucsb/csv-parser/commit/069f9a459db1b8c8e3ddced084c2fba92c508cbc)
