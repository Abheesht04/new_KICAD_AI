param(
    [string]$CompileRoot = '',
    [switch]$OpenInKiCad
)

$ErrorActionPreference = 'Continue'
$project = 'D:\Copper_User_Projects\rp2040_qspi_flash_module'
$derivedRoot = Join-Path $project '.copper\derived'
$r3Path = Join-Path $project '.copper\intents\design.r3.json'
$cli = 'C:\Program Files\KiCad\9.0\bin\kicad-cli.exe'

foreach ($path in @($project, $derivedRoot, $r3Path, $cli)) {
    if (-not (Test-Path -LiteralPath $path)) { throw "Required path not found: $path" }
}

if ([string]::IsNullOrWhiteSpace($CompileRoot)) {
    $candidate = Get-ChildItem -LiteralPath $derivedRoot -Directory -Filter 'qspi_native_compile_R3_*' |
        Sort-Object LastWriteTime -Descending | Select-Object -First 1
    if (-not $candidate) { throw 'No R3 candidate found. Run Build-QSPI-NativePreview-R3.ps1 first.' }
    $CompileRoot = $candidate.FullName
}
if (-not (Test-Path -LiteralPath $CompileRoot -PathType Container)) { throw "Compile root not found: $CompileRoot" }

$schematics = @(Get-ChildItem -LiteralPath $CompileRoot -Recurse -File -Filter '*.kicad_sch')
$boards = @(Get-ChildItem -LiteralPath $CompileRoot -Recurse -File -Filter '*.kicad_pcb')
if ($schematics.Count -ne 1 -or $boards.Count -ne 1) {
    throw "Expected one schematic and one PCB; found schematic=$($schematics.Count), PCB=$($boards.Count)."
}
$sch = $schematics[0].FullName
$pcb = $boards[0].FullName
$oracle = Join-Path (Split-Path -Parent $sch) 'oracle'
New-Item -ItemType Directory -Force -Path $oracle | Out-Null

$r3 = Get-Content -LiteralPath $r3Path -Raw | ConvertFrom-Json
$expectedByKey = @{}
foreach ($connection in @($r3.design.connections)) {
    $key = '{0}|{1}' -f [string]$connection.reference, [string]$connection.pin
    if ($expectedByKey.ContainsKey($key)) { throw "Duplicate source R3 connection: $key" }
    $expectedByKey[$key] = [string]$connection.net
}

$schText = [IO.File]::ReadAllText($sch)
$noConnectCount = [regex]::Matches($schText, '(?m)^\s*\(no_connect\s*$').Count

Write-Host "`n========== QSPI R3 KI-CAD ORACLE ==========" -ForegroundColor Cyan
Write-Host "Compile root       : $CompileRoot"
Write-Host "Schematic          : $sch"
Write-Host "PCB                : $pcb"
Write-Host "Expected net pins  : $($expectedByKey.Count)"
Write-Host "Serialized no-connects: $noConnectCount"

$ercLog = Join-Path $oracle 'erc_original_schematic.log'
$ercReport = Join-Path $oracle 'erc_original_schematic.rpt'
& $cli sch erc --severity-all --format report --output $ercReport $sch > $ercLog 2>&1
$ercExit = $LASTEXITCODE

$netlistPath = Join-Path $oracle 'qspi_kicad_export.net'
$netlistLog = Join-Path $oracle 'netlist_export.log'
& $cli sch export netlist --format kicadxml --output $netlistPath $sch > $netlistLog 2>&1
$netlistExit = $LASTEXITCODE

$actualByKey = @{}
$netRows = @()
$pinRows = @()
$actualNodeCount = 0
$logicalNodeCount = 0
$actualNetCount = 0
$mismatchCount = 0
$parseError = ''

if ($netlistExit -eq 0 -and (Test-Path -LiteralPath $netlistPath)) {
    try {
        [xml]$xml = [IO.File]::ReadAllText($netlistPath)
        $nets = @($xml.export.nets.net)
        $actualNetCount = $nets.Count
        foreach ($net in $nets) {
            $name = [string]$net.name
            $nodes = @()
            foreach ($node in @($net.node)) {
                $ref = [string]$node.ref
                $pin = [string]$node.pin
                if ([string]::IsNullOrWhiteSpace($ref) -or [string]::IsNullOrWhiteSpace($pin)) { continue }
                $key = '{0}|{1}' -f $ref, $pin
                $actualByKey[$key] = $name
                $actualNodeCount++
                if ($name -notlike 'unconnected-*') { $logicalNodeCount++ }
                $nodes += ('{0}.{1}' -f $ref, $pin)
            }
            $netRows += [pscustomobject]@{ Net = $name; NodeCount = $nodes.Count; Nodes = ($nodes -join ', ') }
        }

        foreach ($key in ($expectedByKey.Keys | Sort-Object)) {
            $actual = if ($actualByKey.ContainsKey($key)) { [string]$actualByKey[$key] } else { '' }
            $expected = [string]$expectedByKey[$key]
            $match = -not [string]::IsNullOrWhiteSpace($actual) -and
                ($actual.TrimStart('/') -ieq $expected.TrimStart('/'))
            if (-not $match) { $mismatchCount++ }
            $parts = $key.Split('|', 2)
            $pinRows += [pscustomobject]@{
                Reference = $parts[0]; Pin = $parts[1]
                ExpectedNet = $expected; ActualNet = $actual; Match = $match
            }
        }
    }
    catch { $parseError = $_.Exception.Message }
}

