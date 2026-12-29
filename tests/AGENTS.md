# CSV Parser - Test Agent Context

> **Maintenance rule:** `tests/AGENTS.md` is the canonical test guidance. When shared test helpers are added, removed, or renamed, update the shared utilities table in this file.

## Test Checklist

- [ ] Tests both mmap and stream paths when parser behavior is under test (use `SECTION`)
- [ ] Uses an in-memory row for pure JSON serialization tests (no temporary files or mmap/stream duplication)
- [ ] Distinct values per column
- [ ] ≥500K rows to cross chunk boundary
- [ ] Documents bug it would catch
- [ ] Lambda + SECTION pattern for code reuse
- [ ] Test data in `tests/data/fake_data` (real data in `tests/data/real_data`)
- [ ] Use `FileGuard` for temporary files (ensures cleanup even if test fails)

**Note:** `tests/data` is a git submodule. Remember to commit changes separately.

## Test Strategy: Use Distinct Column Values

❌ **BAD:** `array{i, i, i, i, i}` - All columns identical  
✅ **GOOD:** `array{i*5+0, i*5+1, i*5+2, i*5+3, i*5+4}` - Each column distinct

**Why:** Field corruption is only detectable if columns have different values.

## Test Architecture

### Framework
- **Catch2 v3.6.0**: Modern C++ testing framework with SECTION support for testing multiple code paths

### Shared Test Utilities (`tests/shared/`)

**Always check `tests/shared/` before implementing any test helper from scratch.**

When adding, removing, or renaming a utility in `tests/shared/`, update this table and any related usage notes in the same commit.

| File | Purpose |
|------|---------|
| `shared/file_guard.hpp` | RAII temp-file cleanup — **use this for every temp file** |
| `shared/binary_fixture.hpp` | Write exact fixture bytes and check opening, writing and closing |
| `shared/reader_sources.hpp` | Run the same checks on a mapped file, a seekable stream and a non-seekable stream |
| `shared/reader_checks.hpp` | Check the worker count independently of whether any windows split |
| `shared/float_test_cases.hpp` | Shared floating-point edge-case data |
| `shared/generated_file.hpp` | Memoized generated-file fixture for expensive Catch2 `SECTION` matrices |
| `shared/explicit_error_helpers.hpp` | Compiler-mode assertion and shared 500K-row fixtures for checked API cases |
| `shared/copy_test_data.cmake` | Serialized MSVC post-build fixture copying for IDE debugging |
| `shared/non_seekable_stream.hpp` | Forward-only stream and buffer for testing reads without seeking |
| `shared/timeout_helper.hpp` | Timeout wrapper for race/stress tests to prevent hangs |

#### FileGuard — RAII temp file cleanup

> **AI helpers**: the class is called `FileGuard`, not `TempFile`, `ScopedFile`, or `TempCSVFile`.
> Include it as `#include "shared/file_guard.hpp"`.  Never use raw `std::remove()`.

```cpp
#include "shared/file_guard.hpp"

TEST_CASE("My test") {
    FileGuard cleanup("./tests/data/tmp_foo.csv");  // deleted on scope exit
    {
        std::ofstream out(cleanup.filename, std::ios::binary);
        out << "A,B\n1,2\n";
    }
    CSVReader reader(cleanup.filename);   // mmap path
    REQUIRE(...);
}   // std::remove() called here even if REQUIRE throws
```

---

### Test Organization

Use `tests/<feature>/` for related test files. When adding a suite or splitting
a large file, follow [bound_reads/](bound_reads/). Group cases by behavior so
each `test_*.cpp` compiles independently. Large template-heavy files can exceed
MSVC's object section limit under AddressSanitizer. Standalone files can stay
at the top level until they need a group.

- Keep helpers used by one file in its anonymous namespace. Put fixtures shared
  within a feature in a local header such as `bound_reads/fixtures.hpp`. Move a
  helper to `tests/shared/` when other groups use it.
- Register each source by its relative path in `tests/CMakeLists.txt` on the
  appropriate existing target. Keep checked cases enabled in both exception
  modes and preserve thread, reflection and exception guards when moving cases.
- When moving a Doxygen snippet, update its path in the guide. Add its folder
  to `EXAMPLE_PATH` in `Doxyfile` and check that the example renders.

### Testing Conventions

Checked API cases live in their feature's categorical test file and run through
`csv_test`, `csv_write_test`, or `data_frame_test` in both exception modes.
Legacy cases that require throwing APIs are guarded by `CSV_EXCEPTIONS_ENABLED`.
Keep cross-feature fixtures in `tests/shared/` and error cases with the feature they exercise.

