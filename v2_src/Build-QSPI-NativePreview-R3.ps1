$ErrorActionPreference = 'Stop'

# QSPI native compiler iteration R3.
# Preserves the user's existing R3 electrical intent and exact same-number
# symbol-pin to footprint-pad mappings. Uses explicit origin-aware placement:
# the J1 footprint origin is pad 1, not the geometric centre of the header.
# This remains a pre-routing engineering preview, not a legalized or
# manufacturing-ready PCB.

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
    $found = @($Items | Where-Object { $_.id -eq $Id })
    if ($found.Count -ne 1) {
        throw "Expected exactly one $Kind asset '$Id'; found $($found.Count)."
    }
    return $found[0]
}

$netByReferencePin = @{}
foreach ($connection in @($r3.design.connections)) {
    $key = '{0}|{1}' -f [string]$connection.reference, [string]$connection.pin
    if ($netByReferencePin.ContainsKey($key)) {
        throw "Duplicate connection for $key in the R3 intent."
    }
    $netByReferencePin[$key] = [string]$connection.net
}

# Coordinates are footprint-origin coordinates. J1 is a long 2x18 through-hole
# connector whose local pin-1 origin extends along +X after a 90-degree rotation.
# Keep its 43.18 mm pin row inside the 75 mm board instead of placing its origin
# at the board centre (which pushed its far pins past the right edge in R1).
$positions = @{
    U1 = @{ x_mm = 18.0; y_mm = 24.0; rotation_deg = 0.0 }
    R1 = @{ x_mm = 25.0; y_mm = 22.0; rotation_deg = 0.0 }
    C1 = @{ x_mm = 16.0; y_mm = 30.0; rotation_deg = 0.0 }
    C2 = @{ x_mm = 22.0; y_mm = 30.0; rotation_deg = 0.0 }
    J1 = @{ x_mm = 7.0;  y_mm = 38.0; rotation_deg = 90.0 }
    J2 = @{ x_mm = 58.0; y_mm = 28.0; rotation_deg = 0.0 }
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
        }
        else {
            $totalNoConnects++
        }
        $compiledPins += [pscustomobject]$pinEntry
    }
    if ($seenPads.Count -ne $footprintPads.Count) {
        throw "Not every footprint pad is mapped for $reference."
    }

    $position = $positions[$reference]
    if (-not $position) { throw "No R3 placement supplied for $reference." }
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

$compilerIntent = [ordered]@{
    schema = 'copper.design-intent'
    schema_version = 1
    project = [ordered]@{
        name = 'RP2040_QSPI_Flash_Module_Preview_R3'
        board = [ordered]@{ width_mm = 75; height_mm = 45; layers = 2 }
    }
    components = @($compilerComponents)
}

$runStamp = Get-Date -Format 'yyyyMMdd_HHmmss'
$outParent = Join-Path $project ('.copper\derived\qspi_native_compile_R3_' + $runStamp)
New-Item -ItemType Directory -Force -Path $outParent | Out-Null
$intentOut = Join-Path $outParent 'qspi_native_compiler_v1.json'
$json = ConvertTo-Json -InputObject $compilerIntent -Depth 40
[System.IO.File]::WriteAllText($intentOut, $json, [System.Text.UTF8Encoding]::new($false))

$check = Get-Content -LiteralPath $intentOut -Raw | ConvertFrom-Json
if (@($check.components).Count -ne 6) { throw 'Compiler input does not contain six components.' }
if ($totalPads -ne 52 -or $totalConnectedPins -ne 22 -or $totalNoConnects -ne 30) {
    throw "Unexpected mapped totals: pads=$totalPads, connected=$totalConnectedPins, no-connects=$totalNoConnects."
}

Write-Host "`n========== QSPI R3 NATIVE COMPILER INPUT ==========" -ForegroundColor Cyan
Write-Host "Intent       : $intentOut"
Write-Host "Components   : $(@($check.components).Count)"
Write-Host "Mapped pads  : $totalPads"
Write-Host "Connected    : $totalConnectedPins"
Write-Host "No-connects  : $totalNoConnects"
Write-Host 'Board        : 75 x 45 mm, 2 layers (provisional)'
Write-Host 'J1 origin    : pad 1 at (7, 38) mm, 90 degrees; 18-pin row extends along +X'
Write-Host 'Placement    : deterministic seeded positions; not yet courtyard-legalized'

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
    throw "Native compiler failed with exit code $compileExit. See $buildLog."
}

$boards = @(Get-ChildItem -LiteralPath $outParent -Recurse -File -Filter '*.kicad_pcb')
$schematics = @(Get-ChildItem -LiteralPath $outParent -Recurse -File -Filter '*.kicad_sch')
$manifests = @(Get-ChildItem -LiteralPath $outParent -Recurse -File -Filter 'generation_manifest.json')
if ($boards.Count -ne 1 -or $schematics.Count -ne 1 -or $manifests.Count -ne 1) {
    throw "Unexpected artifact counts: PCB=$($boards.Count), schematic=$($schematics.Count), manifest=$($manifests.Count)."
}

$manifest = Get-Content -LiteralPath $manifests[0].FullName -Raw | ConvertFrom-Json
Write-Host "`n========== R3 COMPILED ARTIFACTS ==========" -ForegroundColor Cyan
Write-Host "PCB             : $($boards[0].FullName)"
Write-Host "Schematic       : $($schematics[0].FullName)"
Write-Host "Manifest        : $($manifests[0].FullName)"
Write-Host "Native roundtrip: $($manifest.native_roundtrip)"
Write-Host "KiCad oracle    : $($manifest.kicad_oracle)"
Write-Host "Manufacturing ready: $($manifest.manufacturing_ready)"
Write-Host "R3 output root  : $outParent"
Write-Host 'Native project generated. KiCad validation is the next gate.' -ForegroundColor Green
