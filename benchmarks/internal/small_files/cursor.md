# Historical whole-record cursor measurements

These results describe the whole-record cursor in PR #372. See the
[field-level benchmark](field_cursor/README.md) for the current hybrid.

A binding with one destination per physical column can read each
unquoted scalar and advance to its separator in one operation.
Matching column order uses direct calls. A permutation looks up a
converter using the existing binding plan. Each destination adds one
function pointer to the plan. Both paths check separators and the row
terminator before publishing. The normal CSV scanner handles trimming,
other dialects, quotes, incomplete rows and conversion errors.
Workers use that scanner to establish their first record boundary
and to finish the slice after the first fallback. Serial reads can
retry the cursor on the next row.

## Small files

The mixed records contain signed and unsigned integers, `float`,
`double`, `long double` with exponent notation, a boolean, a UTC
timestamp, a date converted to hours, a string and a negative integer.
The first two inputs each contain 300 values. Times are median µs per
filename read with an explicit header and comma delimiter under default
scheduling. The final columns show paired throughput changes.

| Records | Bytes | Before | After | Default | Synchronous | Four workers | Chunks with four |
|---|---:|---:|---:|---:|---:|---:|---:|
| 30 mixed | 2,325 | 43.8 | 39.3 | +10.4% | +11.6%\* | +2.4%\* | 0 |
| 100 integer triples | 1,202 | 43.8 | 38.1 | +13.3% | +10.3% | +9.7% | 0 |
| 1,000 integer triples | 14,903 | 106.7 | 68.9 | +46.6% | +39.1% | +26.6% | 0 |
| 3,000 mixed | 266,834 | 1,018.2 | 668.2 | +55.8% | +47.8% | +23.6% | 3 |
| 9,000 mixed | 815,834 | 5,210.4 | 3,421.8 | +53.3% | +111.5% | +27.1% | 7 |
| 20,000 integer triples | 368,904 | 1,686.4 | 1,030.4 | +64.2% | +70.3% | +24.3% | 3 |
| 20,000 reversed triples | 368,904 | 2,792.3 | 1,085.8 | +147.0% | +147.1% | +18.2% | 3 |
| 40,000 integer triples | 768,905 | 5,720.2 | 3,756.1 | +55.0% | +171.3% | +23.1% | 7 |

The four-worker cases use a 512,000-byte budget and zero speculation
threshold. Zero chunks means the reader used the queued path without
dividing work across workers. The largest inputs exceed the 500,000-byte
preview, where the earlier ordered batch optimization stopped applying.

Default stream throughput improved 16.9%, 60.9% and 48.0% for the
three mixed inputs. With format guessing, default filename throughput
changed by +1.2%\*, +36.2% and +46.3% respectively. The tiny mixed
result with guessing was inconclusive.

The first implementation (`89a390e4`) handled matching order only.
The reversed input then lost 7.5% by default and 10.2% with four
workers. Using the cached mapping for complete permutations recovered
both losses. The baseline already optimized matching order in a complete
preview, which explains the larger relative gain for reversed columns.

## Large mixed file

The 500,000-row input has 5 million values and 51,972,368 bytes.
All four-worker reads processed six speculative chunks with the
automatic budget and zero speculation threshold. Times are ms per
complete vector with the same explicit format.

| Source | One worker before → after | Throughput | Four workers before → after | Throughput |
|---|---:|---:|---:|---:|
| Filename | 209.9 → 92.5 | +126.5% | 124.7 → 72.6 | +69.3% |
| Stream | 282.4 → 152.1 | +89.9% | 195.9 → 148.7 | +32.3% |

These results apply to dense typed reads. Ordinary CSVRow reads
still discover field boundaries before the caller requests a type.

## Ordinary-row regression checks

