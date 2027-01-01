# CSV Parser - AI Agent Context

Architectural overview for AI assistants working with this codebase.

Before writing or revising **any** prose, read the
[AI writing guide](WRITING.md). This includes code comments, error
messages, examples, benchmark notes, release notes and PR descriptions.

> **Maintenance rule:** `AGENTS.md` is the canonical AI-agent guidance. When this file changes, update `ARCHITECTURE.md` in the same directory if the architecture index or durable engineering guidance needs to reflect the change.

## Pull request worktrees

Use one worktree per PR. Share it across implementation, testing and
review. Keep benchmark variants and generated artifacts in separate
build directories. Reuse the current checkout when it already contains
the work and protect unrelated local changes.

## README guidance

Follow [docs/AGENTS.md](docs/AGENTS.md) for changes to the README,
Doxygen, examples or public APIs. Check both front pages together.

Keep common workflows and correctness pitfalls beside the examples in the README. Link to the specific Doxygen guide for tuning, advanced options, and extended examples.
For Doxygen examples, prefer `\snippet` regions from unit tests that exercise
the documented behavior. Follow the examples in `docs/source/csv_writing.md`.

When accepting an external contribution, review the README acknowledgments.
Add or update the contributor's entry in the next maintainer-owned change
or release, including documented reports that led to fixes. Preserve Git
authorship and co-author trailers, order entries by newest accepted work
and verify every link. Do not expand a contributor's PR just to ask them
to update their own credit.

## Critical: single_include/csv.hpp Is A Shim

`single_include/csv.hpp` is intentionally **non-functional** and exists only as a compatibility shim.

- Do **not** compile against `single_include/csv.hpp`
- For single-header validation, generate `build/.../single_include_generated/csv.hpp` via the `generate_single_header` target, then compile that generated file
- For unamalgamated usage, include headers from `include/`

This guard exists to prevent stale-in-repo amalgamated headers and to force use of the canonical generated distribution.

## Protected parser DFA loop

Change the byte-scanning loop and its `switch (compound_parse_flag(...))` in
`include/internal/parser/core.hpp` only when the user's request explicitly
includes changing the DFA. This permits intentional core parser upgrades,
including performance optimizations, as well as bug fixes. A general request
to speed up, refactor or clean up the parser leaves the DFA untouched. Apply
the same scope to delegated work and code review.

For an intentional DFA change, review the affected case bodies, ordering,
fallthrough, lookahead and cursor advances. Keep field and record output
behind the compile-time policy boundary. Test the affected transitions and
compare single-threaded and speculative read throughput. For a bug fix, add
a regression test that fails on the old loop and keep the fix local.

The `csv_parser_dfa_loop` CTest checks the loop against its reviewed source.
Update its fingerprint only alongside an intentional, tested DFA change.
Restore incidental edits if the request did not include changing the DFA.

## Read performance priorities

Aim for high throughput on both parallel and single-threaded reads. Evaluate
parser optimizations on the same representative inputs in both modes and
report both results. When measurements show a tradeoff, parallel throughput
takes precedence. Quantify any serial regression and look for ways to recover
it while preserving the parallel gain.

Follow the [benchmark guidance](benchmarks/AGENTS.md) when measuring parser changes.

Prefer a read path with fewer logical branches when it preserves behavior
and adds no potentially expensive work elsewhere. Count work in the helpers
and callers too, including allocations, copies, and synchronization. Keep
the simpler implementation when timings are inconclusive. Reconsider it
when representative benchmarks show a clear, repeatable regression. Use
`CSV_FORCE_INLINE` for small helpers on the per-row path.

### When the task is to simplify a path

Name the dispatch or duplicate traversal to remove before editing. In
review, show where its callers now converge and which code disappeared.
Count alternate implementations behind build flags too. One shared loop
can still specialize at compile time.

If a benchmark regresses, profile the shared path first. Keep any second
implementation in a separate experiment until the tradeoff is reviewed.
A faster fixture alone doesn't justify another way to walk the same fields.

### No fucking sandbagging

Optimize for the inputs users read. A benchmark fixture must never
determine which inputs get the fast path.

- Use the resolved dialect. For example, the SIMD scanner can use
  `parse_flag(byte) == ParseFlags::DELIMITER` for commas, tabs, pipes and
  semicolons. A literal comma check would silently penalize TSV. Keep a
  fallback only for a specific limitation, explain it and test the boundary.
- Keep classification in SIMD. Use the resolved parse flags to build the
  masks. If a vector comparison already identified a delimiter, quote, CR
  or LF, consume those bits instead of rereading each byte in a scalar
  loop. Test quoted newlines and CRLF pairs split across blocks and
  windows. Measure any remaining scalar work on representative inputs.
