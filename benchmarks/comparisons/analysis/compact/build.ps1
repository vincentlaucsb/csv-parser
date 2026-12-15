# From an x64 Visual Studio developer shell, build each revision in its own directory.
param(
    [Parameter(Mandatory)][string]$Source,
    [Parameter(Mandatory)][string]$Build,
    [Parameter(Mandatory)][string]$ZsvInclude,
    [Parameter(Mandatory)][string]$ZsvLibrary,
    [Parameter(Mandatory)][string]$ZsvDll
)

$ErrorActionPreference = "Stop"
$src = (Resolve-Path -LiteralPath $Source).Path
cmake -S "$src/benchmarks" -B $Build -G Ninja -DCMAKE_BUILD_TYPE=Release `
    -DCSV_CXX_STANDARD=23 -DCSV_ENABLE_THREADS=ON -DCSV_FORCE_AVX2=ON `
    -DCSV_BUILD_TESTS=OFF -DCSV_BENCH_RUST_CSV=OFF -DCSV_BENCH_ZSV=ON `
    "-DZSV_INCLUDE_DIR=$ZsvInclude" "-DZSV_LIBRARY=$ZsvLibrary" `
    -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded "-DCMAKE_CXX_FLAGS_RELEASE=/O2 /Ob2 /DNDEBUG /arch:AVX2"
if ($LASTEXITCODE) { throw "CMake configuration failed" }
cmake --build $Build --target csv_parser_multi_pass_bench csv_parser_collection_bench `
    dataframe_rapidcsv_roundtrip_bench --parallel 8
if ($LASTEXITCODE) { throw "Benchmark build failed" }
Copy-Item -LiteralPath $ZsvDll -Destination $Build
cl /nologo /EHsc /std:c++latest /arch:AVX2 /O2 /MT /DNDEBUG /DCSV_ENABLE_THREADS=1 `
    "/I$src/include" "/I$src/benchmarks/shared" "/I$src/third_party/fast_float" `
    "/Fo$Build/collect.obj" "/Fe$Build/collect.exe" "$PSScriptRoot/collect.cpp" `
    "$Build/csv-parser/include/internal/csv.lib"
if ($LASTEXITCODE) { throw "Collection probe build failed" }
Copy-Item -LiteralPath "$Build/collect.exe" -Destination "$Build/access.exe"
