$ErrorActionPreference = 'Stop'

# QSPI native compiler iteration R2.
# Preserves the original R3 electrical intent and pin/pad map.
# Uses a larger provisional board outline to move J1 clear of the previous
# right-edge violation. This is still an unrouted, non-manufacturing preview.

$src = 'D:\cJSON-master\Copper_Prototype_Connection_Pass\v2_src'
$exe = Join-Path $src 'build-vs2026\Release\copper.exe'
$project = 'D:\Copper_User_Projects\rp2040_qspi_flash_module'
$r3Path = Join-Path $project '.copper\intents\design.r3.json'
$contextPath = Join-Path $project '.copper\derived\qspi_asset_context.json'
$symbolRoot = Join-Path $project '.copper\kicad\symbols'
$footprintRoot = Join-Path $project '.copper\kicad\footprints'

foreach ($path in @($exe, $r3Path, $contextPath, $symbolRoot, $footprintRoot)) {
    if (-not (Test-Path -LiteralPath $path)) {
        throw "Required input is missing: $path"
    }
}

$r3 = Get-Content -LiteralPath $r3Path -Raw | ConvertFrom-Json
$context = Get-Content -LiteralPath $contextPath -Raw | ConvertFrom-Json

if ($r3.schema -ne 'copper.r3-engineering-intent' -or
    $r3.design.schema -ne 'copper.design-intent') {
    throw 'The saved R3/design-intent envelope is not the expected Copper schema.'
}

function Get-Asset {
    param([object[]]$Items, [string]$Id, [string]$Kind)
    $matches = @($Items | Where-Object { $_.id -eq $Id })
    if ($matches.Count -ne 1) {
        throw "Expected exactly one $Kind asset '$Id'; found $($matches.Count)."
    }
    return $matches[0]
}

# Preserve the R3 electrical pin/net assignments; convert explicit R3 no-connects
# into compiler-v1 pins with no `net` field. The compiler maps these to net 0.
$netByReferencePin = @{}
foreach ($connection in @($r3.design.connections)) {
    $key = '{0}|{1}' -f $connection.reference, $connection.pin
    if ($netByReferencePin.ContainsKey($key)) {
        throw "Duplicate connection for $key in the R3 intent."
    }
    $netByReferencePin[$key] = [string]$connection.net
}

$positions = @{
    U1 = @{ x_mm = 15.0; y_mm = 10.0; rotation_deg = 0.0 }
    R1 = @{ x_mm = 22.0; y_mm = 10.0; rotation_deg = 0.0 }
    C1 = @{ x_mm = 15.0; y_mm = 16.0; rotation_deg = 0.0 }
    C2 = @{ x_mm = 18.0; y_mm = 16.0; rotation_deg = 0.0 }
    J1 = @{ x_mm = 30.0; y_mm = 24.0; rotation_deg = 90.0 }
    J2 = @{ x_mm = 50.0; y_mm = 29.0; rotation_deg = 0.0 }
}

$compilerComponents = @()
$totalPads = 0
$totalConnectedPins = 0
$totalNoConnects = 0

foreach ($component in @($r3.design.components)) {
    $reference = [string]$component.reference
    $symbolId = [string]$component.symbol_id
    $footprintId = [string]$component.footprint_id
    if ([string]::IsNullOrWhiteSpace($symbolId) -or [string]::IsNullOrWhiteSpace($footprintId)) {
        throw "Component $reference has no explicit symbol_id or footprint_id."
    }

    $symbol = Get-Asset -Items @($context.symbols) -Id $symbolId -Kind 'symbol'
    $footprint = Get-Asset -Items @($context.footprints) -Id $footprintId -Kind 'footprint'
    $symbolPins = @($symbol.pins | Sort-Object { [int]$_.number })
    $footprintPads = @($footprint.pads)
    if ($symbolPins.Count -eq 0 -or $symbolPins.Count -ne $footprintPads.Count) {
        throw "Pin/pad count mismatch on $reference ($symbolId / $footprintId): symbol=$($symbolPins.Count), pads=$($footprintPads.Count)."
    }

    $seenPads = @{}
    $compiledPins = @()
    foreach ($pin in $symbolPins) {
        $pinNumber = [string]$pin.number
        $padMatches = @($footprintPads | Where-Object { [string]$_.number -eq $pinNumber })
        if ($padMatches.Count -ne 1) {
            throw "No exact same-number pad mapping for $reference pin $pinNumber."
        }
        if ($seenPads.ContainsKey($pinNumber)) {
            throw "Duplicate pad mapping for $reference pad $pinNumber."
        }
        $seenPads[$pinNumber] = $true

        $pinEntry = [ordered]@{
            symbol_pin = $pinNumber
            pad = [string]$padMatches[0].number
        }
        $key = '{0}|{1}' -f $reference, $pinNumber
        if ($netByReferencePin.ContainsKey($key)) {
            $pinEntry['net'] = $netByReferencePin[$key]
            $totalConnectedPins++
        } else {
            $totalNoConnects++
        }
        $compiledPins += [pscustomobject]$pinEntry
    }
    if ($seenPads.Count -ne $footprintPads.Count) {
        throw "Not every footprint pad is mapped for $reference."
    }

    $position = $positions[$reference]
    if (-not $position) { throw "No provisional compiler position supplied for $reference." }

    $compilerComponents += [pscustomobject][ordered]@{
        reference = $reference
        value = [string]$component.value
        symbol_id = $symbolId
        footprint_id = $footprintId
        pins = @($compiledPins)
        position = [ordered]@{
            x_mm = $position.x_mm
            y_mm = $position.y_mm
            rotation_deg = $position.rotation_deg
        }
    }
    $totalPads += $compiledPins.Count
}

