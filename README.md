# Vince's CSV Parser
[![CMake on Windows](https://github.com/vincentlaucsb/csv-parser/actions/workflows/cmake-multi-platform.yml/badge.svg)](https://github.com/vincentlaucsb/csv-parser/actions/workflows/cmake-multi-platform.yml) [![Memory and Thread Sanitizers](https://github.com/vincentlaucsb/csv-parser/actions/workflows/sanitizers.yml/badge.svg)](https://github.com/vincentlaucsb/csv-parser/actions/workflows/sanitizers.yml) [![codecov](https://codecov.io/gh/vincentlaucsb/csv-parser/graph/badge.svg?token=8gJtCOfP3d)](https://codecov.io/gh/vincentlaucsb/csv-parser)

- [Vince's CSV Parser](#vinces-csv-parser)
  - [Quick Start](#quick-start)
  - [Motivation](#motivation)
    - [Performance and Memory Requirements](#performance-and-memory-requirements)
      - [Show me the numbers](#show-me-the-numbers)
      - [Compared to other libraries](#compared-to-other-libraries)
    - [Fully RFC 4180-Compliant (and Beyond) Parser](#fully-rfc-4180-compliant-and-beyond-parser)
    - [Bug Reports](#bug-reports)
  - [Documentation](#documentation)
  - [Sponsors](#sponsors)
  - [Integration](#integration)
    - [Threading Modes](#threading-modes)
      - [Chunk Size and Thread Count Tuning](#chunk-size-and-thread-count-tuning)
    - [Emscripten / WebAssembly](#emscripten--webassembly)
    - [Single Header](#single-header)
    - [CMake Instructions](#cmake-instructions)
      - [Avoid cloning with FetchContent](#avoid-cloning-with-fetchcontent)
    - [Bazel Instructions](#bazel-instructions)
    - [Python Bindings](#python-bindings)
  - [Features \& Examples](#features--examples)
    - [Reading an Arbitrarily Large File](#reading-an-arbitrarily-large-file)
      - [Idiomatic C++ Iterators](#idiomatic-c-iterators)
      - [While Loop](#while-loop)
    - [Memory-Mapped I/O and Streams](#memory-mapped-io-and-streams)
    - [Indexing by Column Names](#indexing-by-column-names)
    - [Reading Into Typed Fields](#reading-into-typed-fields)
    - [Numeric, Boolean, and Timestamp Conversions](#numeric-boolean-and-timestamp-conversions)
    - [Converting to JSON](#converting-to-json)
    - [Specifying the CSV Format](#specifying-the-csv-format)
      - [Trimming Whitespace](#trimming-whitespace)
      - [Handling Variable Numbers of Columns and Empty Rows](#handling-variable-numbers-of-columns-and-empty-rows)
      - [Setting Column Names](#setting-column-names)
    - [Parsing an In-Memory String](#parsing-an-in-memory-string)
    - [DataFrames for Random Access and Editing](#dataframes-for-random-access-and-editing)
    - [File-backed indexing and editing](#file-backed-indexing-and-editing)
    - [High Performance Extract-Transform-Load with the DataFrame](#high-performance-extract-transform-load-with-the-dataframe)
      - [`chunk_parallel_apply()`](#chunk_parallel_apply)
      - [Building a batch-scoped `DataFrame` yourself](#building-a-batch-scoped-dataframe-yourself)
      - [Writing Back to CSV](#writing-back-to-csv)
    - [Writing CSV Files](#writing-csv-files)
      - [C++20 Ranges: Efficient writing for `CSVRow`, `DataFrameRow`, and STL containers](#c20-ranges-efficient-writing-for-csvrow-dataframerow-and-stl-containers)

## Quick Start

These examples use `trades.csv`. The file puts `price` first.

```csv
price,symbol,quantity
189.25,AAPL,10
422.50,MSFT,5
```

Read ordinary rows and look up fields by column name.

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

Read into your own type with `read_row(trade)`, or use `rows<Trade>()` to
construct a container. In C++11 and later, `csv::record_traits` maps each
member to a CSV header by name, so the file can put its columns in any order.

```cpp
#include "csv.hpp"
#include <iostream>
#include <string>
#include <vector>

struct Trade {
    std::string symbol;
    int quantity;
    double price;
};

template<>
struct csv::record_traits<Trade> {
    template<class Bind>
    static void columns(Bind bind) {
        bind(csv::column("symbol", &Trade::symbol),
             csv::column("quantity", &Trade::quantity),
             csv::column("price", &Trade::price));
    }
};

int main() {
    csv::CSVReader reader("trades.csv");
    auto rows = reader.rows<Trade>();
    std::vector<Trade> trades(rows.begin(), rows.end());

    for (const Trade& trade : trades) {
        std::cout << trade.symbol << ' ' << trade.quantity << ' '
                  << trade.price << '\n';
    }
}
```

To fill a vector directly using the reader's batch path, replace the two lines
that construct `rows` and `trades` with the following.

```cpp
std::vector<Trade> trades;
reader.read_chunk(trades, trades.max_size());
```

Pass a smaller limit, such as `4096`, in a loop to process bounded batches.
For a deque, include `<deque>` and use the range with
`std::deque<Trade> trades(rows.begin(), rows.end());`.

To process one trade at a time, replace the code after creating `reader` with
a loop using the same `Trade` mapping.

```cpp
Trade trade{};
while (reader.read_row(trade)) {
    std::cout << trade.symbol << '\n';
}
```

With C++26 reflection enabled in the compiler and standard library, you can
omit the specialization. The reader matches public direct data members to
headers by name by default. An explicit `record_traits` specialization takes
precedence. For checked reads, including builds without exceptions, use
`reader.try_read_row(trade, error)`. See the [ETL guide](docs/source/high_performance_etl.md#reading-typed-records).

## Motivation
I wanted a CSV library that was fast and reliable without forcing you into either:
 * A 1990s C-style API
 * A high-level wrapper that murders `malloc()` and your cache

This library tries to be **fast for developers** and **fast for your computer**.

### Performance and Memory Requirements
This library combines SIMD-accelerated parsing, memory-mapped I/O, careful memory layout, minimal allocation, and parallel parsing to process large CSV files quickly, even when they exceed available RAM.

Specifically, this library implements a speculative parallel parsing algorithm based on the approach described by Ge, Li,
Eilebrecht, Chandramouli, and Kossmann in "Speculative Distributed CSV Data
Parsing for Big Data Analytics," SIGMOD '19, pp. 883-899,
[doi:10.1145/3299869.3319898](https://doi.org/10.1145/3299869.3319898).

#### Show me the numbers
On my computer (12th Gen Intel(R) Core(TM) i5-12400 @ 2.50 GHz), this parser can read
 * a [1.4 GB Craigslist Used Vehicles Dataset](https://www.kaggle.com/austinreese/craigslist-carstrucks-data/version/7) in 0.48 seconds
 * a [2.9 GB Car Accidents Dataset](https://www.kaggle.com/sobhanmoosavi/us-accidents) in 2.2 seconds
 * an 11.3 GB tab-delimited metadata file in 12.36 seconds

All benchmarks shown are warm cache runs to focus on parser/CPU performance rather than disk I/O variability.

#### Compared to other libraries

These graphs show median input throughput in decimal MB/s or GB/s on an Intel Core i5-12400
(6 cores, 12 logical CPUs). Each label gives the reader's thread or worker count.

![File to native structs. csv-parser with 12 workers leads at 531 MB/s.](docs/assets/file-to-native-structs.svg)

Each reader loads the same 2.19 GB quoted CSV into a vector of 25 million structs,
retaining a decoded string, an integer, and a double per row. [Measurements and reproduction steps](benchmarks/README.md#file-to-native-structs)

![Checksum of all fields. csv-parser with 12 workers leads at 391 MB/s and uses 513.3 MiB of peak memory.](docs/assets/all-fields-checksum.svg)

Each reader hashes all 200 million decoded fields in the same file, in order.
The memory column shows the median peak working set in MiB. [Checksum and memory measurements](benchmarks/README.md#streaming-checksum-and-peak-memory)

![Vehicle ID aggregation across six libraries. csv-parser with 12 workers leads at 3004.7 MB/s.](docs/assets/vehicle-id-aggregation.svg)

Six libraries read the ID column from the same 1.45 GB Craigslist file and compute
the count, minimum, maximum, and sum across 426,880 listings. [Vehicle ID measurements](benchmarks/README.md#vehicle-listing-id-aggregation)

For broader comparison data, including ETL and round-trip workloads against
`fast-cpp-csv-parser` and `rapidcsv`, see the
[benchmark results](benchmarks/README.md). On modern desktop and laptop CPUs,
this is likely one of the fastest general-purpose C++ CSV ETL libraries for
realistic workloads. For "read once and discard" workflows, the speculative parallel
memory-mapped I/O path overtakes `fast-cpp-csv-parser` with 2-4 threads, and
the DataFrame benchmarks beat `rapidcsv` on edit and save workflows.

### Fully RFC 4180-Compliant (and Beyond) Parser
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

### Bug Reports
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

Shameless plug: If you like this library, check out my side project
[Experiencer](https://www.experiencer.app) — a WYSIWYG resume editor with clean ATS-friendly HTML/CSS output and powerful AI integration with MCP or REST.

[![Experiencer Banner](https://experiencer.app/brand/oss-banner.png)](https://www.experiencer.app)

## Integration
While C++20 is recommended, C++11 is the minimum version required. This library makes extensive use of string views, and uses
[Martin Moene's string view library](https://github.com/martinmoene/string-view-lite) if `std::string_view` is not available.

SIMD acceleration is enabled by default when the build/compiler flags support it. If needed, you can force scalar-only parsing with `CSV_NO_SIMD=ON` in CMake or by defining `CSV_NO_SIMD 1` before including the library headers.

Exception support is detected automatically. Use `-DCSV_ENABLE_EXCEPTIONS=OFF`
with CMake, or your compiler's exception-disabled flags, to select the explicit-error
API. See the [Godot / no-exceptions guide](https://vincentlaucsb.github.io/csv-parser/no_exceptions.html)
for engine-owned resources, conversions, DataFrames, writing, and error semantics.

### Threading Modes
By default, `csv-parser` uses threads. If CMake cannot find a thread library, threading is disabled automatically.

Threading has two layers:

- **Reader threading:** a background producer thread keeps `CSVReader` fed while
  your code consumes rows.
- **Speculative parallel parsing:** automatic multi-worker parsing for sufficiently
  large input windows when runtime threading is enabled.

For programs that parse many small CSVs, you can disable threading for an individual reader:

```cpp
CSVFormat format;
format.threading(false);

CSVReader reader("small.csv", format); // parses synchronously on the caller thread
```

To disable threading for every reader at build time:

**CMake**
```cmake
set(CSV_ENABLE_THREADS OFF)
add_subdirectory(csv-parser)
```

**Non-CMake (define the macro before any csv-parser header)**
```cpp
#define CSV_ENABLE_THREADS 0
#include "csv.hpp"
```

For large inputs, speculative parallel parsing is automatic.

`CSVReader::parse_worker_count()` reports the active parser worker count, and
`CSVReader::speculative_diagnostics()` reports chunk/repair counters. Both file
and stream readers can use speculative parsing on sufficiently large inputs.

#### Chunk Size and Thread Count Tuning

The default input budget is 10,000,000 bytes per parser worker. A serial reader
uses 10 MB, and a reader with 12 speculative workers shares a 120 MB window.
Set `chunk_size()` to fix the **total** input budget for any worker count.

```cpp
CSVFormat fmt;
fmt.chunk_size(100 * 1024 * 1024);  // 100 MiB total across all parser workers
CSVReader reader("massive_rows.csv", fmt);
```

A record may span worker boundaries. Choose a budget large
enough for your longest record. Row metadata, decoded values, and rows you
keep in a container also contribute to process memory.

Speculative parallel parsing starts at 50MB by default when runtime threading is
enabled. You can adjust both the source-size threshold and worker count:

```cpp
CSVFormat fmt;
fmt.speculative_parallel_min_bytes(50 * 1024 * 1024)
   .speculative_parallel_threads(4);
CSVReader reader("large.csv", fmt);
```

For workload-specific tuning, build and run `csv_tuning`; see the
[CSV Tuning Doxygen page](https://vincentlaucsb.github.io/csv-parser/csv_tuning.html).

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
If you're including this in another CMake project, you can simply clone this repo into your project directory,
and add the following to your CMakeLists.txt:

```
# Optional: disable background parsing threads
# set(CSV_ENABLE_THREADS OFF)

add_subdirectory(csv-parser)

# ...

add_executable(<your program> ...)
target_link_libraries(<your program> csv)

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

#### Avoid cloning with FetchContent
Don't want to clone? No problem. There's also [a simple example documenting how to use CMake's FetchContent module to integrate this library](https://github.com/vincentlaucsb/csv-parser/wiki/Example:-Using-csv%E2%80%90parser-with-CMake-and-FetchContent).

### Bazel Instructions

This library is available on the Bazel Central Registry. To use it:

- Add the desired version from the [Bazel Central Registry](https://registry.bazel.build/modules/csv-parser) to your project's `MODULE.bazel`:
  ```bazel
  bazel_dep(name = "csv-parser", version = "1.2.3")
  ```
- Add `"@csv-parser"` to the `deps = []` section of your `cc_library` or `cc_binary` build rule.
- Include the `csv.hpp` header in your project.

### Python Bindings
Experimental Python bindings live under [`python/`](python/). See
[`python/README.md`](python/README.md) for build instructions, API notes, and
benchmarks.

## Features & Examples
### Reading an Arbitrarily Large File
With this library, you can easily stream over a large file without reading its entirety into memory.

#### Idiomatic C++ Iterators
```cpp
# include "csv.hpp"

using namespace csv;

...

CSVReader reader("very_big_file.csv");

for (const auto& row : reader) { // Input iterator
    for (const auto& field : row) {
        // By default, get<>() produces a std::string.
        // A more efficient get<string_view>() is also available, where the resulting
        // string_view is valid as long as the parent CSVRow is alive
        std::cout << field.get<>() << ...
    }
}

...
```

For read-only row and field loops, prefer `const auto&`. Reverse traversal over
a row's fields through `row.rbegin()`/`rend()` works since C++11; standard reverse
adaptors and `std::views::reverse` are supported in C++20 and later.

See the [field iteration guide](docs/source/row_iterators.md) for lifetimes,
iterator categories, and migration details.

**⚠️ IMPORTANT - CSVReader::iterator is an _input iterator_**:
`CSVReader::iterator` is _not_ a forward or random-access iterator. This design allows us to stream an unbounded CSV file, but
may fail with some standard algorithms that require forward iterators.

If you need forward iteration or random access, I recommend either loading all rows into an STL container,
e.g. `std::vector<CSVRow>`, or using the [`DataFrame` class](#dataframes-for-random-access-and-editing) which supports row and column random access.

#### While Loop
```cpp
...

CSVReader reader("very_big_file.csv");
CSVRow row;

while (reader.read_row(row)) {
    // Do stuff with row here
}

...
```

 * For non-consuming lookahead, use `has_next_row()`; the check may block while parsing.
 * `try_read_row()` and `try_has_next_row()` are checked counterparts that distinguish ordinary exhaustion from failure.
 * `CSVReader` is single-consumer; do not read, look ahead, or iterate it concurrently.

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

Use the [Quick Start](#quick-start) to read whole records into a mapped struct.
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

Use `reader.bind_columns(trade.symbol, trade.quantity, trade.price)` for the
first three physical columns, or use `csv::column(index, destination)` for
specific zero-based positions. File and stream readers use the same header
and delimiter inference as ordinary reads. Named bindings resolve once
against the reader's inferred or explicitly supplied column names.
Positional bindings skip the inferred header just as ordinary reads do.
For headerless input, use `CSVFormat::no_header()` to read the first record
as data, or use `CSVFormat::column_names(...)` to also supply names for
named bindings.

Each read stages the selected values before updating the destinations in
binding argument order. A CSV conversion or width error preserves every
destination. See the [ETL guide](docs/source/high_performance_etl.md) for
explicit-error calls and string-view lifetimes.

### Numeric, Boolean, and Timestamp Conversions
CSV fields are heterogeneous, and this library provides several conversion APIs besides treating everything as a string.

These conversions are powered by [classify_scalar](https://github.com/vincentlaucsb/classify_scalar), a separately maintained scalar classification library with its own test suite, configurable scalar grammars, and benchmarking notes. Use it directly if you want csv-parser's scalar behavior outside CSV parsing, or if you want to define a related classification policy for another data format.

For the full conversion contract, see the [Scalar Conversion Reference](https://vincentlaucsb.github.io/csv-parser/scalar_conversions.html).

Type checking is performed on conversions to prevent undefined behavior and integer overflow. Negative numbers cannot be blindly converted to unsigned integer types.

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

```cpp
# include "csv.hpp"

using namespace csv;

...

CSVReader reader("very_big_file.csv");

for (const auto& row : reader) {
    int timestamp = 0;
    if (row["timestamp"].try_get(timestamp)) {
        // Non-throwing conversion
        std::cout << "Timestamp: " << timestamp << std::endl;
    }

    if (row["timestamp"].is_int()) {
        // Can use get<>() with any integer type, but negative
        // numbers cannot be converted to unsigned types
        row["timestamp"].get<int>();

        // You can also attempt to parse hex values
        long long value;
        if (row["hexValue"].try_parse_hex(value)) {
            std::cout << "Hex value is " << value << std::endl;
        }

        // Or specify a different integer type
        int smallValue;
        if (row["smallHex"].try_parse_hex<int>(smallValue)) {
            std::cout << "Small hex value is " << smallValue << std::endl;
        }

        // Decimal values with a custom separator can be handled this way
        long double decimalValue;
        if (row["decimalNumber"].try_parse_decimal(decimalValue, ',')) {
            std::cout << "Decimal value is " << decimalValue << std::endl;
        }

        // ..
    }
}

```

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

**Creating a DataFrame with Keyed Access**
```cpp
# include "csv.hpp"

using namespace csv;

...

// Shortest form: pass a filename directly with DataFrameOptions
DataFrame<int> df("employees.csv",
    DataFrameOptions().set_key_column("employee_id"));

// Or construct from an existing CSVReader (e.g. when you need a custom format)
CSVReader reader("employees.csv");
DataFrame<int> df2(reader, "employee_id");

// O(1) lookups by key
auto salary = df[12345]["salary"].get<double>();

// Positional access: operator[](size_t) is disabled when KeyType is an integer
// type to prevent ambiguity with operator[](const KeyType&). Use at(size_t) instead.
auto first_row = df.at(0);
auto name = first_row["name"].get<std::string>();

// Check if a key exists
if (df.contains(99999)) {
    std::cout << "Employee exists" << std::endl;
}
```

**Using DataFrameOptions for Fine-Grained Control**
```cpp
// Configure key column, duplicate-key policy, and missing-key behaviour
DataFrameOptions opts;
opts.set_key_column("employee_id")
    .set_duplicate_key_policy(
        DataFrameOptions::DuplicateKeyPolicy::KEEP_FIRST)  // or OVERWRITE / THROW
    .set_throw_on_missing_key(false);  // silently skip rows with no key value

DataFrame<int> df("employees.csv", opts);
```

**Creating a DataFrame with a Custom Key Function**
```cpp
CSVReader reader("employees.csv");

// Build a composite key from two columns
auto make_key = [](const CSVRow& row) {
    return row["first_name"].get<std::string>() + "_" +
           row["last_name"].get<std::string>();
};

DataFrame<std::string> by_name(reader, make_key);

// Lookups by composite key
auto employee = by_name["Ada_Lovelace"]["department"].get<std::string>();
```

**Updating Values**
```cpp
// Updates are stored in an efficient overlay without copying the entire dataset
df[12345]["salary"] = "95000";
df[67890]["department"] = "Engineering";

// Access methods return updated values transparently
std::cout << df[12345]["salary"].get<std::string>(); // "95000"

// Iterate with edits visible
for (auto& row : df) {
    std::cout << row["salary"].get<std::string>(); // Shows edited values
}
```

**Grouping and Analysis**
```cpp
// Group by department
auto groups = df.group_by("department");
for (const auto& group : groups) {
    const auto& dept = group.first;
    const auto& row_indices = group.second;
    double total_salary = 0;
    for (size_t i : row_indices) {
        total_salary += df.at(i)["salary"].get<double>();
    }
    std::cout << dept << " total: $" << total_salary << std::endl;
}

// Group using a custom function
auto by_salary_range = df.group_by([](auto row) {
    double salary = row["salary"].get<double>();
    return salary < 50000 ? "junior" : salary < 100000 ? "mid" : "senior";
});

// C++11 fallback if generic lambdas are unavailable:
auto by_salary_range_cpp11 = df.group_by([](DataFrame<>::row_type row) {
    double salary = row["salary"].get<double>();
    return salary < 50000 ? "junior" : salary < 100000 ? "mid" : "senior";
});
```

### File-backed indexing and editing

Use the optional [indexed editor](docs/source/indexed_editor.md) to browse and
edit a seekable CSV without retaining every decoded cell in memory. The editor
can return the first page while the rest of the file remains unindexed. Saving
copies unchanged record ranges and encodes only affected records.
Enable `CSV_BUILD_INDEXED_EDITOR` in a source build, link `csv_indexed`, and
include `<csv_indexed.hpp>`.

### High Performance Extract-Transform-Load with the DataFrame

`DataFrame` is intentionally useful as a short-lived batch object, not just as a
fully materialized table that lives for the rest of the program. That makes it
a convenient bridge for ETL workflows, filtered row subsets, chunked analysis,
and executor-driven column processing.

*See also: the [High Performance ETL Doxygen page](https://vincentlaucsb.github.io/csv-parser/high_performance_etl.html).*

#### `chunk_parallel_apply()`

For large-file ETL work, `chunk_parallel_apply()` is the most concise way to
combine `CSVReader`, `DataFrame`, and `DataFrameExecutor`. It reads the source in
chunks, wraps each chunk in a batch-scoped `DataFrame`, and runs your per-column
callback with parallel execution support.

```cpp
struct ColumnSummary {
    size_t non_empty = 0;
};

CSVReader big_reader("employees.csv");
std::vector<ColumnSummary> direct_summaries(big_reader.get_col_names().size());

chunk_parallel_apply(big_reader, direct_summaries,
    [](DataFrame<>::column_type column, ColumnSummary& summary) {
        summary.non_empty = 0;
        for (size_t row_index = 0; row_index < column.size(); ++row_index) {
            if (!column[row_index].get<std::string>().empty()) {
                summary.non_empty++;
            }
        }
    }
);
```

#### Building a batch-scoped `DataFrame` yourself

```cpp
// DataFrame can wrap a custom subset of rows that you collected yourself.
// This makes it a convenient bridge object for ETL workflows, filtered
// batches, and executor-driven column analysis.
std::vector<CSVRow> promoted_rows;

for (const auto& row : reader) {
    if (row["department"] == "Engineering") {
        promoted_rows.push_back(row);
    }
}

DataFrame<> engineering(std::move(promoted_rows));

// Run grouping, edits, vectorization, or executor-driven analysis on just that subset.
auto salaries = engineering.column<double>("salary");

struct ColumnSummary {
    size_t non_empty = 0;
};

std::vector<ColumnSummary> column_summaries(engineering.n_cols());
DataFrameExecutor exec;

engineering.column_parallel_apply(exec, column_summaries,
    [](DataFrame<>::column_type column, ColumnSummary& summary) {
        summary.non_empty = 0;
        for (size_t row_index = 0; row_index < column.size(); ++row_index) {
            if (!column[row_index].get<std::string>().empty()) {
                summary.non_empty++;
            }
        }
    }
);
```

#### Writing Back to CSV

Write the whole frame, including its header, with `writer << df`. Sparse overlay
edits and selected rows are reflected automatically.

```cpp
std::ofstream out("edited_employees.csv");
auto writer = make_csv_writer(out).set_auto_flush(false);
writer << df;
writer.flush();
```

In C++20, `writer.write_rows(df)` writes only data rows, without a header. Use it
when appending rows to a document whose header has already been written.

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
