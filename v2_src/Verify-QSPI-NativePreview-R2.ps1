$ErrorActionPreference = 'Continue'

# KiCad oracle + connectivity audit for the newest QSPI native compiler R2 candidate.
# Important: the native schematic currently emits an extra rotation value on
# no_connect coordinates. This script preserves the original artifact and
# creates a separate diagnostic copy with ONLY that syntax defect removed,
# allowing KiCad to expose the actual netlist and any subsequent issues.

param(
    [string]$CompileRoot = ''
)

$project = 'D:\Copper_User_Projects\rp2040_qspi_flash_module'
$derivedRoot = Join-Path $project '.copper\derived'
$r3Path = Join-Path $project '.copper\intents\design.r3.json'
$cli = 'C:\Program Files\KiCad\9.0\bin\kicad-cli.exe'

foreach ($path in @($project, $derivedRoot, $r3Path, $cli)) {
    if (-not (Test-Path -LiteralPath $path)) {
        throw "Required path not found: $path"
    }
}

if ([string]::IsNullOrWhiteSpace($CompileRoot)) {
    $candidate = Get-ChildItem -LiteralPath $derivedRoot -Directory -Filter 'qspi_native_compile_R2_*' |
        Sort-Object LastWriteTime -Descending |
        Select-Object -First 1
    if (-not $candidate) {
        throw 'No R2 candidate was found. Run Build-QSPI-NativePreview-R2.ps1 first.'
    }
    $CompileRoot = $candidate.FullName
}

if (-not (Test-Path -LiteralPath $CompileRoot -PathType Container)) {
    throw "Compile root does not exist: $CompileRoot"
}

$schematics = @(Get-ChildItem -LiteralPath $CompileRoot -Recurse -File -Filter '*.kicad_sch')
$boards = @(Get-ChildItem -LiteralPath $CompileRoot -Recurse -File -Filter '*.kicad_pcb')
if ($schematics.Count -ne 1 -or $boards.Count -ne 1) {
    throw "Expected one schematic and one PCB; found schematics=$($schematics.Count), PCBs=$($boards.Count)."
}

$sch = $schematics[0].FullName
$pcb = $boards[0].FullName
$oracle = Join-Path (Split-Path -Parent $sch) 'oracle'
$diagDir = Join-Path $oracle 'diagnostic_copy'
New-Item -ItemType Directory -Force -Path $oracle, $diagDir | Out-Null

$r3 = Get-Content -LiteralPath $r3Path -Raw | ConvertFrom-Json
$expectedByKey = @{}
foreach ($connection in @($r3.design.connections)) {
    $key = '{0}|{1}' -f [string]$connection.reference, [string]$connection.pin
    if ($expectedByKey.ContainsKey($key)) {
        throw "Duplicate source R3 connection: $key"
    }
    $expectedByKey[$key] = [string]$connection.net
}

Write-Host "`n========== QSPI R2 CANDIDATE ==========" -ForegroundColor Cyan
Write-Host "Compile root : $CompileRoot"
Write-Host "Schematic   : $sch"
Write-Host "PCB         : $pcb"
Write-Host "Expected pin-to-net assignments: $($expectedByKey.Count)"

# Test the untouched original schematic first. This records whether the
# generator defect remains in this candidate.
$origErcLog = Join-Path $oracle 'erc_original_schematic.log'
$origErcReport = Join-Path $oracle 'erc_original_schematic.rpt'
& $cli sch erc --severity-all --format report --output $origErcReport $sch > $origErcLog 2>&1
$origErcExit = $LASTEXITCODE

# Build a separate diagnostic-only copy. KiCad 9's no_connect (at ...) expects
# exactly X and Y; the current emitter adds an unsupported third angle value.
$schText = [System.IO.File]::ReadAllText($sch)
$num = '[-+]?(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][-+]?\d+)?'
$pattern = '(?ms)(\(no_connect\s+\(at\s+' + $num + '\s+' + $num + ')\s+' + $num + '(\s*\)\s*\(uuid\s+"[^"]+"\)\s*\))'
$matches = [regex]::Matches($schText, $pattern)
$fixedText = [regex]::Replace($schText, $pattern, '$1$2')
$removedAngleCount = $matches.Count

$diagSchName = [IO.Path]::GetFileName($sch)
$diagSch = Join-Path $diagDir $diagSchName
[IO.File]::WriteAllText($diagSch, $fixedText, [Text.UTF8Encoding]::new($false))

Write-Host "`n========== SCHEMATIC SERIALIZATION DIAGNOSTIC ==========" -ForegroundColor Cyan
Write-Host "Original ERC/parse exit : $origErcExit"
Write-Host "No-connect angle fields removed in diagnostic copy: $removedAngleCount"
Write-Host "Diagnostic copy         : $diagSch"
Write-Host 'Original generated schematic has NOT been modified.'

# Test the diagnostic copy with KiCad ERC and export the full netlist.
$diagErcLog = Join-Path $oracle 'erc_diagnostic_copy.log'
$diagErcReport = Join-Path $oracle 'erc_diagnostic_copy.rpt'
& $cli sch erc --severity-all --format report --output $diagErcReport $diagSch > $diagErcLog 2>&1
$diagErcExit = $LASTEXITCODE

$netlistPath = Join-Path $oracle 'qspi_diagnostic.net'
$netlistLog = Join-Path $oracle 'netlist_diagnostic.log'
& $cli sch export netlist --format kicadxml --output $netlistPath $diagSch > $netlistLog 2>&1
$netlistExit = $LASTEXITCODE

$actualByKey = @{}
$netRows = @()
$connectivityRows = @()
$actualNodeCount = 0
$actualNetCount = 0
$connectivityMismatchCount = 0
$netlistParseError = $null

