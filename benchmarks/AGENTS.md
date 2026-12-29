# Parser benchmark guidance

For DFA and SIMD changes, report scanner throughput and end-to-end reader
throughput separately. Use the scanner result to assess the optimization
and the reader results to check what users gain or lose. Follow the
[read performance priorities](../AGENTS.md#read-performance-priorities)
when results conflict.

## Core scanner

- Load the fixture into memory and warm it before timing. Set the delimiter,
  quote and whitespace rules explicitly. Keep file I/O, format guessing and
  capacity estimation outside the timed region.
- Prepare the flags, scanner and counting sink before starting the timer.
  Time the production [`CSVScanner::parse_chunk`](../include/internal/parser/core.hpp)
  with a lightweight output policy that counts rows and fields. Start each
  sample from the same parser state. Verify byte consumption and counts
  after timing, accounting for the header and any unterminated final row.
- [`scan_row_widths`](../include/internal/parser/bound_row.hpp) is useful for
  an in-memory row-width benchmark. It constructs a scanner internally, so
  label that measurement as including setup.

## End-to-end reads

- Use one format per workload by default. Set the format explicitly for
  parser throughput so inference adds no timing noise. Use guessed format
  when the workload includes inference.
- Compare both formats only when the change can affect them differently,
  such as delimiter or header inference, preview sampling, or vector
  capacity estimates derived from the sample. Run them separately on the
  same input, verify the same delimiter, quoting and header interpretation,
  and report the results separately.
- Include file open, reader setup, any format inference, the requested work
  and reader teardown in the timed region.
- Compare equivalent workloads. Keep streaming and full collection separate.
  For vector collection, verify the ordered checksum and destroy the vector
  after timing. For a checksum workload, time the hashing and verify the
  resulting digest afterward.
- Compare one worker and representative parallel counts on the same fixtures.
  Check that parallel runs actually processed speculative chunks. Flag small
  inputs or oversubscribed hosts that limit scaling.

## Experimental method

Use identical fixtures and build settings for both revisions except for the
variable under test. For scanner changes, cover clean, quoted and multiline
data, including wide fields where relevant. See the [fixture guide](README.md#datasets).

Warm both builds, pair baseline and candidate runs, and balance which runs
first. Report the median of `100 × (baseline_time / candidate_time − 1)`
across equal-work pairs. Positive values mean higher throughput. Repeat
surprising results and keep the original samples. Mark results inconclusive
when the direction depends on run order or fails to repeat.

## Reporting

Record revisions, reproduction commands, CPU, OS, compiler and flags, active
SIMD backend, worker counts, format selection, fixture identity, cache state
and timing boundaries.
Keep raw paired samples, verification results and reruns with the benchmark
case. Summarize gains, regressions and uncertainty in the PR. Distinguish
correctness checks on other architectures from measured throughput.
