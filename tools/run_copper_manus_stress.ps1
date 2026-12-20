[CmdletBinding()]
param(
    [string[]]$Cases = @(
        '005_loaded_two_stage_rc_filter',
        '004_four_channel_led_bank',
        '006_mosfet_low_side_load_switch',
        '007_non_inverting_opamp_amplifier'
    ),
    [string]$ManusProfile = 'standard',
    [int]$TimeoutMinutes = 20,
    [int]$PollSeconds = 3,
    [int]$PauseBetweenRunsSeconds = 5,
    [string[]]$ContextFiles = @()
)

$ErrorActionPreference = 'Stop'
$ProjectRoot = Split-Path -Parent $PSScriptRoot
$Runner = Join-Path $ProjectRoot 'scripts\run_copper_manus.ps1'
$PromptRoot = Join-Path $ProjectRoot 'prompts\stress'
$BatchId = 'ManusStress_' + (Get-Date -Format 'yyyyMMdd_HHmmss_fff')
$BatchRoot = Join-Path $ProjectRoot ('deliveries\stress\' + $BatchId)

if ([string]::IsNullOrWhiteSpace($env:MANUS_API_KEY)) {
    throw 'MANUS_API_KEY is not set in this PowerShell session.'
}
if (-not (Test-Path -LiteralPath $Runner)) {
    throw "Manus runner not found: $Runner"
}
New-Item -ItemType Directory -Force -Path $BatchRoot | Out-Null

if ($PSVersionTable.PSEdition -eq 'Core') {
    $PowerShellExe = Join-Path $PSHOME 'pwsh.exe'
} else {
    $PowerShellExe = Join-Path $PSHOME 'powershell.exe'
}
if (-not (Test-Path -LiteralPath $PowerShellExe)) {
    throw "Could not locate PowerShell executable: $PowerShellExe"
}

function Quote-ProcessArgument([string]$Value) {
    return '"' + $Value.Replace('"', '\"') + '"'
}

$Results = New-Object System.Collections.Generic.List[object]
Write-Host "COPPER + MANUS R3 EXPERIMENT BATCH: $BatchId" -ForegroundColor Cyan
Write-Host "Project: $ProjectRoot"
Write-Host "Cases  : $($Cases.Count)"
Write-Host 'This batch measures Manus R3 extraction and Copper native R3 parsing only.'
Write-Host 'No build, MNA, routing, KiCad ERC/DRC or manufacturing check is implied.'

foreach ($Case in $Cases) {
    $PromptPath = Join-Path $PromptRoot ($Case + '.txt')
    if (-not (Test-Path -LiteralPath $PromptPath)) {
        throw "Experiment prompt not found: $PromptPath"
    }

    $RunRoot = Join-Path $BatchRoot $Case
    $StdOut = Join-Path $BatchRoot ($Case + '.stdout.txt')
    $StdErr = Join-Path $BatchRoot ($Case + '.stderr.txt')
    $Started = Get-Date
    Write-Host "`n========== $Case ==========" -ForegroundColor Yellow

    $ArgumentValues = @(
        '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $Runner,
        '-PromptFile', $PromptPath
    )
    if ($ContextFiles.Count -gt 0) {
        $ArgumentValues += '-ContextFile'
        foreach ($ContextFile in $ContextFiles) {
            if (-not (Test-Path -LiteralPath $ContextFile)) { throw "Context file not found: $ContextFile" }
            $ArgumentValues += (Resolve-Path -LiteralPath $ContextFile).Path
        }
    }
    $ArgumentValues += @(
        '-ManusProfile', $ManusProfile,
        '-TimeoutMinutes', [string]$TimeoutMinutes,
        '-PollSeconds', [string]$PollSeconds,
        '-OutDir', $RunRoot
    )
    $Arguments = ($ArgumentValues | ForEach-Object { Quote-ProcessArgument ([string]$_) }) -join ' '
    $Process = Start-Process -FilePath $PowerShellExe -ArgumentList $Arguments `
        -WorkingDirectory $ProjectRoot -RedirectStandardOutput $StdOut `
        -RedirectStandardError $StdErr -PassThru -Wait
    $ElapsedSeconds = [Math]::Round(((Get-Date) - $Started).TotalSeconds, 2)

    $EvidencePath = Join-Path $RunRoot 'manus\intent_evidence.json'
    $R3Path = Join-Path $RunRoot 'manus\proposal.r3.json'
    $ValidationPath = Join-Path $RunRoot 'manus\native_validation.txt'
    $TaskResponsePath = Join-Path $RunRoot 'manus\task_create_response.json'

    $Evidence = $null
    $Proposal = $null
    $Task = $null
    $TaskId = $null
    $TaskUrl = $null
    $Components = $null
    $Nets = $null
    $Connections = $null
    $Clarifications = $null
    $Assumptions = $null
    $NativeExit = $null
    $ParseValid = $false
    $Readiness = $null
    $Status = 'MANUS_OR_ADAPTER_FAILED'

    if (Test-Path -LiteralPath $EvidencePath) {
        $Evidence = Get-Content -LiteralPath $EvidencePath -Raw -Encoding UTF8 | ConvertFrom-Json
        $Components = $Evidence.component_count
        $Nets = $Evidence.net_count
        $Connections = $Evidence.connection_count
        $Clarifications = $Evidence.clarification_count
        $Assumptions = $Evidence.assumption_count
        $NativeExit = $Evidence.copper_native_exit
        $ParseValid = [bool]$Evidence.native_parse_valid
        $Readiness = $Evidence.r3_readiness
    }
    if (Test-Path -LiteralPath $R3Path) {
        $Proposal = Get-Content -LiteralPath $R3Path -Raw -Encoding UTF8 | ConvertFrom-Json
    }
    if (Test-Path -LiteralPath $TaskResponsePath) {
        $Task = Get-Content -LiteralPath $TaskResponsePath -Raw -Encoding UTF8 | ConvertFrom-Json
        $TaskId = $Task.task_id
        $TaskUrl = $Task.task_url
    }

    if ($null -ne $Evidence -and $ParseValid) {
        if ($Readiness -eq 'READY') { $Status = 'R3_PARSE_PASS_READY' }
        else { $Status = 'R3_PARSE_PASS_NOT_READY_' + $Readiness }
    } elseif ($null -ne $Evidence) {
        $Status = 'R3_NATIVE_PARSE_FAILED'
    } elseif (Test-Path -LiteralPath (Join-Path $RunRoot 'manus\waiting_for_user.json')) {
        $Status = 'MANUS_WAITING_FOR_USER'
    }

    $Results.Add([pscustomobject]@{
        case = $Case
        status = $Status
        exit_code = $Process.ExitCode
        elapsed_seconds = $ElapsedSeconds
        manus_task_id = $TaskId
        manus_task_url = $TaskUrl
        components = $Components
        nets = $Nets
        connections = $Connections
        assumptions = $Assumptions
        clarifications = $Clarifications
        native_validation_exit = $NativeExit
        native_parse_valid = $ParseValid
        r3_readiness = $Readiness
        run_root = $RunRoot
        r3_path = $(if (Test-Path -LiteralPath $R3Path) { $R3Path } else { $null })
        validation_path = $(if (Test-Path -LiteralPath $ValidationPath) { $ValidationPath } else { $null })
        stdout = $StdOut
        stderr = $StdErr
    })

    Write-Host "$Status : $Case | components=$Components nets=$Nets connections=$Connections clarifications=$Clarifications | $RunRoot" `
        -ForegroundColor $(if ($Process.ExitCode -eq 0) { 'Green' } else { 'Yellow' })

    if ($PauseBetweenRunsSeconds -gt 0) { Start-Sleep -Seconds $PauseBetweenRunsSeconds }
}

$SummaryJson = Join-Path $BatchRoot 'stress_summary.json'
$SummaryCsv = Join-Path $BatchRoot 'stress_summary.csv'
$Results | ConvertTo-Json -Depth 20 | Set-Content -LiteralPath $SummaryJson -Encoding UTF8
$Results | Export-Csv -LiteralPath $SummaryCsv -NoTypeInformation -Encoding UTF8
$Passed = @($Results | Where-Object { $_.native_parse_valid -eq $true }).Count
$Failed = $Results.Count - $Passed
Write-Host "`n========== R3 EXPERIMENT SUMMARY ==========" -ForegroundColor Cyan
Write-Host "Native R3 parse pass : $Passed / $($Results.Count)"
Write-Host "Non-passing runs     : $Failed / $($Results.Count)"
Write-Host 'A native parse pass does not imply readiness, MNA convergence, PCB generation, routing, ERC/DRC or manufacturing readiness.'
Write-Host "JSON : $SummaryJson"
Write-Host "CSV  : $SummaryCsv"
if ($Failed -gt 0) { exit 1 }
exit 0