if ($netlistExit -eq 0 -and (Test-Path -LiteralPath $netlistPath)) {
    try {
        [xml]$netXml = [IO.File]::ReadAllText($netlistPath)
        $nets = @($netXml.export.nets.net)
        $actualNetCount = $nets.Count

        foreach ($net in $nets) {
            $netName = [string]$net.name
            $nodesForNet = @()
            foreach ($node in @($net.node)) {
                $ref = [string]$node.ref
                $pin = [string]$node.pin
                if ([string]::IsNullOrWhiteSpace($ref) -or [string]::IsNullOrWhiteSpace($pin)) { continue }
                $key = '{0}|{1}' -f $ref, $pin
                $actualByKey[$key] = $netName
                $actualNodeCount++
                $nodesForNet += ('{0}.{1}' -f $ref, $pin)
            }
            $netRows += [pscustomobject]@{
                Net = $netName
                NodeCount = $nodesForNet.Count
                Nodes = ($nodesForNet -join ', ')
            }
        }

        foreach ($key in ($expectedByKey.Keys | Sort-Object)) {
            $expectedNet = [string]$expectedByKey[$key]
            $present = $actualByKey.ContainsKey($key)
            $actualNet = if ($present) { [string]$actualByKey[$key] } else { '' }
            $normalizeExpected = $expectedNet.TrimStart('/')
            $normalizeActual = $actualNet.TrimStart('/')
            $match = $present -and ($normalizeExpected -ieq $normalizeActual)
            if (-not $match) { $connectivityMismatchCount++ }
            $parts = $key.Split('|', 2)
            $connectivityRows += [pscustomobject]@{
                Reference = $parts[0]
                Pin = $parts[1]
                ExpectedNet = $expectedNet
                ActualNet = $actualNet
                PresentInNetlist = $present
                Match = $match
            }
        }
    }
    catch {
        $netlistParseError = $_.Exception.Message
    }
}

$netCsv = Join-Path $oracle 'net_summary.csv'
$pinCsv = Join-Path $oracle 'pin_connectivity_comparison.csv'
$netText = Join-Path $oracle 'net_summary.txt'
if ($netRows.Count -gt 0) {
    $netRows | Sort-Object Net | Export-Csv -LiteralPath $netCsv -NoTypeInformation -Encoding UTF8
    $netRows | Sort-Object Net | ForEach-Object {
        "{0} ({1} nodes): {2}" -f $_.Net, $_.NodeCount, $_.Nodes
    } | Set-Content -LiteralPath $netText -Encoding UTF8
}
if ($connectivityRows.Count -gt 0) {
    $connectivityRows | Export-Csv -LiteralPath $pinCsv -NoTypeInformation -Encoding UTF8
}

# Run PCB-only DRC independently; this validates PCB parsing without requiring
# the original (currently invalid) schematic for parity.
$drcLog = Join-Path $oracle 'drc_pcb_only.log'
$drcReport = Join-Path $oracle 'drc_pcb_only.rpt'
& $cli pcb drc --severity-all --format report --output $drcReport $pcb > $drcLog 2>&1
$drcExit = $LASTEXITCODE

Write-Host "`n========== COMPLETE CONNECTIVITY SUMMARY ==========" -ForegroundColor Cyan
Write-Host "Original schematic ERC/parse exit : $origErcExit"
Write-Host "Diagnostic-copy ERC exit          : $diagErcExit"
Write-Host "Netlist export exit               : $netlistExit"
Write-Host "Netlist parse error               : $netlistParseError"
Write-Host "KiCad nets exported               : $actualNetCount"
Write-Host "KiCad connected pin nodes         : $actualNodeCount"
Write-Host "Expected connected pins           : $($expectedByKey.Count)"
Write-Host "Pin-to-net mismatches              : $connectivityMismatchCount"
Write-Host "PCB-only DRC exit                 : $drcExit"

if ($netRows.Count -gt 0) {
    Write-Host "`n---------- NET MEMBERSHIP ----------" -ForegroundColor Yellow
    Get-Content -LiteralPath $netText
}
if ($connectivityRows.Count -gt 0) {
    Write-Host "`nPin comparison CSV : $pinCsv"
    Write-Host "Net summary CSV    : $netCsv"
    Write-Host "Net summary text   : $netText"
}

Write-Host "`n========== LOGS AND REPORTS ==========" -ForegroundColor Cyan
Write-Host "Original ERC log  : $origErcLog"
Write-Host "Diagnostic ERC    : $diagErcLog"
Write-Host "Netlist log       : $netlistLog"
Write-Host "Netlist XML       : $netlistPath"
Write-Host "PCB DRC log       : $drcLog"
Write-Host "PCB DRC report    : $drcReport"

if ($removedAngleCount -ne 30) {
    Write-Warning "Expected to repair 30 no-connect markers in the diagnostic copy, but repaired $removedAngleCount. Inspect schematic syntax before trusting the netlist comparison."
}
if ($netlistExit -ne 0 -or $netRows.Count -eq 0) {
    Write-Warning 'KiCad could not provide a parseable netlist from the diagnostic copy. Inspect netlist_diagnostic.log.'
}
elseif ($connectivityMismatchCount -eq 0) {
    Write-Host 'Connectivity comparison: PASS (diagnostic schematic copy only).' -ForegroundColor Green
}
else {
    Write-Warning "Connectivity comparison found $connectivityMismatchCount mismatches. Inspect pin_connectivity_comparison.csv."
}

Write-Host "`nOriginal generated schematic and PCB remain untouched." -ForegroundColor Green
