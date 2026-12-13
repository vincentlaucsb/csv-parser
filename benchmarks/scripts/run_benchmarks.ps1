param(
    [string] $BuildDir = "build/benchmarks",
    [string] $DataDir = "build/benchmarks/data",
    [string] $ResultsDir,
    [int[]] $Rows = @(500000, 5000000),
    [double[]] $TargetSizeGb = @(),
    [string[]] $Profiles = @("clean", "quoted", "multiline"),
    [ValidateSet("standard", "wide")] [string] $RowShape = "standard",
    [int] $Repetitions = 5,
    [switch] $ForceDatasets,
    [string] $Config = "Release"
)

$ErrorActionPreference = "Stop"

function Format-NativeExitCode {
    param([int] $Code)

    if ($Code -lt 0) {
        $unsigned = [uint32]([int64] $Code + 0x100000000)
    } else {
        $unsigned = [uint32] $Code
    }

    $hex = "0x{0:X8}" -f $unsigned

    if ($unsigned -eq 0xC0000374) {
        return "$Code ($hex, Windows heap corruption)"
    }

    if ($unsigned -eq 0xC0000005) {
        return "$Code ($hex, access violation)"
    }

    return "$Code ($hex)"
}

function Invoke-Native {
    param(
        [string] $FilePath,
        [string[]] $Arguments
    )

    $quotedArgs = @($FilePath) + $Arguments | ForEach-Object {
        $arg = [string] $_
        if ($arg -match '[\s"&|<>^]') {
            '"' + ($arg -replace '"', '\"') + '"'
        } else {
            $arg
        }
    }

    $command = "set ""MYOLDPATH=%PATH%""&& set Path=&& set ""PATH=!MYOLDPATH!""&& " + ($quotedArgs -join " ")
    & cmd /d /v /c $command
    if ($LASTEXITCODE -ne 0) {
        $formattedExitCode = Format-NativeExitCode $LASTEXITCODE
        throw "$FilePath failed with exit code $formattedExitCode"
    }
}

function Format-SizeLabel {
    param([double] $SizeGb)

    return $SizeGb.ToString("0.######", [System.Globalization.CultureInfo]::InvariantCulture)
}

function Resolve-BenchmarkDataPath {
    param(
        [string] $RepoRoot,
        [string] $DataDir
    )

    $trimmedDataDir = $DataDir.Trim()

    if ($trimmedDataDir -match '^[A-Za-z]:?\\?$') {
        $drive = $trimmedDataDir.Substring(0, 1).ToUpperInvariant()
        return Join-Path "${drive}:\" "csv_temp_data"
    }

    if ([System.IO.Path]::IsPathFullyQualified($trimmedDataDir)) {
        return $trimmedDataDir
    }

    return Join-Path $RepoRoot $trimmedDataDir
}

function Get-MultiPassCase {
    param([string] $Name)

    switch -Regex ($Name) {
        '^BM_csv_parser_(materialize|multi_pass)_' { return "comparisons/multi_pass" }
        '^BM_csv_parser_collect_trade_vector_8col/' { return "comparisons/native_structs" }
        '^BM_csv_parser_collect_(trade|csvrow)_'   { return "internal/native_structs" }
        '^BM_\w+_collect_trade_'                 { return "comparisons/native_structs" }
        '^BM_\w+_checksum_all_'                  { return "comparisons/all_columns_checksum" }
        '^benchmark_id/'                         { return "comparisons/vehicle_ids" }
        '^BM_csv_parser_(decoded_bytes|trade_checksum|checksum_(row|chunk))_' { return "internal/checksum" }
        default { throw "No benchmark case is configured for '$Name'." }
    }
}