$pinCsv = Join-Path $oracle 'pin_connectivity_comparison.csv'
$netCsv = Join-Path $oracle 'net_summary.csv'
$netTxt = Join-Path $oracle 'net_summary.txt'
if ($pinRows.Count -gt 0) { $pinRows | Export-Csv -LiteralPath $pinCsv -NoTypeInformation -Encoding UTF8 }
if ($netRows.Count -gt 0) {
    $netRows | Sort-Object Net | Export-Csv -LiteralPath $netCsv -NoTypeInformation -Encoding UTF8
    $netRows | Sort-Object Net | ForEach-Object { "{0} ({1}): {2}" -f $_.Net, $_.NodeCount, $_.Nodes } |
        Set-Content -LiteralPath $netTxt -Encoding UTF8
}

# PCB-only DRC checks that the PCB parses independently.
$pcbDrcLog = Join-Path $oracle 'drc_pcb_only.log'
$pcbDrcReport = Join-Path $oracle 'drc_pcb_only.rpt'
& $cli pcb drc --severity-all --format report --output $pcbDrcReport $pcb > $pcbDrcLog 2>&1
$pcbDrcExit = $LASTEXITCODE

# Once the schematic parses, run the stronger schematic-parity DRC as well.
$parityExit = -99
$parityLog = Join-Path $oracle 'drc_schematic_parity.log'
$parityReport = Join-Path $oracle 'drc_schematic_parity.rpt'
if ($netlistExit -eq 0) {
    & $cli pcb drc --severity-all --schematic-parity --format report --output $parityReport $pcb > $parityLog 2>&1
    $parityExit = $LASTEXITCODE
}
else {
    'Skipped because KiCad could not export the schematic netlist.' | Set-Content -LiteralPath $parityLog
}

Write-Host "`n========== R3 VALIDATION SUMMARY ==========" -ForegroundColor Cyan
Write-Host "Schematic ERC exit       : $ercExit"
Write-Host "Netlist export exit      : $netlistExit"
Write-Host "Netlist parse error      : $parseError"
Write-Host "KiCad net count          : $actualNetCount"
Write-Host "Total netlist nodes      : $actualNodeCount"
Write-Host "Logical connected nodes  : $logicalNodeCount"
Write-Host "Expected connected pins  : $($expectedByKey.Count)"
Write-Host "Pin-to-net mismatches    : $mismatchCount"
Write-Host "No-connect markers      : $noConnectCount (expected 30)"
Write-Host "PCB-only DRC exit        : $pcbDrcExit"
Write-Host "Schematic-parity DRC exit: $parityExit"

if ($netRows.Count -gt 0) {
    Write-Host "`n---------- NET MEMBERSHIP ----------" -ForegroundColor Yellow
    Get-Content -LiteralPath $netTxt
}
Write-Host "`nReports: $oracle"
Write-Host "Pin comparison: $pinCsv"
Write-Host "Net summary   : $netCsv"
Write-Host "ERC report    : $ercReport"
Write-Host "PCB DRC       : $pcbDrcReport"
Write-Host "Parity DRC    : $parityReport"

$connectivityPass = ($netlistExit -eq 0 -and $mismatchCount -eq 0 -and
                     $expectedByKey.Count -eq 22 -and $noConnectCount -eq 30)
if ($connectivityPass) {
    Write-Host 'Connectivity parity: PASS (KiCad netlist vs supplied R3 intent).' -ForegroundColor Green
}
else {
    Write-Warning 'Connectivity parity did not pass. Inspect pin_connectivity_comparison.csv and netlist_export.log.'
}

if ($OpenInKiCad) {
    Start-Process $pcb
    Start-Process $sch
}

Write-Host 'Note: ERC/DRC completion does not mean the un-routed board is manufacturing-ready.' -ForegroundColor Yellow
