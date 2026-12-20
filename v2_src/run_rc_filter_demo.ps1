param(
    [Parameter(Mandatory = $true)]
    [string]$CopperExe,

    [Parameter(Mandatory = $true)]
    [string]$ProjectDir,

    [string]$SymbolsRoot = "C:\Program Files\KiCad\9.0\share\kicad\symbols",
    [string]$FootprintsRoot = "C:\Program Files\KiCad\9.0\share\kicad\footprints"
)

$ErrorActionPreference = 'Stop'

foreach ($path in @($CopperExe, $ProjectDir, $SymbolsRoot, $FootprintsRoot)) {
    if (-not (Test-Path -LiteralPath $path)) {
        throw "Required path does not exist: $path"
    }
}

$intentSource = Join-Path $PSScriptRoot 'RC_Filter_01.design-intent.json'
if (-not (Test-Path -LiteralPath $intentSource)) {
    throw "Design intent file is missing: $intentSource"
}

$intentTarget = Join-Path $ProjectDir 'RC_Filter_01.design-intent.json'
Copy-Item -LiteralPath $intentSource -Destination $intentTarget -Force

$stamp = Get-Date -Format 'yyyyMMdd_HHmmss'
$outputParent = Join-Path $ProjectDir ("native_preview_" + $stamp)
New-Item -ItemType Directory -Path $outputParent -Force | Out-Null

Write-Host "[1/4] Compile native KiCad project..."
& $CopperExe design compile `
    --intent $intentTarget `
    --out $outputParent `
    --symbols-root $SymbolsRoot `
    --footprints-root $FootprintsRoot
if ($LASTEXITCODE -ne 0) { throw "Native design compilation failed ($LASTEXITCODE)." }

$generatedDir = Join-Path $outputParent 'RC_Filter_01'
$sourceBoard = Join-Path $generatedDir 'RC_Filter_01.kicad_pcb'
$routedBoard = Join-Path $generatedDir 'RC_Filter_01_routed_FCu.kicad_pcb'
$connectivityReport = Join-Path $generatedDir 'RC_Filter_01_connectivity.json'

if (-not (Test-Path -LiteralPath $sourceBoard)) {
    throw "Compiler did not produce the expected board: $sourceBoard"
}

Write-Host "[2/4] Route F.Cu preview (0.25 mm track, 0.20 mm clearance, 0.50 mm edge)..."
& $CopperExe user route $sourceBoard `
    --out $routedBoard `
    --grid-nm 100000 `
    --trace-width-nm 250000 `
    --clearance-nm 200000 `
    --edge-clearance-nm 500000 `
    --layer F.Cu `
    --max-cells 300000
if ($LASTEXITCODE -ne 0) { throw "Routing did not complete ($LASTEXITCODE). The unrouted source board is preserved." }

Write-Host "[3/4] Structural board check..."
& $CopperExe check $routedBoard
if ($LASTEXITCODE -ne 0) { throw "Structural board check failed ($LASTEXITCODE)." }

Write-Host "[4/4] Copper connectivity check..."
& $CopperExe user connectivity $routedBoard --json $connectivityReport
if ($LASTEXITCODE -ne 0) { throw "Connectivity check failed ($LASTEXITCODE)." }

Write-Host ''
Write-Host 'RC_Filter_01 preview generated:' -ForegroundColor Green
Write-Host "  Project:     $generatedDir"
Write-Host "  Schematic:   $(Join-Path $generatedDir 'RC_Filter_01.kicad_sch')"
Write-Host "  Unrouted PCB: $sourceBoard"
Write-Host "  Routed PCB:   $routedBoard"
Write-Host "  Connectivity: $connectivityReport"
Write-Host ''
Write-Warning 'The route settings are preview assumptions, not a selected fabricator profile. Run KiCad ERC/DRC and Copper fabrication DFM before treating this as buildable.'
