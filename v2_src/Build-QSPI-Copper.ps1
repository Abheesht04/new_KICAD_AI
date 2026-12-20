$ErrorActionPreference = 'Stop'

# Direct structured-input benchmark for Copper's R3 -> catalogue -> MNA -> KiCad path.
# No NLP, Manus, Qwen, network access, or source-tree edits are used.

$src = 'D:\cJSON-master\Copper_Prototype_Connection_Pass\v2_src'
$exe = Join-Path $src 'build-vs2026\Release\copper.exe'
$project = 'D:\Copper_User_Projects\rp2040_qspi_flash_module'

$contextPath = Join-Path $project '.copper\derived\qspi_asset_context.json'
$symbolRoot = Join-Path $project '.copper\kicad\symbols'
$footprintRoot = Join-Path $project '.copper\kicad\footprints'
$intentDir = Join-Path $project '.copper\intents'
$catalogueDir = Join-Path $project '.copper\catalogues'
$reportDir = Join-Path $project '.copper\reports'

foreach ($path in @($exe, $project, $contextPath, $symbolRoot, $footprintRoot)) {
    if (-not (Test-Path -LiteralPath $path)) {
        throw "Required Copper/QSPI input is missing: $path"
    }
}

New-Item -ItemType Directory -Force -Path $intentDir, $catalogueDir, $reportDir | Out-Null
$context = Get-Content -LiteralPath $contextPath -Raw | ConvertFrom-Json

$flashSymbol = 'RP2040_minimal-rescue:W25Q128JVS-Memory_Flash'
$flashFootprint = 'Package_SO:SOIC-8_5.23x5.23mm_P1.27mm'
$hostSymbol = 'Connector_Generic:Conn_02x18_Odd_Even'
$hostFootprint = 'Connector_PinHeader_2.54mm:PinHeader_2x18_P2.54mm_Vertical'
$connectorSymbol = 'Connector_Generic:Conn_01x02'
$connectorFootprint = 'Connector_PinHeader_2.54mm:PinHeader_1x02_P2.54mm_Vertical'
$capacitorSymbol = 'Device:C'
$capacitorFootprint = 'Capacitor_SMD:C_0402_1005Metric'
$resistorSymbol = 'Device:R'
$resistorFootprint = 'Resistor_SMD:R_0402_1005Metric'

function Get-ContextAsset {
    param([object[]]$Items, [string]$Id, [string]$Kind)
    $found = @($Items | Where-Object { $_.id -eq $Id })
    if ($found.Count -ne 1) {
        throw "Expected exactly one $Kind asset '$Id' in the saved QSPI asset context; found $($found.Count)."
    }
    return $found[0]
}

function Resolve-SymbolPin {
    param([string]$SymbolId, [int]$Ordinal)
    $symbol = Get-ContextAsset -Items @($context.symbols) -Id $SymbolId -Kind 'symbol'
    $found = @($symbol.pins | Where-Object { [int]$_.number -eq $Ordinal })
    if ($found.Count -ne 1) {
        throw "Symbol '$SymbolId' does not have exactly one pin numbered $Ordinal."
    }
    return [string]$found[0].number
}