- Verify which path actually ran. For a delimiter change, compare the same
  records as CSV and TSV, including quoted delimiters and multiline fields.
  Report scanner and reader results separately, including slowdowns. Give
  competing readers the same work and equivalent settings.
- Keep difficult cases in the tests and the coverage report. Exercise
  observable behavior, preserve boundary checks and explain remaining
  misses. Never drop a test, exclude a file or rearrange branches just
  to raise a percentage.

### Typed conversion and benchmark scope

When a destination type is known, select its parser at binding time and
let it advance the scanner over that field. Keep eligibility local to each
selected column. An omitted column, a reordered binding or a quoted string
elsewhere in the record must not disable other scalar conversions. Preserve
the existing CSV scanner's handling of quotes, row width and record boundaries.
A whole-record specialization can supplement the field path for fully
mapped inputs when measurements justify it. Share typed conversion with
the field path, and keep the field path available on fallback. Test sparse,
reordered mappings with escaped text between scalar fields.

Before timing an optimization, verify that the actual benchmark uses it.
For typed conversion, count successful whole records and field advances by
physical column in a separate build, then time the uninstrumented build. Report
the binding, data types, workers and fallback cases alongside results.
Keep scanner-only, full-record and projected reads distinct. A regression
check that skips a path cannot establish that path's performance at scale.

## Test both input sources

Both `CSVReader` constructors use the same `ReadDriver` and `WindowParser`.
File mappings and stream buffers handle incomplete records differently.

```cpp
// MmapSource remaps from the first unread byte.
CSVReader reader("filename.csv");

// StreamSource carries unread bytes into the next buffer.
std::ifstream infile("filename.csv", std::ios::binary);
CSVReader reader(infile, format);
```

