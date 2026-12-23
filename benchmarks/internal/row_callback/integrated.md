# Integrated beta vs ordered SonicSV

[Raw measurements](integrated.csv) for the standard quoted fixture, 5,000,000
rows, 431,812,901 bytes. SHA-256 is
`3918971be12ab3bfc67a1b18529b653eeb8067fa8b5f11d982817566c46eb051`.
All eight decoded fields feed the same [profile](../../comparisons/analysis/analysis.cpp).
The parser opens and processes the file, skips the header and releases its
resources inside the timed region. Verification and process startup are excluded.
The CSV callback returns void. SonicSV uses ordered callbacks
(`parallel_unordered = false`) at revision `571ed1f81b06a09baefefe4bf45f760798dedddf`.

MSVC 19.51, x64 i5-12400, C++20, /MD /O2 /Ob2 /GS- /DNDEBUG /EHsc /arch:AVX2.
The single-worker processes used logical CPU 6. At each worker count, run
one warmup per variant (round -1), shuffle with seed 511, then reverse
the order on alternate rounds. Each cell shows median decimal MB/s
and the range of eight measured runs.

| Workers | Original beta | Compact with prefetch | Integrated | SonicSV |
|---:|---:|---:|---:|---:|
| 1 | 527 (469-606) | 539 (452-552) | 700 (535-736) | 600 (578-646) |
| 4 | 615 (541-645) | 1,002 (945-1,044) | 1,346 (1,288-1,412) | 1,461 (1,161-1,540) |
| 12 | 842 (776-890) | 1,184 (1,053-1,279) | 1,411 (1,199-1,494) | 1,848 (1,671-1,940) |

The original beta is `21e825fb` (base). The intermediate experimental
build (combo) has compact parallel batches and one-window overlap on that
baseline. Both use the old scanner. The integrated result includes all
changes in this PR. The last comparison cannot isolate the scanner alone.
SonicSV is labeled sonic in the raw file.

| Workers | Median paired gain vs beta | vs combo | vs SonicSV | Warmup peak MiB, beta / combo / integrated / SonicSV |
|---:|---:|---:|---:|---:|
| 1 | +28.2% | +30.3% | +14.8% | 14 / 14 / 15 / 416 |
| 4 | +120.4% | +32.9% | -7.6% | 61 / 63 / 76 / 434 |
| 12 | +68.5% | +16.6% | -23.7% | 168 / 269 / 277 / 471 |

Gains use the median of reference time divided by integrated time
within rounds, minus one. Peak process working set was sampled only on
warmup. The overlap trades more resident data for throughput. Integrated
throughput grew just 4.8% from four to twelve workers on this CPU.

All 108 runs passed the reference profile checks outside timing.
Separate integrated checks at each worker count matched the all-field
checksum 15971149069144593331 on this input and `0xaa191d605448819e`
on the standard 25M quoted file. Instrumenting a separate build showed
45, 93 and 97 BoltOnSIMDParser entries and zero quote-placement rejects.
The partial tail still uses the DFA. Parallel runs scheduled 22 and 8
overlapping windows respectively. The serial run used direct output.
