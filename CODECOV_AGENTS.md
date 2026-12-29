# Codecov Agent Notes

Use these notes when reviewing coverage with Codecov. This is internal
AI-agent workflow guidance, not public project documentation.

## API Version

These instructions reference the **Codecov API v2**.

Base URL used here:

```text
https://api.codecov.io/api/v2/
```

If Codecov introduces a v3 API or changes v2 response shapes, verify the
current API docs before reusing these endpoints.

## Before recommending merge

The project and patch statuses are informational. For a PR affecting the
library or its coverage reporting, compare reports for the PR head and its
comparison base. Verify both SHAs and the relevant C++ or Python uploads.
A missing upload or a stale report leaves coverage unverified.

Investigate a material project drop, a newly introduced module with many
misses, or an uncovered high-consequence behavior even when the overall
percentage barely moves. Record the base and head percentages, the files
driving the change, and a representative missed behavior in the PR review
or merge summary. Distinguish changes in measured scope from lost tests.
Check that CI actually selects the tests cited as evidence.

Resolve meaningful gaps with a behavioral test or identify existing coverage
in another configuration. Surface any remaining material risk to the
maintainer before recommending merge. Keep the review proportional to the
risk and avoid artificial failure injection for private guards.

## Coverage Review Workflow

Prefer the Codecov API over screenshots or visual inspection.

1. Query the branch-aware directory rollup first.

   Example:

   ```text
   https://api.codecov.io/api/v2/github/{owner}/repos/{repo}/report/tree?branch={branch}&path={path}&depth=2
   ```

2. Drill into specific file reports for low-coverage or high-risk files.

   Example:

   ```text
   https://api.codecov.io/api/v2/github/{owner}/repos/{repo}/file_report/{url_encoded_path}?branch={branch}
   ```

3. Record the `commit_sha` from file reports.

   Codecov may lag behind the local workspace or the latest pushed branch tip.
   Do not assume Codecov line data includes unpushed or very recent local edits.

4. Map Codecov line states back to local source before recommending tests.

   The file report `line_coverage` entries are shaped like:

   ```text
   [line_number, state]
   ```

   In the v2 responses observed for this repo:

   - `0` means covered
   - `1` means missed
   - `2` means partial

5. Classify uncovered lines before proposing work.

   Useful categories:

   - meaningful behavioral paths
   - public API error paths
   - private defensive guards
   - debug-only assertions
   - template/generated/noise lines

   For a missed failure path, check whether an existing file or stream
   fixture can reach the operation before recommending a stub. See
   [testing failure paths](tests/AGENTS.md#testing-failure-paths).

6. Do not chase 100% coverage mechanically.

   Recommend new tests only when they improve release confidence, protect a
   non-obvious invariant, or cover a realistic user-visible behavior.

