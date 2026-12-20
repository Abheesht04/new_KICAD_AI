[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$ProjectRoot,
    [string]$CandidateDirectory,
    [string]$CopperExecutable,
    [string]$KiCadCli = "C:\Program Files\KiCad\9.0\bin\kicad-cli.exe",
    [string]$CMakeExecutable = "cmake"
)

$ErrorActionPreference = "Stop"

function Resolve-ExecutablePath {
    param([string]$Value, [string]$Description)
    if ([string]::IsNullOrWhiteSpace($Value)) {
        throw "$Description was not supplied."
    }
    if (Test-Path -LiteralPath $Value -PathType Leaf) {
        return (Resolve-Path -LiteralPath $Value).Path
    }
    $command = Get-Command $Value -ErrorAction SilentlyContinue
    if ($null -eq $command) {
        throw "$Description not found: $Value"
    }
    return $command.Source
}

$ProjectRoot = (Resolve-Path -LiteralPath $ProjectRoot).Path
if (-not $CopperExecutable) {
    $CopperExecutable = Join-Path $PSScriptRoot "..\build-vs2026\Release\copper.exe"
}
$CopperExecutable = Resolve-ExecutablePath $CopperExecutable "Copper executable"
$KiCadCli = Resolve-ExecutablePath $KiCadCli "KiCad CLI"
$CMakeExecutable = Resolve-ExecutablePath $CMakeExecutable "CMake executable"

if (-not $CandidateDirectory) {
    $candidateRoot = Join-Path $ProjectRoot ".copper\derived\r4_candidates"
    if (-not (Test-Path -LiteralPath $candidateRoot -PathType Container)) {
        throw "R4 candidate directory not found: $candidateRoot"
    }
    $manifest = Get-ChildItem -LiteralPath $candidateRoot -Filter "generation_manifest.json" -File -Recurse |
        Sort-Object LastWriteTimeUtc -Descending |
        Select-Object -First 1
    if ($null -eq $manifest) {
        throw "No generated candidate manifest found under $candidateRoot"
    }
    $CandidateDirectory = $manifest.Directory.FullName
}
$CandidateDirectory = (Resolve-Path -LiteralPath $CandidateDirectory).Path

$stem = Split-Path -Leaf $CandidateDirectory
$required = @(
    (Join-Path $CandidateDirectory "$stem.kicad_sch"),
    (Join-Path $CandidateDirectory "$stem.kicad_pcb"),
    (Join-Path $CandidateDirectory "$stem.kicad_pro"),
    (Join-Path $CandidateDirectory "generation_manifest.json"),
    (Join-Path $CandidateDirectory ".copper\intent.json"),
    (Join-Path $CandidateDirectory ".copper\manifest.json")
)
foreach ($path in $required) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "Candidate is missing required generated artifact: $path"
    }
}

$scriptPath = Join-Path $PSScriptRoot "..\tests\run_R4_kicad_acceptance.cmake"
if (-not (Test-Path -LiteralPath $scriptPath -PathType Leaf)) {
    throw "KiCad acceptance script is missing: $scriptPath"
}
$scriptPath = (Resolve-Path -LiteralPath $scriptPath).Path

# Evidence is kept beside, not inside, the generated project so the project's
# own artifact hashes remain stable and the evidence directory is immutable.
$stamp = [DateTime]::UtcNow.ToString("yyyyMMddTHHmmssfffZ")
$evidenceDirectory = Join-Path (Split-Path -Parent $CandidateDirectory) "kicad_oracle_$stamp"
if (Test-Path -LiteralPath $evidenceDirectory) {
    throw "Evidence path already exists: $evidenceDirectory"
}

Write-Host "KiCad acceptance candidate: $CandidateDirectory"
Write-Host "Evidence directory: $evidenceDirectory"

& $CMakeExecutable `
    "-DKICAD_CLI=$KiCadCli" `
    "-DCOPPER_EXE=$CopperExecutable" `
    "-DPROJECT_DIR=$CandidateDirectory" `
    "-DEVIDENCE_DIR=$evidenceDirectory" `
    -P $scriptPath
if ($LASTEXITCODE -ne 0) {
    throw "KiCad acceptance workflow failed before evidence collection completed."
}

$summaryPath = Join-Path $evidenceDirectory "oracle_summary.json"
if (-not (Test-Path -LiteralPath $summaryPath -PathType Leaf)) {
    throw "Acceptance script completed without oracle_summary.json"
}
$summary = Get-Content -LiteralPath $summaryPath -Raw | ConvertFrom-Json
Write-Host ""
Write-Host "KiCad $($summary.kicad_version) evidence captured."
Write-Host ("ERC: {0}; errors={1}; warnings={2}" -f $summary.erc.status, $summary.erc.errors, $summary.erc.warnings)
Write-Host ("DRC: {0}; errors={1}; warnings={2}; unconnected={3}" -f $summary.drc.status, $summary.drc.errors, $summary.drc.warnings, $summary.drc.unconnected_items)
Write-Host ("Copper schematic/PCB parity: {0}" -f $summary.copper_semantic_parity)
Write-Host "The workflow exit code indicates reports were collected; it does not imply ERC/DRC PASS."
Write-Host "Evidence: $evidenceDirectory"