**Impact:** Bugs can exist in one path but not the other (see issue #281). Any test validating parsing behavior must test BOTH paths using Catch2 `SECTION`.

## Threading: Worker + 10MB Chunks

- Default the source-input budget to 10,000,000 bytes per parser worker. An
  explicit `CSVFormat::chunk_size()` fixes the total for the reader, including
  when the caller explicitly sets 10,000,000. Workers share each window. Keep process
  peak memory measurements separate from this budget because decoded fields,
  row metadata, and caller-retained results also use memory.
- Ordinary and bound reads use the same queue handoff and request the next
  input window on demand. The output type determines how a parser builds a record.
- Use `SingleThreadDeque` for synchronous reads and `ThreadSafeDeque` for
  background handoff, including a coordinator with one parser worker.
- Operational errors propagate explicitly as `CSVError`; exception-enabled builds also transport user exceptions via `std::exception_ptr`
- A caller can consume queued rows while the internal worker is still finishing a
  source window. Keep source exhaustion worker-owned: `eof_` is a plain internal
  flag, and consumer-side code may inspect it only after `CSVReadScheduler` joins.
  Non-consuming row lookahead must use the synchronized queue front and may drive
  `check_for_rows()`; it must not poll source exhaustion independently.
  Keep speculative-diagnostics merge and snapshot operations under the same
  synchronization so snapshots remain coherent. This narrow metadata protection
  does not make a shared `CSVReader` generally safe for concurrent user operations.
- Critical: Fields spanning chunk boundaries must not corrupt

**Testing requirement:** Use ≥500K rows to cross 10MB boundary.

For detailed file mapping, parser data flow, and component relationships, see `ARCHITECTURE.md` and `include/internal/ARCHITECTURE.md`.

When supervising a PR merge that changes library behavior or coverage reporting,
review the base and head coverage even when CI is green. Investigate material
drops and record the disposition before recommending merge. See
[Codecov merge review](CODECOV_AGENTS.md#before-recommending-merge).

## Common Pitfalls

1. **Don't assume one code path:** Mmap and stream paths are different. Always test both.
2. **Don't write tiny tests:** Need ≥500K rows to cross 10MB chunk boundary.
3. **Don't use uniform values:** Each column needs distinct values to detect corruption.
4. **Don't ignore async:** Read parser errors only after joining the worker; exception-enabled builds must transport user exceptions with `exception_ptr`.
5. **Don't change one constructor:** Likely affects both mmap and stream paths.
6. **`CSVReader` is non-copyable and move-enabled.** Prefer explicit ownership transfer (`std::move`) or `std::unique_ptr<CSVReader>` when sharing/handing off parser ownership across APIs.
7. **Prefer user-friendly API constraints.** Do not narrow template constraints unless required for correctness, safety, or a measured performance win. If an implementation already handles common standard-library containers/ranges correctly, keep those inputs accepted instead of over-constraining APIs for aesthetic purity.
8.  **Opportunistic rewrites/refactors are allowed when they are safe and justified.** Keep them separated from build-fix urgency where possible, and avoid bundling unrelated churn with compiler triage unless explicitly requested.
9. **When proposing changes that affect compile-time behavior, explain the tradeoff clearly.** Call out any impact to codegen, performance, portability, and readability before applying the change.
10. **If a build fix appears to require more than ~3 files or ~60 changed lines, pause and confirm scope first.** Provide a short justification before expanding further.
11. **`CSVReader::iterator` is intentionally single-pass.** Do not cache all `RawCSVDataPtr` chunks to make it behave like a forward iterator; that defeats bounded-memory streaming for large CSV files. Algorithms that need multi-pass access should first materialize rows into a container such as `std::vector<CSVRow>`.

Exception support is detected in `common.hpp` from compiler macros. Keep explicit-error
operations usable in both modes; guard throwing conveniences with `CSV_EXCEPTIONS_ENABLED`.
Do not introduce abort-based substitutes for recoverable CSV errors. Test both real
exception-enabled and compiler-disabled builds, including DataFrame and writing.

Define explicit failures in `csv_error.hpp` and construct library exceptions
in `csv_exceptions.hpp`. Delegate throwing APIs to the checked implementation
with `checked_call` or `checked_dataframe` where practical. Keep field
diagnostics on failure paths. Leave user exceptions, worker transport,
cleanup and rethrows with the code that owns execution.

Test failures through the public API first. Verify that the fixture reaches
the intended operation. When a real dependency failure is unsafe or hard to
reproduce, pass just that operation to an internal function as a callable.
Keep the public API and production object layout unchanged. See
[testing failure paths](tests/AGENTS.md#testing-failure-paths).

Group related test files under `tests/<feature>/` when adding a suite or splitting
a large translation unit. Keep fixtures used only by that group beside its tests.
See [test organization](tests/AGENTS.md#test-organization) for the pattern.

### Rules for Coding
Keep `CSVError` lightweight: it is created and cleared throughout ordinary reading,
writing, and DataFrame operations. Success and explicitly borrowed static messages
must not allocate. Own runtime messages (including `exception::what()`); never infer
static lifetime from a pointer or array type. Keep formatting and dynamic allocation
on failure paths, and preserve copy/move lifetimes when changing diagnostic storage.

Keep `include/external/classify_scalar.hpp` identical to its pinned upstream source. Fix it in `vincentlaucsb/classify_scalar`, then use `python tools/sync_classify_scalar.py --ref <tag-or-commit>` and `--check`; do not patch the vendored copy. See `include/external/README.md` for the release/sync workflow.

1. **Use compatibility macros defined in `common.hpp`** for cross-compiler or cross-standard concerns. If it doesn't exist, consider creating one.
2. **Compatibility macros defined in `common.hpp` MUST be referenced only after including `common.hpp`** to ensure correctness.
3. **Prefer compile time control flow and assertions where possible**. For example, if a branch may be safely written with `if constexpr`, then use the `IF_CONSTEXPR` macro (from `common.hpp`) to ensure C++11 compatibility while ensuring optimal control flow for C++17 and later users.
   1. **If this causes compiler warnings, always silence the compiler. Do not revert to unnecessary runtime flow.**
4. **Use descriptive variable names.** Reserve single-letter variable names for indices such as `i` and `n`. **Prefer trailing underscore for private members** (for example `source_`, `leftover_`). When you touch code with mixed private-member naming styles, normalize the edited region toward trailing underscores instead of introducing more leading-underscore or unsuffixed names.
5. **Apply the 5/2 anti-duplication rule.**
	1. If equivalent behavior exists in 2 or more code paths and each copy is about 5+ meaningful lines, extract a shared helper.
	2. If duplication is intentionally kept, add a brief comment explaining why (for example performance, API boundary, or template constraints).
	3. For behavior-sensitive duplicated logic, keep at least one regression test that exercises each path (for example mmap and stream via separate Catch2 `SECTION`s).
6. If a class has both a `.hpp` and `.cpp` file, put ordinary method definitions inside the `.cpp`. The compiler-backed generator adds `inline` to distributed definitions, including those left unstitched; keep the compiled-library sources free of distribution-only annotations. Generation requires complete frontend contexts covering every emitted source declaration. Exceptions:
   - **Templates must stay in `.hpp`** — the compiler needs the definition at instantiation time. `init_from_stream` is the standing example.
   - **Trivial one-liner accessors** may be unconditionally `inline` in the header when the call overhead is measurable and the body will never change.
   - **Consolidation:** If a `.cpp` would be under ~100 lines *and* the split causes excessive comment duplication between the two files, prefer a single `.hpp` with definitions marked `inline` (free functions and methods alike). These header definitions need unconditional `inline` for multi-translation-unit correctness. Do not consolidate just for brevity — only when duplication is the dominant cost.
7. **Prefer LF (`\n`) line endings for tracked source, test, CMake, and Markdown files.** When you touch a file with mixed line endings, normalize the edited file to LF unless there is a file-specific reason not to. Avoid introducing mixed CRLF/LF endings in the same file.
8. **Keep preprocessor directives flush left.** `#define`, `#if`, `#ifdef`, `#else`, and `#endif` should start at column 0. Code inside multi-line macros should be indented exactly as the equivalent non-macro code would be; do not add extra indentation just because it lives inside a macro body.
9. **Share constructor initialization.** Put common defaults on member
   declarations and use initializer lists for constructor-specific values.
   Prefer C++11 delegating constructors when overloads repeat setup.
   Keep explicit initializers in base and member declaration order, which
   is the order C++ uses. This keeps GCC/Clang `-Wreorder` clean and makes
   initialization dependencies clear.
10. **Name classes after their responsibilities.** Reconsider names with
    more than three nouns, repeated namespace prefixes or details like
    `Base`, `Impl` and the `I` prefix. Check whether the class has too
    many jobs before abbreviating its name. Prefer composition when
    inheritance serves mainly to reuse implementation.

    Use `csv::internals` directly for unambiguous names such as
    `MmapSource` in `include/internal/source/`. Keep nested namespaces
    where they distinguish roles, as in `csv::internals::speculative`.
    Limit namespace changes to the code under review.
11. **Do not accidentally pass large objects by value.** Use `const&` for observation, `&` for mutation, and `&&` / by-value-with-an-explicit-`std::move` for ownership transfer. If passing a large object by value is intentional, make the consuming semantics obvious at the call site or add a brief comment.
12. **Choose iterator ownership to match the exposed value.** `CSVReader`, `DataFrameRow`, and `DataFrameColumn` retain cached proxies. `CSVRow` field iterators deliberately return short-lived `CSVField` values with independent lazy conversion caches; never introduce chunk-owned field-wrapper caches to preserve references. They capture the row span and retain its chunk, without retaining a pointer to a reusable `CSVRow`. Their legacy category is input, while C++20 iterator concepts support random access and standard reverse adaptors. Keep the small value-returning reverse iterator for C++11-17 compatibility. `CSVField` queries and ordinary conversions are logically const: only derived type/value caches are mutable; reads preserve text and interpretation. Explicit custom decimal interpretation stays non-const. See `docs/source/row_iterators.md` for lifetime and migration details.
13. **Remove unused functions.** Delete internal functions once you verify
    that no supported configuration uses them in production. If only a
    test calls a library helper, remove the helper and cover the relevant
    behavior through the public API. Keep test utilities in `tests/`.
    **Check macro guards on both definitions and callers.** A GCC build
    can miss a compatibility call guarded by `_MSC_VER`. Check the relevant
    compilers, platforms, C++ standards and feature flags before acting on
    a warning. Include template instantiations, overloads, callbacks and
    macro expansions in the search. Preserve public APIs that downstream
    code can call. The [local Cppcheck target](README.md#reviewing-unused-functions-locally)
    can suggest candidates. A warning alone never justifies deletion.

### Rules for Comments
When writing or revising prose comments, aim for about 70 characters of
text per line, excluding indentation and comment markers. Fill short
lines within a paragraph when it reads naturally. Preserve paragraph
breaks, lists, Doxygen structure, code examples, URLs, and intentional
formatting. Avoid reflowing unrelated comments.

1. **Always update or remove incorrect comments.**
2. **Don't reference internal functions in public API comments.** Public API docs should describe user-visible behavior and contracts; internal helper/function details belong in internal docs.
3. **Avoid meaningless @param and @return descriptions.** Do not add comments that could trivially be inferred by the function's name or other existing comments. When editing a function, remove any @param/@return descriptions that merely restate the function name or signature.
4. **Don't delete or simplify comments** unless allowed by other rules in this section. Comments in this codebase frequently encode concurrency invariants, non-obvious design decisions, and hard-won bug context that cannot be recovered from the code alone.
5. **Public API docs belong on declarations in `.hpp` files.** When a class has both a header and implementation file, put user-facing/Doxygen documentation on the declaration in the header. Keep the `.cpp` focused on implementation notes, concurrency invariants, performance rationale, and bug-history comments.
