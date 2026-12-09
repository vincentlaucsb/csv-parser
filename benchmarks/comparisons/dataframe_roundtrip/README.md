# DataFrame round-trip with rapidcsv

Both libraries load the input and the round-trip workloads edit two columns before saving. csv-parser writes through `CSVWriter` and rapidcsv uses `rapidcsv::Document::Save()`. These runs use a single thread.

From the repository root in PowerShell, use the [standalone build and generated fixture](../../README.md).

```powershell
$file = "build/benchmarks/data/bench_8col_quoted_500000_rows_standard.csv"
cmake --build build/benchmarks --config Release --target dataframe_rapidcsv_roundtrip_bench
& build/benchmarks/Release/dataframe_rapidcsv_roundtrip_bench.exe --benchmark_format=json $file
```

## 500K Rows

Median real time, lower is better.

| Dataset | csv-parser load | rapidcsv load | csv-parser load+save | rapidcsv load+save |
| --- | ---: | ---: | ---: | ---: |
| clean | 156.7 ms | 244.7 ms | 310.5 ms | 683.0 ms |
| quoted | 211.6 ms | 330.1 ms | 409.8 ms | 890.5 ms |
| multiline | 220.4 ms | 325.2 ms | 412.7 ms | 905.8 ms |

## 5M Rows

Median real time, lower is better.

| Dataset | csv-parser load | rapidcsv load | csv-parser load+save | rapidcsv load+save |
| --- | ---: | ---: | ---: | ---: |
| clean | 666.3 ms | 2,587 ms | 2,070 ms | 7,140 ms |
| quoted | 951.6 ms | 3,450 ms | 2,910 ms | 10,425 ms |
| multiline | 771.1 ms | 3,494 ms | 2,515 ms | 8,987 ms |

## Headline Ratios

Some representative median ratios:

| Workflow | Dataset | Result |
| --- | --- | ---: |
| Load | 500K clean | csv-parser 1.56x faster |
| Load+save | 500K quoted | csv-parser 2.17x faster |
| Load | 5M multiline | csv-parser 4.53x faster |
| Load+save | 5M clean | csv-parser 3.45x faster |
| Load+save | 5M quoted | csv-parser 3.58x faster |

[Raw round-trip results](results/)
