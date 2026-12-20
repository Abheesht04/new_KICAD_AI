param(
    [string]$SourceRoot = 'D:\cJSON-master\Copper_Prototype_Connection_Pass\v2_src',
    [string]$PatchPath = (Join-Path $PSScriptRoot 'Copper-QSPI-Schematic-Layout-Fix.patch'),
    [switch]$SkipBuild
)

$ErrorActionPreference = 'Stop'

foreach ($path in @($SourceRoot, $PatchPath)) {
    if (-not (Test-Path -LiteralPath $path)) { throw "Required path not found: $path" }
}

$required = @(
    'kicad_design_compiler.c',
    'tests\test_kicad_design_compiler.c',
    'tests\fixture_design_intent.json',
    'CMakeLists.txt'
)
foreach ($relative in $required) {
    if (-not (Test-Path -LiteralPath (Join-Path $SourceRoot $relative) -PathType Leaf)) {
        throw "Expected source file is missing: $relative"
    }
}

$git = Get-Command git -ErrorAction Stop
Write-Host "`n========== PATCH PRE-FLIGHT ==========" -ForegroundColor Cyan
& $git.Source -C $SourceRoot apply --check $PatchPath
if ($LASTEXITCODE -ne 0) {
    throw 'Patch does not apply cleanly to this source revision. No files were changed. Send the compiler source around make_schematic and no_connect for a revision-specific patch.'
}

$stamp = Get-Date -Format 'yyyyMMdd_HHmmss'
$backup = Join-Path $SourceRoot ("_backup_qspi_schematic_fix_" + $stamp)
New-Item -ItemType Directory -Force -Path $backup | Out-Null
foreach ($relative in $required) {
    $from = Join-Path $SourceRoot $relative
    $to = Join-Path $backup $relative
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $to) | Out-Null
    Copy-Item -LiteralPath $from -Destination $to
}

Write-Host "Backup: $backup"
& $git.Source -C $SourceRoot apply $PatchPath
if ($LASTEXITCODE -ne 0) {
    throw "Patch application failed. Original files are backed up at: $backup"
}
Write-Host 'Patch applied: no-connect syntax, schematic component grouping, and regression fixture.' -ForegroundColor Green

if (-not $SkipBuild) {
    $build = Join-Path $SourceRoot 'build-vs2026'
    if (-not (Test-Path -LiteralPath $build -PathType Container)) {
        throw "Build directory not found: $build. Patch is applied and backed up; configure CMake before building."
    }

    Write-Host "`n========== MSVC RELEASE BUILD ==========" -ForegroundColor Cyan
    & cmake --build $build --config Release --parallel 4
    if ($LASTEXITCODE -ne 0) { throw "Release build failed. Source backup: $backup" }

    Write-Host "`n========== RELEASE CTEST ==========" -ForegroundColor Cyan
    & ctest --test-dir $build -C Release --output-on-failure
    if ($LASTEXITCODE -ne 0) { throw "Release CTest failed. Source backup: $backup" }
}

Write-Host "`nPatch and requested build stage finished. Backup retained: $backup" -ForegroundColor Green