Tests tagged `[stress]` run in normal and sanitizer configurations but are
excluded from CTest runs when `ENABLE_CODE_COVERAGE=ON`. Repeated timing-sensitive
loops add little line coverage and can exceed their deadlines under coverage
instrumentation. Keep focused regression tests untagged so coverage still
exercises the underlying behavior.

#### Testing Failure Paths

1. Start with a real input or an existing stream interface. Check which
   operation fails. A missing file at open exercises `OpenFailed`. To
   exercise `MappingFailed`, open a file larger than the preview, let
   `FileGuard` remove it, then read past the buffered rows. See
   [the mmap regression test](test_error_handling.cpp).
2. When a meaningful failure is hard to reproduce, consider passing the
   operation to a small internal function template. Use the real operation
   in production and a local lambda in the test. Keep error handling,
   cleanup and retry decisions in the production code. Avoid global hooks,
   resource exhaustion and invalid private state.
3. Check the observable outcome, including the error code, relevant
   context and what happens on the next call. Exercise checked paths in
   both exception modes and guard tests that throw.

Keep a one-off callable beside its assertions. Move it to a header only
when multiple test files need the same behavior. Use a feature fixture
for one suite and `tests/shared/` for reuse across features.

For small inputs with identical expectations, use `for_reader_sources`
and keep the expected values in the test. A large matrix can select
`ReaderSources::FileAndNonSeekable`. Keep source-specific setup local
when a test needs to control a stream or move a file. For split-window
tests, `check_reader_path` distinguishes worker availability from actual
speculation. Check exact chunk or repair counts directly when relevant.

#### Tests Should Expose Bugs, Not Assert Them

When writing a test for a known bug, assert correct behavior (even if it currently fails), not buggy behavior.

Wrong pattern (do not use):

```cpp
TEST_CASE("Issue #123", "[bug]") {
  REQUIRE(result == "wrong_value");
}
```

Right pattern:

```cpp
TEST_CASE("Issue #123", "[bug][!shouldfail]") {
  REQUIRE(result == "correct_value");
}
```

Why:
- Bug is visible immediately as a failing test
- Test auto-passes once bug is fixed
- No TODO/update cycle required

#### Catch2 Tags for Known Failing Tests

- Expected failing bug test: `[bug][!shouldfail]`
- Or skip by default: `[.][bug]`

#### Placement Rule: Edge Cases and Regressions at End of File

In each test file:
- Mainline/general feature tests first
- Edge-case and regression tests last

This keeps the top of files focused on broad feature coverage and groups known edge cases in one place.

#### Pattern for Known-Bug Regression Tests

```cpp
TEST_CASE("Feature XYZ - Issue #N", "[issue_N][!shouldfail]") {
  // Expected: X
  // Actual (buggy): Y
  auto result = buggy_function();
  REQUIRE(result == correct_value);
}
```

#### Temporary File Cleanup Must Use RAII

Never use manual `std::remove()` cleanup in tests.

Always use `FileGuard` from `shared/file_guard.hpp` so files are cleaned up even if assertions fail.

#### Path Testing Pattern
Most tests validate both code paths using a shared validation lambda:
```cpp
auto validate_reader = [&](CSVReader& reader) {
    // Common validation logic for both paths
};

SECTION("Memory-mapped file path") {
    CSVReader reader(filename);
    validate_reader(reader);
}

SECTION("std::istream path") {
    std::ifstream infile(filename);
    CSVReader reader(infile, CSVFormat());
    validate_reader(reader);
}
```

This pattern catches path-specific bugs like issue #281 (stream-only parsing error).

Do not use this pattern for pure `CSVRow` JSON serialization tests. Once a row has
been constructed, `to_json()` and `to_json_array()` do not depend on whether it
came from mmap or a stream. Build the row in memory (for example with the
`make_csv_row()` helper in `test_csv_row_json.cpp`) and test serialization once.
Temporary files and duplicated parser-path sections add CI cost without increasing
coverage of the behavior under test.

#### File Cleanup
Tests use RAII cleanup via [FileGuard](shared/file_guard.hpp) — see the **Shared Test Utilities** section above for full usage.

#### Timeout Guard for Race/Stress Tests

Use [test_with_timeout](shared/timeout_helper.hpp) for tests that may hang under deadlock regressions.

```cpp
#include "shared/timeout_helper.hpp"

SECTION("Race-sensitive scenario") {
  test_with_timeout([]() {
    // loop / iterator logic that should complete quickly
  });
}
```

This gives explicit failures instead of CI hangs when synchronization regresses.

#### Multithreaded Testing: Thread-Safe Assertions