function New-CataloguePart {
    param(
        [string]$PartId,
        [string]$Kind,
        [string]$Description,
        [string]$Package,
        [string]$SymbolId,
        [string]$FootprintId,
        [string]$ModelId = '',
        [string]$Manufacturer = '',
        [string]$Mpn = ''
    )

    $symbol = Get-ContextAsset -Items @($context.symbols) -Id $SymbolId -Kind 'symbol'
    $footprint = Get-ContextAsset -Items @($context.footprints) -Id $FootprintId -Kind 'footprint'
    $pins = @($symbol.pins)
    $pads = @($footprint.pads)

    if ($pins.Count -eq 0 -or $pads.Count -eq 0 -or $pins.Count -ne $pads.Count) {
        throw "Pin/pad count mismatch for '$PartId': symbol pins=$($pins.Count), footprint pads=$($pads.Count)."
    }

    $pinNumbers = @($pins | ForEach-Object { [string]$_.number })
    $padNumbers = @($pads | ForEach-Object { [string]$_.number })
    if (@($pinNumbers | Sort-Object -Unique).Count -ne $pinNumbers.Count) {
        throw "Duplicate symbol pin numbers in '$SymbolId'."
    }
    if (@($padNumbers | Sort-Object -Unique).Count -ne $padNumbers.Count) {
        throw "Duplicate footprint pad numbers in '$FootprintId'."
    }

    $pinLines = New-Object System.Collections.Generic.List[string]
    $usedPads = New-Object System.Collections.Generic.List[string]
    foreach ($pin in $pins) {
        $pinOrdinal = [int]$pin.number
        $matches = @($pads | Where-Object { [int]$_.number -eq $pinOrdinal })
        if ($matches.Count -ne 1) {
            throw "No unique same-number footprint pad for $PartId symbol pin '$($pin.number)'."
        }
        $padNumber = [string]$matches[0].number
        if ($usedPads.Contains($padNumber)) {
            throw "Footprint pad '$padNumber' was mapped more than once for '$PartId'."
        }
        $usedPads.Add($padNumber)
        $logicalName = 'pin_' + $pinOrdinal
        $pinLines.Add(('      (pin "{0}" "{1}" "{2}")' -f $logicalName, [string]$pin.number, $padNumber))
    }
    if ($usedPads.Count -ne $pads.Count) {
        throw "Not every footprint pad is mapped for '$PartId'."
    }

    $lines = New-Object System.Collections.Generic.List[string]
    $lines.Add('  (part')
    $lines.Add(('    (id "{0}")' -f $PartId))
    $lines.Add(('    (kind {0})' -f $Kind))
    if ($Manufacturer) { $lines.Add(('    (manufacturer "{0}")' -f $Manufacturer.Replace('\', '\\').Replace('"', '\"'))) }
    if ($Mpn) { $lines.Add(('    (mpn "{0}")' -f $Mpn.Replace('\', '\\').Replace('"', '\"'))) }
    $lines.Add(('    (package "{0}")' -f $Package.Replace('\', '\\').Replace('"', '\"')))
    $lines.Add(('    (description "{0}")' -f $Description.Replace('\', '\\').Replace('"', '\"')))
    $lines.Add(('    (symbol "{0}")' -f $SymbolId))
    $lines.Add(('    (footprint "{0}")' -f $FootprintId))
    if ($ModelId) { $lines.Add(('    (model "{0}")' -f $ModelId)) }
    $lines.Add('    (pins')
    foreach ($pinLine in $pinLines) { $lines.Add($pinLine) }
    $lines.Add('    ))')
    return ($lines -join [Environment]::NewLine)
}

# Generate catalogue pin/pad maps from Copper's own extracted local KiCad asset context.
$partBlocks = @(
    (New-CataloguePart -PartId 'w25q128jvs_soic8' -Kind 'U' -Description 'W25Q128JVS serial flash; identity and electrical qualification remain unverified.' -Package 'SOIC-8' -SymbolId $flashSymbol -FootprintId $flashFootprint -Manufacturer 'Winbond' -Mpn 'W25Q128JVS'),
    (New-CataloguePart -PartId 'capacitor_100nf_0402' -Kind 'C' -Description '100 nF 0402 decoupling capacitor; value supplied by design intent.' -Package '0402' -SymbolId $capacitorSymbol -FootprintId $capacitorFootprint),
    (New-CataloguePart -PartId 'capacitor_1uf_0402' -Kind 'C' -Description '1 uF 0402 decoupling capacitor; value supplied by design intent.' -Package '0402' -SymbolId $capacitorSymbol -FootprintId $capacitorFootprint),
    (New-CataloguePart -PartId 'resistor_10k_0402' -Kind 'R' -Description '10 kohm 0402 chip resistor; value supplied by design intent.' -Package '0402' -SymbolId $resistorSymbol -FootprintId $resistorFootprint),
    (New-CataloguePart -PartId 'qspi_host_header_2x18' -Kind 'J' -Description '2x18 QSPI host interface header.' -Package '2x18' -SymbolId $hostSymbol -FootprintId $hostFootprint),
    (New-CataloguePart -PartId 'qspi_power_input_2p' -Kind 'J' -Description 'External 3.3 V supply input; ideal source is an MNA boundary model only.' -Package '1x02' -SymbolId $connectorSymbol -FootprintId $connectorFootprint -ModelId 'dc_source_ideal')
)
$cataloguePath = Join-Path $catalogueDir 'qspi.parts.sx'
$catalogueText = "(copper_parts`n  (schema 1)`n" + ($partBlocks -join "`n") + "`n)`n"
[System.IO.File]::WriteAllText($cataloguePath, $catalogueText, [System.Text.UTF8Encoding]::new($false))

function New-Connection {
    param([string]$Reference, [string]$SymbolId, [int]$Ordinal, [string]$Net)
    return [ordered]@{
        reference = $Reference
        pin = (Resolve-SymbolPin -SymbolId $SymbolId -Ordinal $Ordinal)
        net = $Net
    }
}

$connections = @(
    (New-Connection 'U1' $flashSymbol 1 'CS_N'),
    (New-Connection 'U1' $flashSymbol 2 'IO1'),
    (New-Connection 'U1' $flashSymbol 3 'IO2'),
    (New-Connection 'U1' $flashSymbol 4 'GND'),
    (New-Connection 'U1' $flashSymbol 5 'IO0'),
    (New-Connection 'U1' $flashSymbol 6 'SCLK'),
    (New-Connection 'U1' $flashSymbol 7 'IO3'),
    (New-Connection 'U1' $flashSymbol 8 'VCC'),
    (New-Connection 'R1' $resistorSymbol 1 'CS_N'),
    (New-Connection 'R1' $resistorSymbol 2 'VCC'),
    (New-Connection 'C1' $capacitorSymbol 1 'VCC'),
    (New-Connection 'C1' $capacitorSymbol 2 'GND'),
    (New-Connection 'C2' $capacitorSymbol 1 'VCC'),
    (New-Connection 'C2' $capacitorSymbol 2 'GND'),
    (New-Connection 'J1' $hostSymbol 1 'CS_N'),
    (New-Connection 'J1' $hostSymbol 2 'IO0'),
    (New-Connection 'J1' $hostSymbol 3 'IO1'),
    (New-Connection 'J1' $hostSymbol 4 'IO2'),
    (New-Connection 'J1' $hostSymbol 5 'IO3'),
    (New-Connection 'J1' $hostSymbol 6 'SCLK'),
    (New-Connection 'J2' $connectorSymbol 1 'VCC'),
    (New-Connection 'J2' $connectorSymbol 2 'GND')
)

$noConnects = @()
for ($pinOrdinal = 7; $pinOrdinal -le 36; $pinOrdinal++) {
    $noConnects += [ordered]@{
        reference = 'J1'
        pin = (Resolve-SymbolPin -SymbolId $hostSymbol -Ordinal $pinOrdinal)
    }
}

$design = [ordered]@{
    schema = 'copper.design-intent'
    schema_version = 1
    design_id = 'rp2040_qspi_flash_module_v1'
    name = 'RP2040 QSPI flash daughterboard'
    description = 'Standalone W25Q128JVS QSPI flash module. The 2x18 host header exposes CS_N, IO0-IO3 and SCLK on pins 1-6; pins 7-36 are explicit no-connects. J2 is the external 3.3 V supply input. R1 is the CS_N pull-up; C1/C2 provide local decoupling.'
    components = @(
        [ordered]@{ reference='U1'; kind='ic'; value='W25Q128JVS'; part_id='w25q128jvs_soic8'; manufacturer='Winbond'; package='SOIC-8'; symbol_id=$flashSymbol; footprint_id=$flashFootprint },
        [ordered]@{ reference='R1'; kind='resistor'; value='10k'; part_id='resistor_10k_0402'; package='0402'; symbol_id=$resistorSymbol; footprint_id=$resistorFootprint },
        [ordered]@{ reference='C1'; kind='capacitor'; value='100nF'; part_id='capacitor_100nf_0402'; package='0402'; symbol_id=$capacitorSymbol; footprint_id=$capacitorFootprint },
        [ordered]@{ reference='C2'; kind='capacitor'; value='1uF'; part_id='capacitor_1uf_0402'; package='0402'; symbol_id=$capacitorSymbol; footprint_id=$capacitorFootprint },
        [ordered]@{ reference='J1'; kind='connector'; value='QSPI host interface 2x18'; part_id='qspi_host_header_2x18'; package='2x18'; symbol_id=$hostSymbol; footprint_id=$hostFootprint },
        [ordered]@{ reference='J2'; kind='connector'; value='3.3V'; part_id='qspi_power_input_2p'; model_id='dc_source_ideal'; package='1x02'; symbol_id=$connectorSymbol; footprint_id=$connectorFootprint }
    )
    nets = @(
        [ordered]@{ name='VCC'; net_class='Power'; purpose='power' },
        [ordered]@{ name='GND'; net_class='Power'; purpose='ground' },
        [ordered]@{ name='CS_N'; net_class='Signal'; purpose='digital' },
        [ordered]@{ name='IO0'; net_class='Signal'; purpose='digital' },
        [ordered]@{ name='IO1'; net_class='Signal'; purpose='digital' },
        [ordered]@{ name='IO2'; net_class='Signal'; purpose='digital' },
        [ordered]@{ name='IO3'; net_class='Signal'; purpose='digital' },
        [ordered]@{ name='SCLK'; net_class='Signal'; purpose='clock' }
    )
    connections = $connections
    no_connects = $noConnects
    requirements = @()
    dfm = [ordered]@{ layer_count = 2 }
}

$r3 = [ordered]@{
    schema = 'copper.r3-engineering-intent'
    schema_version = 1
    source_language = 'en'
    original_request = 'Build a two-layer standalone W25Q128JVS QSPI flash daughterboard. Use a SOIC-8 flash device, a 2x18 host header, a separate two-pin external 3.3 V supply connector, a 10 kohm CS_N pull-up, 100 nF and 1 uF decoupling capacitors. Host header pins 1-6 are CS_N, IO0, IO1, IO2, IO3 and SCLK respectively; host pins 7-36 are intentionally unconnected. The flash pin mapping is 1=CS_N, 2=IO1, 3=IO2, 4=GND, 5=IO0, 6=SCLK, 7=IO3, 8=VCC. Do not claim fabrication readiness.'
    extraction_complete = $true
    user_requested_autonomous_completion = $false
    requirements = @(
        [ordered]@{
            id = 'vcc_dc_nominal'
            quantity = 'voltage'
            subject_kind = 'net'
            subject = 'VCC'
            check = 'mna_dc'
            unit = 'V'
            minimum = 3.25
            maximum = 3.35
        }
    )
    assumptions = @(
        [ordered]@{
            id = 'external_3v3_source_boundary'
            statement = 'J2 is an external 3.3 V input connector. Its ideal voltage-source model is used only as an MNA boundary condition; it is not an on-board regulator and is not a physical power supply.'
            value = '3.3V'
            unit = 'V'
            rationale = 'Copper needs an electrical boundary condition to evaluate the VCC net; the board itself only contains the passive connector.'
            state = 'proposed'
            required_to_proceed = $false
        }
    )
    constraints = @(
        [ordered]@{
            id = 'board_layer_count'
            kind = 'layer_count'
            subject = 'board'
            value = '2'
            unit = 'count'
            mandatory = $true
        }
    )
    clarifications = @()
    design = $design
}

$r3Path = Join-Path $intentDir 'design.r3.json'
$configPath = Join-Path $project '.copper\build.json'
$config = [ordered]@{
    schema = 'copper.build-config'
    schema_version = 1
    r3_intent = '.copper/intents/design.r3.json'
    board = [ordered]@{ width_nm = 55000000; height_nm = 20000000; maximum_components = 64 }
    catalogues = @(
        [ordered]@{ path='.copper/catalogues/qspi.parts.sx'; source='user'; name='qspi-project'; priority=200 }
    )
    assets = [ordered]@{
        symbol_root = '.copper/kicad/symbols'
        footprint_root = '.copper/kicad/footprints'
    }
    models = @(
        [ordered]@{ model_id='dc_source_ideal'; element='voltage_source'; pins=@('1','2'); use_intent_value=$true }
    )
    require_verified_identity = $false
}

$json = ConvertTo-Json -InputObject $r3 -Depth 50
[System.IO.File]::WriteAllText($r3Path, $json, [System.Text.UTF8Encoding]::new($false))
$configJson = ConvertTo-Json -InputObject $config -Depth 30
[System.IO.File]::WriteAllText($configPath, $configJson, [System.Text.UTF8Encoding]::new($false))

# Re-read the authored inputs and enforce basic invariants before invoking Copper.
$saved = Get-Content -LiteralPath $r3Path -Raw | ConvertFrom-Json
if ($saved.schema -ne 'copper.r3-engineering-intent' -or $saved.design.schema -ne 'copper.design-intent') {
    throw 'R3/design schema envelope did not survive serialization.'
}
if (@($saved.design.components).Count -ne 6 -or @($saved.design.nets).Count -ne 8 -or @($saved.design.connections).Count -ne 22 -or @($saved.design.no_connects).Count -ne 30) {
    throw 'Unexpected QSPI topology counts after serialization.'
}

Write-Host "`n========== GENERATED QSPI INPUTS ==========" -ForegroundColor Cyan
Write-Host "R3 intent : $r3Path"
Write-Host "Catalogue : $cataloguePath"
Write-Host "Build cfg : $configPath"
Write-Host "Components: $(@($saved.design.components).Count)"
Write-Host "Nets      : $(@($saved.design.nets).Count)"
Write-Host "Connections: $(@($saved.design.connections).Count)"
Write-Host "No-connects: $(@($saved.design.no_connects).Count)"
Write-Host 'Asset maps: generated by exact symbol pin number -> same-number footprint pad from qspi_asset_context.json'

Write-Host "`n========== CATALOGUE VALIDATION ==========" -ForegroundColor Cyan
$catalogueOutput = & $exe catalogue validate $cataloguePath --symbols-root $symbolRoot --footprints-root $footprintRoot 2>&1
$catalogueExit = $LASTEXITCODE
$catalogueOutput | Out-Host
if ($catalogueExit -ne 0) {
    throw "Copper catalogue validation failed with exit code $catalogueExit. Intent and catalogue files have been preserved."
}

Write-Host "`n========== COPPER R3 BUILD ==========" -ForegroundColor Cyan
$buildLog = Join-Path $reportDir 'qspi_copper_build.log'
$buildOutput = & $exe build $r3Path --project $project 2>&1
$buildExit = $LASTEXITCODE
$buildOutput | Tee-Object -FilePath $buildLog
if ($buildExit -ne 0) {
    throw "Copper build failed with exit code $buildExit. Review $buildLog; generated inputs have been preserved."
}

Write-Host "`n========== COPPER STATUS ==========" -ForegroundColor Cyan
$statusOutput = & $exe status --project $project 2>&1
$statusExit = $LASTEXITCODE
$statusOutput | Out-Host
if ($statusExit -ne 0) { throw "Copper status failed with exit code $statusExit." }

Write-Host "`n========== COPPER DEBUG ALL ==========" -ForegroundColor Cyan
$debugOutput = & $exe debug all --project $project 2>&1
$debugExit = $LASTEXITCODE
$debugOutput | Out-Host
if ($debugExit -ne 0) { throw "Copper debug all failed with exit code $debugExit." }

Write-Host "`n========== GENERATED PCB FILES ==========" -ForegroundColor Cyan
$boards = @(Get-ChildItem -LiteralPath $project -Recurse -File -Filter '*.kicad_pcb' | Where-Object { $_.FullName -notmatch '\\(build|CMakeFiles)\\' })
if ($boards.Count -eq 0) {
    Write-Warning 'Copper exited successfully but no .kicad_pcb file was found under the project.'
} else {
    $boards | Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 10 FullName, Length, LastWriteTime | Format-Table -AutoSize
}

Write-Host "`nQSPI Copper build completed. This is a generated candidate only; routing, KiCad ERC/DRC, parity, full DFM and manufacturing readiness are not asserted." -ForegroundColor Green