function Save-MultiPassCases {
    param(
        [object] $Report,
        [string] $BenchmarkRoot,
        [string] $ProfileDir,
        [string] $FileName
    )

    $groups = $Report.benchmarks | Group-Object -Property { Get-MultiPassCase $_.name }
    foreach ($group in $groups) {
        $caseDirectory = Join-Path $BenchmarkRoot "$($group.Name)/results/$ProfileDir"
        New-Item -ItemType Directory -Force $caseDirectory | Out-Null
        $output = Join-Path $caseDirectory $FileName
        $Report.benchmarks = @($group.Group)
        $Report | ConvertTo-Json -Depth 100 | Set-Content -LiteralPath "$output.tmp" -Encoding utf8
        Move-Item -LiteralPath "$output.tmp" -Destination $output -Force
        Write-Host "Saved $output"
    }
}

$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$repoRoot = Resolve-Path (Join-Path $scriptDir "..\..")
$dataPath = Resolve-BenchmarkDataPath $repoRoot $DataDir
$buildPath = [IO.Path]::GetFullPath($BuildDir, $repoRoot.Path)
$benchRoot = Split-Path -Parent $scriptDir
if ($ResultsDir) { $resultsPath = [IO.Path]::GetFullPath($ResultsDir, $repoRoot.Path) }
$normalizedProfiles = @()
$datasetSpecs = @()

foreach ($profileValue in $Profiles) {
    foreach ($profile in ([string] $profileValue).Split(",", [System.StringSplitOptions]::RemoveEmptyEntries)) {
        $normalizedProfiles += $profile.Trim()
    }
}

if ($normalizedProfiles.Count -eq 0) {
    throw "At least one payload profile must be provided."
}

foreach ($profile in $normalizedProfiles) {
    if (($profile -ne "clean") -and ($profile -ne "quoted") -and ($profile -ne "multiline") -and ($profile -ne "realistic")) {
        throw "Unsupported profile '$profile'. Valid profiles are clean, quoted, multiline, and realistic."
    }
}

if ($PSBoundParameters.ContainsKey("Rows") -and $PSBoundParameters.ContainsKey("TargetSizeGb")) {
    throw "Specify either -Rows or -TargetSizeGb, not both."
}

if ($PSBoundParameters.ContainsKey("TargetSizeGb")) {
    foreach ($sizeGb in $TargetSizeGb) {
        if ($sizeGb -le 0) {
            throw "All -TargetSizeGb values must be greater than zero."
        }

        $formattedSize = Format-SizeLabel $sizeGb
        $sizeLabel = ($formattedSize -replace "\.", "_") + "gb_target"
        if ($RowShape -ne "standard") {
            $sizeLabel += "_$RowShape"
        }

        $datasetSpecs += [pscustomobject]@{
            Label = $sizeLabel
            DatasetToken = ($formattedSize -replace "\.", "_") + "gb_$RowShape"
            Arguments = @("--target-size-gb", $sizeGb.ToString([System.Globalization.CultureInfo]::InvariantCulture))
        }
    }
} else {
    foreach ($rowCount in $Rows) {
        $rowLabel = "${rowCount}_rows"
        if ($RowShape -ne "standard") {
            $rowLabel += "_$RowShape"
        }

        $datasetSpecs += [pscustomobject]@{
            Label = $rowLabel
            DatasetToken = "${rowCount}_rows_$RowShape"
            Arguments = @("--rows", "$rowCount")
        }
    }
}

Invoke-Native "cmake" @("-S", (Join-Path $repoRoot "benchmarks"), "-B", $buildPath, "-DCMAKE_BUILD_TYPE=$Config")
Invoke-Native "cmake" @("--build", $buildPath, "--config", $Config)

$exeDir = Join-Path $buildPath $Config
if (-not (Test-Path $exeDir)) {
    $exeDir = $buildPath
}

$targets = [ordered]@{
    csv_parser_read_bench                = "internal/read"
    csv_parser_multi_pass_bench          = "comparisons/multi_pass"
    csv_parser_fast_cpp_read_bench       = "comparisons/read"
    bound_read_bench                     = "comparisons/bound_reads"
    fast_cpp_csv_parser_read_bench       = "comparisons/read"
    fast_cpp_csv_parser_multi_pass_bench = "comparisons/multi_pass"
    glaze_csv_multi_pass_bench           = "comparisons/multi_pass"
    dataframe_rapidcsv_roundtrip_bench   = "comparisons/dataframe_roundtrip"
}