**⚠️ CRITICAL:** Catch2 is **not thread-safe** for assertions. Do NOT call `REQUIRE()`, `CHECK()`, or other assertion macros from worker threads.

**The Problem:**
- Catch2 asserts access the main thread's stack
- When worker threads also call asserts, both threads write to the same memory
- ThreadSanitizer detects this as a data race
- Test hangs or times out with spurious race conditions

**The Solution: ThreadSafeErrorCollector Pattern**

Collect failures in the worker thread, assert in the main thread.

```cpp
#include "shared/timeout_helper.hpp"

TEST_CASE("Multithreaded parsing", "[threading]") {
    auto errors = std::make_shared<ThreadSafeErrorCollector>();
    
    test_with_timeout([errors]() {
        for (int i = 0; i < 100; i++) {
            std::stringstream ss("A,B\n1,2\n");
            CSVReader reader(ss);
            
            CSVRow row;
            if (!reader.read_row(row)) {
                errors->add_error("Failed to read row");
            }
            
            auto val = row["A"].get<int>();
            if (val != 1) {
                errors->add_error("A != 1, got " + std::to_string(val));
            }
        }
    });
    
    errors->check_and_fail_if_errors();  // Main thread asserts
}
```

**Key Rules:**
1. Create error collector in main thread (before test_with_timeout)
2. Capture `[errors]` in the lambda
3. **Inside the lambda: never call REQUIRE/CHECK** — use `errors->add_error(msg)` instead
4. **After test_with_timeout returns: call `errors->check_and_fail_if_errors()`** — main thread does the assertion

**Why this works:**
- Worker thread only does string operations (thread-safe)
- Main thread is the only caller of Catch2 assertion APIs
- ThreadSanitizer sees no data races
- Failures are still captured and reported accurately

**Example from codebase:** See [test_threadsafe_deque_race.cpp](test_threadsafe_deque_race.cpp) for full patterns.

### Test Files

> **Rule**: Every `test_*.cpp` under `tests/` must appear in `tests/CMakeLists.txt`
> through `add_csv_parser_test_target()` or `target_sources()` in the same commit.
> Audit recursively with `rg --files tests -g 'test_*.cpp'`.
> Files missing from CMake are silently skipped.

- **bound_reads/** — `test_bound_reads.cpp` covers column bindings, conversions
  and serial resumption. `test_quote_views.cpp` covers retained decoded views
  in large explicit slices. `test_typed_reads.cpp` covers mapped records, ranges,
  chunks and vectors. `test_speculative_reads.cpp` covers repair and cursor
  order across worker windows.

- **test_error_handling.cpp**: Exception propagation from PR #282
  - Validates worker thread exceptions reach main thread
  - Tests chunk boundary corruption detection
  
- **test_round_trip.cpp**: Write/read integrity across 10MB boundaries
  - Basic functionality → distinct values → quoted edge cases
  - Tests both mmap and stream parsing paths
  
- **test_csv_format.cpp**: CSV format detection and configuration
  - Issue #285: no_header() preservation with delimiter guessing
  
- **test_guess_csv.cpp**: Delimiter and header detection heuristics
  - Issue #283: header detection with wide headers
  
- **test_read_csv_file.cpp**: File reading and column access
  - get_col_pos(), prevent column name overwriting
  
- **test_write_csv.cpp**: CSV writing and numeric conversion
  - Buffered vs non-buffered writing modes
  
- **test_csv_row.cpp**, **test_csv_field.cpp**: Individual component tests
  
- **test_csv_iterator.cpp**: Iterator functionality and edge cases
  
- **test_csv_ranges.cpp**: Range-based for loop support
  
- **test_csv_row_json.cpp**: JSON export functionality

- **[data_frame/](data_frame/)** groups the DataFrame suite.
  `test_data_frame.cpp` covers the API and structural operations.
  `test_data_frame_dirty.cpp` covers clean/dirty transitions, edit
  preservation, proxy visibility and structural composition.
  `test_data_frame_etl.cpp` covers batch processing and parallel editing.

### Key Patterns

1. **Validation Lambdas**: Write once, test both paths
2. **SECTION Grouping**: Organize related scenarios
3. **FileGuard RAII**: Guaranteed cleanup for temp files
4. **Timeout Guards**: Use `test_with_timeout()` for race/deadlock-sensitive tests
5. **Distinct Values**: Detect cross-field corruption
6. **Chunk Boundary Testing**: Cross 10MB CSV_CHUNK_SIZE_DEFAULT

### Data Files
Test data in `tests/data/` is a git submodule:
- `fake_data/`: Small synthetic CSV files for specific test scenarios
- `real_data/`: Larger datasets for performance/stress testing