We also compared the full PR against its base (`3842813f`) with
[the standard eight-column inputs](coordinator.md#method-and-reproduction).
The [first run](results/cursor_regression.json) and
[repeat](results/cursor_regression_repeat.json) each used six pairs
after warmup for 1, 4 and 12 workers. Counts matched at 500,000 and
5 million rows. Ordered checksums matched at 500,000 rows. The
parallel counts used speculative chunks on all three profiles.

Three of the 27 throughput changes held across both runs and orders.
The clean 500K count gained 2.1% synchronously, the quoted 500K
checksum gained 2.7% at four workers and the multiline 5M count
gained 2.1% at twelve. No slowdown held across both orders and runs.
The largest negative median was −4.0% for the 500K quoted count at
twelve workers. These checks use the ordinary reader and cannot
attribute changes to typed conversion.

## Samples

| Case | Matching order only | With permutations |
|---|---|---|
| Integer triples | [Run 1](results/cursor_vector.json), [run 2](results/cursor_vector_repeat.json) | [Run 1](results/mapped_vector.json), [run 2](results/mapped_vector_repeat.json) |
| Mixed | [Run 1](results/cursor_mixed.json), [run 2](results/cursor_mixed_repeat.json) | [Run 1](results/mapped_mixed.json), [run 2](results/mapped_mixed_repeat.json) |
| Large mixed | [Run 1](results/cursor_large.json), [run 2](results/cursor_large_repeat.json) | [Run 1](results/mapped_large.json), [run 2](results/mapped_large_repeat.json) |

## Method and reproduction

Compare `cea72fc7` with `2b1716e7` on Windows 11 build 26300, Core i5-12400,
MSVC 19.51 x64 Release, C++20, AVX2, `/O2 /Ob2 /MD /EHsc`, warm cache.
Each timed read opens the file, constructs the reader, resolves the
header, collects into a new vector and closes the reader. Vector checks
and destruction follow the timer. The harness checks each member against
the row number and verifies ordered digests and counts before timing.

Two runs alternate the first build in every pair and shuffle cases.
Small inputs have 16 pairs per run after calibration. The large input
has six pairs per run after warmup. Throughput changes are medians of
`100 × (baseline time / candidate time − 1)` over equal-work pairs.
An asterisk marks a direction change across runs or execution orders.

Run in PowerShell from the repository root using fresh build directories.

```powershell
$case = 'benchmarks/internal/small_files'
git worktree add --detach build/ordered-ref cea72fc7
Copy-Item "$case/read.cpp" "build/ordered-ref/$case/"
New-Item -ItemType Directory -Force build/small
foreach ($name in 'ordered','mapped') {
    $src = if ($name -eq 'ordered') { 'build/ordered-ref' } else { '.' }
    cmake -S "$src/benchmarks" -B "build/bench-$name" -DCSV_BENCH_SMOKE_ONLY=ON "-DCMAKE_CXX_FLAGS=/EHsc /MP4"
    cmake --build "build/bench-$name" --config Release --target csv_parser_small_files
    Copy-Item "build/bench-$name/Release/csv_parser_small_files.exe" "build/small/$name.exe"
}
foreach ($seed in 376,1220) {
    $suffix = if ($seed -eq 376) { '' } else { '_repeat' }
    foreach ($mode in 'vector','mixed') {
        python "$case/run.py" "mapped_$mode$suffix" mapped --baseline ordered "--$mode" --rounds 16 --ms 12 --seed $seed
    }
    python "$case/run.py" "mapped_large$suffix" mapped --baseline ordered --mixed --large --rounds 6 --seed $seed
}
python "$case/summarize.py" mapped_vector mapped_mixed mapped_large
```

For the ordinary-row checks, use the standard fixtures and the
[internal benchmark builds](preview.md#reproduction). Build
`3842813f` as `build/reg-base` and `2b1716e7` as `build/reg-head`.

```powershell
$data = 'build/benchmarks/data'
python "$case/regression.py" cursor_regression $data 1220 base head
python "$case/regression.py" cursor_regression_repeat $data 376 base head
python "$case/regression.py" cursor_regression cursor_regression_repeat
```