foreach ($datasetSpec in $datasetSpecs) {
    foreach ($profile in $normalizedProfiles) {
        $datasetProfile = if ($profile -eq "realistic") { "multiline" } else { $profile }
        $datasetPath = Join-Path $dataPath "bench_8col_${datasetProfile}_$($datasetSpec.DatasetToken).csv"
        $datasetArgs = @(
            (Join-Path $scriptDir "generate_8col_dataset.py"),
            $datasetPath,
            "--profile",
            $datasetProfile,
            "--row-shape",
            $RowShape
        )
        $datasetArgs += $datasetSpec.Arguments
        if ($ForceDatasets) {
            $datasetArgs += "--force"
        }
        Invoke-Native "python" $datasetArgs

        $profileDir = Join-Path $datasetSpec.Label $datasetProfile
        if ($ResultsDir) {
            $profileResultsPath = Join-Path $resultsPath $profileDir
            New-Item -ItemType Directory -Force $profileResultsPath | Out-Null
            $copy = Join-Path $profileResultsPath "benchmark_input.csv"
            Copy-Item -LiteralPath $datasetPath -Destination $copy -Force
            $datasetPath = $copy
        }

        foreach ($bench in $targets.Keys) {
            if (($datasetProfile -eq "multiline") -and (
                ($bench -eq "csv_parser_fast_cpp_read_bench") -or
                ($bench -eq "bound_read_bench") -or
                ($bench -eq "fast_cpp_csv_parser_read_bench") -or
                ($bench -eq "fast_cpp_csv_parser_multi_pass_bench")
            )) {
                Write-Host "Skipping $bench for multiline payload: fast-cpp-csv-parser does not support quoted line breaks."
                continue
            }

            $exe = Join-Path $exeDir "$bench.exe"
            if (Test-Path $exe) {
                $splitMultiPass = -not $ResultsDir -and ($bench -eq "csv_parser_multi_pass_bench")
                if (-not $ResultsDir) {
                    if ($splitMultiPass) {
                        $profileResultsPath = Join-Path $buildPath "results-staging/$profileDir"
                    } else {
                        $caseRoot = Join-Path $benchRoot $targets[$bench]
                        $profileResultsPath = Join-Path $caseRoot "results/$profileDir"
                    }
                    New-Item -ItemType Directory -Force $profileResultsPath | Out-Null
                }
                $json = Join-Path $profileResultsPath "$bench.json"
                $tmpJson = "$json.tmp"

                if (Test-Path $tmpJson) {
                    Remove-Item -LiteralPath $tmpJson
                }

                $filterArgs = @()
                if (($datasetProfile -eq "multiline") -and ($bench -eq "csv_parser_multi_pass_bench")) {
                    $filterArgs = @("--benchmark_filter=^BM_(csv_parser|rust_csv|glaze|rapidcsv)_")
                }
                & $exe `
                    @filterArgs `
                    --benchmark_format=console `
                    "--benchmark_repetitions=$Repetitions" `
                    --benchmark_report_aggregates_only=true `
                    --benchmark_display_aggregates_only=true `
                    "--benchmark_out=$tmpJson" `
                    --benchmark_out_format=json `
                    $datasetPath

                if ($LASTEXITCODE -ne 0) {
                    $formattedExitCode = Format-NativeExitCode $LASTEXITCODE
                    throw "$bench failed with exit code $formattedExitCode. Partial diagnostic JSON, if any, is at $tmpJson"
                }

                try {
                    $report = Get-Content -LiteralPath $tmpJson -Raw | ConvertFrom-Json
                } catch {
                    throw "$bench produced invalid JSON at $tmpJson"
                }

                if ($splitMultiPass) {
                    Save-MultiPassCases $report $benchRoot $profileDir "$bench.json"
                    Remove-Item -LiteralPath $tmpJson
                } else {
                    Move-Item -LiteralPath $tmpJson -Destination $json -Force
                    Write-Host "Saved $json"
                }
            }
        }
    }
}
