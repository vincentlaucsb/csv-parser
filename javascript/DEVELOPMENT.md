# Maintaining Quail CSV

The package builds independently of CMake, fastpycsv and the single-header
distribution. The [development commands](README.md#local-development) run
from this directory. The production build uses the canonical headers from
`../include` and the repository's pinned fast_float implementation. Release
artifacts include both MIT licenses. Do not check in `dist` or tarballs.

## Test the v1 API

Run `npm test` after `npm run build`. The Node tests use the public imports,
including real worker threads. Playwright runs Chromium and checks the
standalone module with Vite and Webpack. To run the same SIMD and scalar
comparisons across all three browser engines, use

```sh
npx playwright install chromium firefox webkit --only-shell
npm run test:runtimes
```

The [seeded record generator](tests/records.mjs) gives the writer, workers
and browser tests a common set of inputs. Keep failing seeds in test names.
If a generated case turns up a bug, add the smallest example you can
find alongside it. A parallel test needs to check that workers actually
returned results. A serial retry can hide a broken parallel path.

CI runs the same build on Node.js 22, 24 and 26. `npm run test:package`
installs the tarball into clean consumers and checks the exports, types,
worker reads and browser assets. Keep the [compatibility notes](docs/api.md)
and package README in sync with user-visible changes.

## Preview the documentation

Build the package first. The playground uses the same modules and
WebAssembly binaries as the npm tarball. The [web app](web-viewer/)
also needs an indexed editor build and the Playwright Chromium installation
used by the package tests. From the repository root, run

```sh
python -m pip install -r python/docs/requirements.txt
(cd javascript && node scripts/viewer.mjs)
python -m sphinx -W -b html javascript/docs docs/html/javascript
node javascript/scripts/package-viewer.mjs
node javascript/tests/docs.mjs
python javascript/scripts/preview.py
```

Open the [playground](http://127.0.0.1:4873/javascript/playground.html)
and the [viewer](http://127.0.0.1:4873/web-viewer/). Pages publishes
the docs under `/csv-parser/javascript/` and the installable app under
`/csv-parser/web-viewer/`.
The comparisons page loads the checked-in string and file reports and a local
copy of svgplot-wasm. See [benchmark instructions](benchmarks/README.md)
to refresh the report and README charts.

The viewer runs `csv::IndexedCSV` in a dedicated Web Worker. The worker
reads slices of the local file through WORKERFS and keeps edits in the
index. [TanStack Virtual](https://tanstack.com/virtual/latest/docs/api/virtualizer)
chooses which rows and columns [the grid](web-viewer/grid.js) renders.
The worker reads a little farther ahead so most scrolls can reuse cells
already in memory.

A five-million-row sheet at 38 pixels per row would be 190 million
pixels tall. [Each axis](web-viewer/scroll.js) maps the native scroll
track to a moving window of up to 4,096 measurements. Fixed cell sizes
let us reuse those measurements when you jump to a distant row.

Save assembles a Blob from unchanged file slices and rewritten rows.
Rebuild the viewer after changing the C++ editor. The viewer and its
bundled copy of `@tanstack/virtual-core` stay outside the npm package.

Rerun `package-viewer.mjs` after changing the app or rebuilding either
WebAssembly module. It assembles `docs/html/web-viewer/`, generates launcher
icons from the Quail artwork and versions the service worker cache from
the packaged files. List new runtime assets there so they're available
offline. Keep user files and edits out of the cache. Close all viewer tabs
and reopen the app to pick up an updated worker. The Chromium test visits
the site at its Pages prefix, clears the HTTP cache, disconnects the
network and checks an edited download.

## Standalone import

After TypeScript and Emscripten finish, `scripts/single.mjs` bundles the
same modules into `quail-csv/single`. The package includes the inline
binary payload once per variant and a worker script. The pool creates
Blob URLs in browsers or data URLs in Node. Disposal releases the Blob
URLs. Keep the `browser` condition before `import` in the package exports
so browser bundles get this file from `quail-csv`. Node loads separate
assets on demand. `npm test` checks worker replies and network requests
for production builds of `quail-csv` with Vite and Webpack and for a
plain browser import.

## ABI and ownership

Each `createCSV()` call owns a fresh Emscripten instance. The SIMD build uses
`-msimd128 -msse2` to select the existing SSE2 functions. The scalar build uses
`CSV_NO_SIMD`. A tiny WebAssembly validation probe selects one module before
loading. A broken asset URL or compilation failure is reported to the caller.

1. `src/index.ts` allocates a private input copy. A string reserves up to three
   bytes per UTF-16 code unit and uses `TextEncoder.encodeInto`. Byte views copy
   only their selected range. The binding skips one UTF-8 BOM at the beginning.
2. `src/bridge.cpp` calls `CSVScanner<Output>::parse_prefix` on the remaining
   bytes. A call stops at 4,096 complete rows or EOF. The next call starts at
   a record boundary. No `CSVRow`, reader queue or per-cell JS callback is used.
   The policy validates completed quote runs, checks final scanner state and
   compacts text into the consumed input prefix. The shared doubled-quote
   helper gets separate scratch space for non-overlapping SIMD copies.
   For short fields without doubled quotes, SIMD checks a full 16-byte
   block only within the current input range and masks out following fields.
3. The first eight WASM32 words give consumed input bytes,
   row count, field count, compacted text length and pointers to row widths,
   cumulative field ends, optional tags and dense doubles. Two more words give
   the double count and the validated file cut relative to this batch, or zero
   for an ordinary batch. One uint32 width
   per row supports ragged data and rows wider than 65,535 cells. Field ends
   are byte offsets relative to this batch. Only Number and Timestamp
   advance the double cursor. These tags, booleans and nulls consume no
   text. Large integers retain the original text for JS conversion.
   The typing mask is resolved before any asynchronous read. Zero keeps
   strings, one selects Papa Parse, and the remaining bits configure
   native classification with the same fast_float adapter as CMake.
   Header cells always remain text. Keep the tag order in sync across languages.
4. One fatal UTF-8 decode per batch preserves interior BOMs. ASCII offsets
   already index JavaScript strings. If the decoded length differs, a single
   non-allocating WASM call rewrites the batch's field ends in place. The SIMD
   path counts UTF-8 continuation bytes and four-byte leads in 16-byte blocks.
   Subtracting continuations from the byte count and adding four-byte leads
   gives the UTF-16 length, including surrogate pairs. Even valid combined
   text must be rejected if a field ends inside a character. In Papa Parse
   mode, date candidates and numbers
   with non-ASCII whitespace defer to JavaScript for ECMAScript semantics.
5. The reverse bridge packs widths, field ends and UTF-8 into one allocation
   per batch. The ASCII path copies directly. A non-ASCII batch uses a joined
   string, one encode and the reverse offset conversion in WASM. The scalar
   loop advances by one code point at a time, counting both bytes and UTF-16
   units. It also handles scalar reads and the SIMD tail. The C++ writer sees
   non-owning field views and a memory sink with auto-flush disabled. For
   custom dialects, a reversible byte permutation maps the two syntax bytes
   to the writer's template arguments and back, leaving CR, LF and UTF-8 intact.
   `CSVWriter` quotes and escapes fields. The bridge also protects a
   literal U+FEFF in the first field from being read as a file BOM.
6. WASM memory growth detaches old JS views. Reacquire views after calls that
   may allocate. Temporary input is freed in `finally`. The module retains
   batch vector and output capacities for reuse. Strings and Blobs take
   independent snapshots. File writes borrow the output until the stream
   closes or aborts. The instance guard prevents reentrant or overlapping use.

The internal batching limits metadata overhead. It does not bound total input,
output or JavaScript result memory. Release the instance to reclaim its high
water mark. Changes to the ABI should exercise both binaries and the installed
tarball, including errors followed by reuse.

## Worker protocol

`src/pool.ts` coordinates directly on the receiving thread. Each module worker
loads the same SIMD or scalar module through `src/engine.ts`. There is no
additional coordinator, nested worker, shared memory, C++ thread or isolation
requirement. Worker scheduling is one message per slice. The next job goes
out before the receiver decodes the current result. A FIFO of at most one
pending slice per slot bounds out-of-order storage. The calling thread owns
the header and final rows. A first-row flag keeps numeric header keys as text.

Browser workers read slices directly. In Node, `src/engine.ts` resolves
`node:worker_threads` via `process.getBuiltinModule` so the browser has
no Node-specific import to resolve. A disk-backed Node Blob cannot be
cloned. The caller reads its slices asynchronously and transfers their
ArrayBuffers. For `parseFile` the caller uses positioned reads on one
FileHandle. Short reads resume at the next unread byte. Workers never own
the descriptor. The handle closes in a finally block, including on errors.
Checking file size and mtime catches common concurrent changes without
providing a snapshot guarantee.

Node workers hold an event loop reference only during a pending request.
An early worker exit or transport failure triggers the same fallback as
in browsers. Disposing the pool during asynchronous file open prevents
that read from creating another pool. Worker errors from a speculative
start are retried at the confirmed offset before being reported.

A cut is a **byte prediction** until the earlier worker confirms it.

1. Divide the input into nearly equal ranges targeting 1.5 MB. Both neighbors
   read a 4 KiB overlap at the cut, with one byte of CRLF lookahead. Only
   the worker starting at byte zero strips a BOM.
2. The right worker calls `predict` on its overlap. The native
   `SpeculativeScanner` proposes a starting quote state. The shared
   `CSVScanner` and `parse_and_split_chunk` locate the last complete prefix
   under that assumption. A tiny output policy discards field data here.
3. The left worker scans up to the nominal cut without EOF handling. It
   passes the actual ending DFA state to `SpeculativeParseValidator` on the
   overlapping bytes. Native state comparison and repair determine the
   authoritative byte offset. If there is no complete record in the overlap,
   the last complete prefix before the cut is used. Keep CRLF together.
   Only the scanner recognizes record ends. No partial fields are decoded.
4. Restore the unfinished record's raw bytes from the original slice and
   scan through the validated end. If the next worker guessed differently,
   discard its speculative result or error and replay from the known offset.
   A record spanning a whole slice triggers geometrically larger reads until
   a cut or EOF is available. Skip any ranges consumed in that repair.
5. Each parser computes UTF-16 ends before transfer. SIMD skips conversion
   for ASCII. Transfer copies of compact bytes, widths, ends, tags and
   doubles because the worker must retain its own growable WASM memory.
   The receiver decodes in fatal mode and uses the same row construction
   as synchronous parsing. Structured cloning of completed rows is retained
   only as an internal benchmark control.

A startup or transport failure (including a 30 s unanswered job) retires
the pool and retries the input serially. Syntax, encoding and actual file
read errors propagate after start validation. `dispose()` terminates the
workers and settles pending requests. An in-flight file read can finish
serially. The async operation holds the instance guard through completion.
Memory includes retained results, reusable per-worker WASM capacity, input
slices and in-flight batch copies. Long records, dense empty fields and
serial fallback can increase memory well beyond the nominal slice budget.

## Publishing setup for maintainers

Quail CSV uses the unscoped npm name `quail-csv`.
GitHub ownership alone does not confer npm rights.

1. Confirm that `quail-csv` is still available to the publisher and enable 2FA.
   Resolve any name change in the manifest, lockfile, tests and examples before
   bootstrap. Keep `repository.url` aligned with the public GitHub repository.
2. The first push adding `javascript/package.json` builds, tests and uploads
   the `npm-package` artifact without attempting a release. Download and
   extract it or build from a clean checkout with the
   pinned SDK, `npm ci --ignore-scripts`, `npm run build`, `npm test` and
   `npm run test:package`. Inspect the exact tarball and digest. If the
   package does not exist, sign in interactively with `npm login`, verify
   `npm whoami`, then run
   `npm publish ./quail-csv-0.1.0.tgz --access public --ignore-scripts --registry=https://registry.npmjs.org/`
   with 2FA. Verify the public version. This is the manual bootstrap only.
3. Before the first automated bump, open the package settings on npmjs.com,
   choose Trusted Publisher → GitHub Actions, and set owner `vincentlaucsb`,
   repository `csv-parser` and workflow filename `javascript-publish.yml`.
   Leave the environment blank. Enable direct `npm publish`. Separate
   dist-tag management is unnecessary. No npm token or GitHub secret is needed.
4. Complete a successful automated publication within **two days** of creating
   the trust relationship. If it expires, delete the expired configuration
   and recreate it before retrying. After validating OIDC, restrict publishing
   to 2FA and disallow traditional write tokens as appropriate.

Check [npm's Trusted Publishing instructions](https://docs.npmjs.com/trusted-publishers/)
before setup. They require npm ≥11.5.1, Node ≥22.14 and GitHub-hosted runners.
CI uses Node 26 LTS and its bundled npm. Only the final publish job can request
an OIDC token. It downloads the verified artifact, checks SHA-256 and publishes
with provenance, without checking out code or running package scripts.

## Subsequent releases

Run `npm version patch --no-git-tag-version` (or choose minor or major) in
`javascript/`. Review the package manifest and lockfile together. A push to
master changing `javascript/package.json` compares the push base and tip.
The workflow checks the lockfile and skips unchanged versions. Each
version change builds both WASM targets and the single-file module, tests
the packed tarball, then uploads it before checking npm. Stable releases
advance `latest`. Prereleases such as `0.2.0-beta.1` advance `next`.
The version must increase relative to the previous manifest and registry
tags. The check skips versions already on npm. Missing packages, HTTP failures,
malformed responses and regressions fail closed. A failed authentication or
conflicting upload fails the job. Investigate the failure and rerun the
original failed workflow after correcting it. No tags or GitHub Releases
are involved.

`npm run test:node` uses simulated registry responses for release tests.
`npm run test:package` performs no publication. The other two workflows test
pull requests and master updates independently of the publish job.
