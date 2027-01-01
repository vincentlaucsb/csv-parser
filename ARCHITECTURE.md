# Architecture Index

This file is a top-level index for architecture documentation.

Primary architecture document:
- include/internal/ARCHITECTURE.md

Subsystem deep-dive:
- include/internal/THREADSAFE_DEQUE_DESIGN.md

Operational/testing guidance:
- [AGENTS.md](AGENTS.md), including [README and tested Doxygen example guidance](AGENTS.md#readme-guidance)
- [Writing guide](WRITING.md) for all project prose, including code comments
- [Documentation maintenance](docs/AGENTS.md) for README and Doxygen coverage, examples and navigation
- [Coverage review before merge](CODECOV_AGENTS.md#before-recommending-merge)
- [Testing failure paths](tests/AGENTS.md#testing-failure-paths) covers real inputs, callable injection and when to share test helpers.
- [Test organization](tests/AGENTS.md#test-organization) — feature folders, fixtures and CMake registration
- [Simplifying a path](AGENTS.md#when-the-task-is-to-simplify-a-path) covers dispatch changes and benchmark regressions.
- [Parser benchmarks](benchmarks/AGENTS.md) — scanner timing, end-to-end reads and reporting
- include/external/AGENTS.md — upstream-first rule for the vendored header
- include/external/README.md — upstream releases, pinned vendoring, and sync automation

Notes:
- [Packed row storage](include/internal/ARCHITECTURE.md#record-ownership) describes decoded record ownership, field views and source spans.
- [Reader queue selection](include/internal/ARCHITECTURE.md#internal-storage-and-transport) follows coordinator mode.
- Ordinary rows and bound records share source-window scheduling, batch handoff, and the [reader input budget](AGENTS.md#threading-worker--10mb-chunks).
  The persistent coordinator parses a full window on demand. The default window size scales with the parser worker count. An explicit chunk size sets the total for the reader.
- The protected DFA switch in `include/internal/parser/core.hpp` owns byte-level transitions. See [the DFA guidance](AGENTS.md#protected-parser-dfa-loop) for when to change it and how to validate the change.
- The same scanner feeds compile-time output policies for ordinary `CSVRow` reads and bound typed reads. See [bound read architecture](include/internal/ARCHITECTURE.md#bound-reads) and the [C++11 struct example](README.md#reading-into-typed-fields).
- See [record mappings](include/internal/ARCHITECTURE.md#record-mappings) for factory precedence, explicit traits and C++26 member discovery shared by binding and serialization.
- [Typed conversion and benchmark scope](AGENTS.md#typed-conversion-and-benchmark-scope) covers field-local parser selection and verification that the measured workload exercises the change.
- The optional [file-backed editor](docs/source/indexed_editor.md) exposes
  `csv::Document` for DataFrame-style access to seekable files. It builds
  on the lower-level `csv::IndexedCSV` record index in `csv_indexed`. Public
  headers stay in `extras/`. The [implementation](extras/document/) separates
  indexing and edits, page reads, saving, and the Document provider.
  [Quail CSV's web app](javascript/web-viewer/) uses a separate WebAssembly
  build of the index in a browser worker. Its [Pages build](javascript/DEVELOPMENT.md#preview-the-documentation)
  packages the editor, writer and offline cache at `/csv-parser/web-viewer/`.
- [Read performance priorities](AGENTS.md#read-performance-priorities) cover parallel and single-threaded throughput, hot-path helpers, and how to evaluate branch simplifications.
- [Fast path eligibility and fair comparisons](AGENTS.md#no-fucking-sandbagging) cover dialect handling, equivalent benchmark workloads and preserving test coverage.
- Internal architecture content lives under include/internal to stay close to implementation.
- Detailed file map, parser data flow, and component relationship diagrams are maintained in include/internal/ARCHITECTURE.md.
- Unicode BOM ownership and source-offset invariants are maintained in include/internal/ARCHITECTURE.md.
- Reader worker-state ownership and speculative-diagnostics publication are
  maintained in include/internal/ARCHITECTURE.md.
- Non-consuming row lookahead and its join-before-EOF invariant are maintained
  in include/internal/ARCHITECTURE.md and THREADSAFE_DEQUE_DESIGN.md.
- Queue synchronization details are maintained only in THREADSAFE_DEQUE_DESIGN.md to avoid duplication.
- Always update or remove incorrect comments.
- Aim for about 70 characters of prose per comment line. See the
  [comment guidelines](AGENTS.md#rules-for-comments) for formatting exceptions.
- Public API comments should remain user-facing and avoid references to internal helper/function details.
- Public API docs belong on declarations in `.hpp` files; keep `.cpp` comments focused on implementation notes, concurrency invariants, performance rationale, and bug history.
- When editing a function, remove `@param` and `@return` descriptions that merely restate the function name or signature.
- Reserve single-letter variable names for indices such as `i` and `n`.
- Private member naming should prefer trailing underscores; when editing mixed-style code, normalize the touched region toward that convention.
- Prefer LF (`\n`) line endings for tracked source, test, CMake, and Markdown files; when touching a file with mixed endings, normalize it to LF unless there is a file-specific reason not to.
- Keep preprocessor directives flush left; `#define`, `#if`, `#ifdef`, `#else`, and `#endif` should start at column 0, and code inside multi-line macros should be indented as if the macro wrapper were not present.
- Use in-class member defaults and C++11 delegating constructors to share
  setup. Keep constructor initializers in base and member declaration order
  so GCC/Clang `-Wreorder` stays clean and initialization dependencies stay clear.
- [Internal naming guidance](AGENTS.md#rules-for-coding) favors names
  that describe responsibilities. The [input sources](include/internal/source/)
  live in `csv::internals`. Both supply windows to the same
  [read driver](include/internal/parser/driver.hpp).
- Compatibility macros defined in `common.hpp` must only be referenced after including `common.hpp`. See AGENTS.md for details.
- Follow the [unused function rule](AGENTS.md#rules-for-coding). Check
  callers across supported configurations before removing internal helpers,
  especially when compiler or feature macros guard the only call.
- Ordinary definitions in implementation files use normal compiled-library linkage. The Clang-backed distribution generator owns `inline` insertion for stitched and residual functions; all emitted source declarations must be covered by frontend contexts. Definitions authored directly in headers retain their own explicit/implicit inline and template ODR rules.
- CI generates the header once per workflow and distributes those bytes to its compiler matrix. CMake's `generate_single_header` target either invokes the generator or copies that workflow's pregenerated artifact; generation needs no Python interpreter.
- API constraints should be user-friendly: do not over-constrain templates unless needed for correctness, safety, or a measured performance win.
- `CSVReader` is intentionally non-copyable and move-enabled; use explicit ownership transfer patterns (`std::move`, `std::unique_ptr`) at API boundaries.
- Respect existing compile-time compatibility macros (`IF_CONSTEXPR`, `CONSTEXPR_VALUE`, etc.) unless correctness requires change.
- Avoid semantic rewrites to silence compiler warnings; prefer precise scoped suppression where appropriate.
- Opportunistic rewrites are acceptable when safe/justified, but should be kept separate from urgent compiler triage unless requested.
- When changing compile-time behavior, explicitly document tradeoffs (codegen, performance, portability, readability).
- If a build fix appears to require more than ~3 files or ~60 changed lines, pause and confirm scope first.
- Apply the 5/2 anti-duplication rule: if equivalent behavior exists in 2+ code paths and each copy is ~5+ meaningful lines, extract a shared helper; if duplication remains, document why and keep regression coverage for each path.

- See [explicit errors and optional exceptions](include/internal/ARCHITECTURE.md#explicit-errors-and-optional-exceptions)
  for the shared reporting model in `csv_error.hpp` and the throwing
  adapters and exception constructors in `csv_exceptions.hpp`.
  Reader worker errors must only be observed after joining the scheduler.
- Keep `CSVError` lightweight on ordinary calls: success and explicitly static
  diagnostics allocate nothing; runtime diagnostics own their text. See AGENTS.md
  for lifetime, formatting, and copy/move requirements.

- CSVRow field iterators return temporary field values with independent lazy caches.
  They retain a captured row span and chunk, use a legacy input category, and model
  C++20 random access. See docs/source/row_iterators.md for the design and migration.
- CSVField queries and ordinary conversions are logically const, with mutable
  derived caches. Custom decimal interpretation remains explicitly non-const.
