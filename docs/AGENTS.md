# Maintaining the documentation

Read the [project writing guide](../WRITING.md) and the
[README guidance](../AGENTS.md#readme-guidance) before editing.

## Check both front doors

When a public workflow changes, open [the README](../README.md) and
[the Doxygen home page](source/Doxy.md) together. Can a newcomer find
the feature from either one? Keep the examples, defaults, lifetimes,
version requirements and links in agreement. The README should get a
reader going. Doxygen should help them find the next example and the
API contract. Give each page its own wording.

Lead with a range-based `for` over `CSVReader`. Keep borrowed callbacks
(`for_each_row`), bound columns, typed rows, direct `std::vector`
construction and bounded reads easy to find. Check editing, writing,
conversion and checked APIs too. Distinguish in-memory DataFrames from
the optional indexed editor.

## Give each guide a job

- Keep read API choices, measurements and the tuning tool together.
- Put record mappings and reflection customizations in their own guide.
  Use the ETL guide for workflows that combine operations on batches.
- Keep benchmark investigations and raw results in `benchmarks/`.
  Link to them where they answer a reader's question.
- Give a page one title. Use `# Title {#stable_id}` for a Markdown
  guide. Combining `@page` with the same heading creates a duplicate
  child in the navigation tree. Preserve published links when moving
  sections, and update links in other guides and benchmark reports.

## Check the result

Prefer Doxygen `\snippet` blocks from tests that exercise the example,
as in [the writing guide](source/csv_writing.md). Run the relevant tests
and check examples against the advertised C++ version and exception
mode. Build with `doxygen Doxyfile` from the repository root. Inspect the
rendered home page, expand the changed guides in the sidebar and follow
the links, including anchors. Check that snippets contain code and the
build added no warnings. For Quail CSV, use the
[JavaScript preview and browser checks](../javascript/DEVELOPMENT.md#preview-the-documentation).
Link the installable editor at `/csv-parser/web-viewer/` from the C++, Python
and JavaScript docs and READMEs. The Quail [viewer guide](../javascript/docs/viewer.md)
covers installation, editing and file limits.