# The native compiler v1 accepts a strict subset of the electrical design intent.
# It emits KiCad schematic/PCB candidates from explicit component assets/pin maps;
# it does not evaluate the R3 requirements or run MNA.
$compilerIntent = [ordered]@{
    schema = 'copper.design-intent'
    schema_version = 1
    project = [ordered]@{
        name = 'RP2040_QSPI_Flash_Module_Preview_R2'
        board = [ordered]@{
            width_mm = 75
            height_mm = 45
            layers = 2
        }
    }
    components = @($compilerComponents)
}

$runStamp = Get-Date -Format 'yyyyMMdd_HHmmss'
$outParent = Join-Path $project ('.copper\derived\qspi_native_compile_R2_' + $runStamp)
New-Item -ItemType Directory -Force -Path $outParent | Out-Null
$intentOut = Join-Path $outParent 'qspi_native_compiler_v1.json'
$json = ConvertTo-Json -InputObject $compilerIntent -Depth 40
[System.IO.File]::WriteAllText($intentOut, $json, [System.Text.UTF8Encoding]::new($false))

# Validate our generated compiler input before calling the executable.
$check = Get-Content -LiteralPath $intentOut -Raw | ConvertFrom-Json
if (@($check.components).Count -ne 6) { throw 'Compiler input does not contain six components.' }
if ($totalPads -ne 52 -or $totalConnectedPins -ne 22 -or $totalNoConnects -ne 30) {
    throw "Unexpected mapped totals: pads=$totalPads, connected=$totalConnectedPins, no-connects=$totalNoConnects."
}

Write-Host "`n========== DIRECT NATIVE COMPILER INPUT ==========" -ForegroundColor Cyan
Write-Host "Intent       : $intentOut"
Write-Host "Components   : $(@($check.components).Count)"
Write-Host "Mapped pads  : $totalPads"
Write-Host "Connected    : $totalConnectedPins"
Write-Host "No-connects  : $totalNoConnects"
Write-Host 'Board        : 75 x 45 mm, 2 layers (provisional)'
Write-Host 'Placement    : provisional explicit coordinates; not a legalized placement result'

Write-Host "`n========== COPPER NATIVE KI-CAD COMPILER ==========" -ForegroundColor Cyan
$buildLog = Join-Path $outParent 'native_compile.log'
$previousPreference = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
try {
    $compileOutput = & $exe design compile `
        --intent $intentOut `
        --out $outParent `
        --symbols-root $symbolRoot `
        --footprints-root $footprintRoot `
        --max-components 64 2>&1
    $compileExit = $LASTEXITCODE
    $compileOutput | Tee-Object -FilePath $buildLog
}
finally {
    $ErrorActionPreference = $previousPreference
}

if ($compileExit -ne 0) {
    throw "Native compiler failed with exit code $compileExit. See $buildLog and preserve the generated intent."
}

Write-Host "`n========== COMPILED ARTIFACTS ==========" -ForegroundColor Cyan
$projectDirs = @(Get-ChildItem -LiteralPath $outParent -Directory | Where-Object { $_.Name -ne 'logs' })
$boards = @(Get-ChildItem -LiteralPath $outParent -Recurse -File -Filter '*.kicad_pcb')
$schematics = @(Get-ChildItem -LiteralPath $outParent -Recurse -File -Filter '*.kicad_sch')
$manifests = @(Get-ChildItem -LiteralPath $outParent -Recurse -File -Filter 'generation_manifest.json')
Write-Host "PCB files       : $($boards.Count)"
Write-Host "Schematic files : $($schematics.Count)"
Write-Host "Manifest files  : $($manifests.Count)"
if ($boards.Count -gt 0) { $boards | Select-Object -First 1 -ExpandProperty FullName }
if ($manifests.Count -gt 0) {
    $manifest = Get-Content -LiteralPath $manifests[0].FullName -Raw | ConvertFrom-Json
    Write-Host "Manifest native_roundtrip: $($manifest.native_roundtrip)"
    Write-Host "Manifest kicad_oracle    : $($manifest.kicad_oracle)"
    Write-Host "Manifest manufacturing_ready: $($manifest.manufacturing_ready)"
}
Write-Host "`nR2 native compiler candidate generated. It is not routed or manufacturing-ready." -ForegroundColor Green
Write-Host "R2 output root: $outParent"
