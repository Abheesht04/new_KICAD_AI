[CmdletBinding()]
param(
    [string[]]$Cases = @(
        '002_loaded_voltage_divider',
        '003_three_channel_resistor_network',
        '004_four_channel_led_bank',
        '005_loaded_two_stage_rc_filter'
    ),
    [string]$ManusProfile = 'standard',
    [int]$TimeoutMinutes = 20,
    [int]$PollSeconds = 3,
    [int]$PauseBetweenRunsSeconds = 5
)

$ErrorActionPreference = 'Stop'
$ProjectRoot = Split-Path -Parent $PSScriptRoot
$Runner = Join-Path $ProjectRoot 'scripts\run_copper_manus.ps1'
$PromptRoot = Join-Path $ProjectRoot 'prompts\stress'
$Deliveries = Join-Path $ProjectRoot 'deliveries\work'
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

$ExpectedComponents = @{
    '002_loaded_voltage_divider' = 5
    '003_three_channel_resistor_network' = 13
    '004_four_channel_led_bank' = 9
    '005_loaded_two_stage_rc_filter' = 7
}
$Results = New-Object System.Collections.Generic.List[object]
Write-Host "COPPER + MANUS STRESS BATCH: $BatchId" -ForegroundColor Cyan
Write-Host "Project: $ProjectRoot"
Write-Host "Cases  : $($Cases.Count)"
Write-Host 'Each case starts a separate PowerShell process and a separate Manus task.'

foreach ($Case in $Cases) {
    $PromptPath = Join-Path $PromptRoot ($Case + '.txt')
    if (-not (Test-Path -LiteralPath $PromptPath)) {
        throw "Stress prompt not found: $PromptPath"
    }

    $StdOut = Join-Path $BatchRoot ($Case + '.stdout.txt')
    $StdErr = Join-Path $BatchRoot ($Case + '.stderr.txt')
    $Started = Get-Date

    Write-Host "`n========== $Case ==========" -ForegroundColor Yellow

    $Arguments = '-NoProfile -ExecutionPolicy Bypass -File "{0}" -PromptFile "prompts\stress\{1}.txt" -ManusProfile "{2}" -TimeoutMinutes {3} -PollSeconds {4}' -f `
        $Runner, $Case, $ManusProfile, $TimeoutMinutes, $PollSeconds

    $Process = Start-Process -FilePath $PowerShellExe `
        -ArgumentList $Arguments `
        -WorkingDirectory $ProjectRoot `
        -RedirectStandardOutput $StdOut `
        -RedirectStandardError $StdErr `
        -PassThru -Wait
    $ElapsedSeconds = [Math]::Round(((Get-Date) - $Started).TotalSeconds, 2)

    $RunRoot = $null
    if (Test-Path -LiteralPath $StdOut) {
        $RunLine = Select-String -Path $StdOut -Pattern '^Run folder\s*:\s*(.+)$' | Select-Object -First 1
        if ($RunLine) { $RunRoot = $RunLine.Matches[0].Groups[1].Value.Trim() }
    }
    if (-not $RunRoot -or -not (Test-Path -LiteralPath $RunRoot)) {
        $CandidateRun = Get-ChildItem $Deliveries -Directory -Filter 'Manus_*' -ErrorAction SilentlyContinue |
            Where-Object { $_.CreationTime -ge $Started.AddSeconds(-2) } |
            Sort-Object CreationTime -Descending | Select-Object -First 1
        if ($CandidateRun) { $RunRoot = $CandidateRun.FullName }
    }

    $ComponentCount = $null
    $ExpectedComponentCount = if ($ExpectedComponents.ContainsKey($Case)) { $ExpectedComponents[$Case] } else { $null }
    $ComponentCountMatch = $null
    $ErcViolationCount = $null
    $DrcViolationCount = $null
    $UnconnectedCount = $null
    $ImportErrors = $null
    $ImportWarnings = $null
    $ImportUnverified = $null
    $TaskId = $null
    $TaskUrl = $null
    $ProjectName = $null

    if ($RunRoot -and (Test-Path -LiteralPath $RunRoot)) {
        $IntentPath = Join-Path $RunRoot 'manus\manus_design_intent.json'
        if (Test-Path -LiteralPath $IntentPath) {
            $Intent = Get-Content -LiteralPath $IntentPath -Raw | ConvertFrom-Json
            $ComponentCount = @($Intent.components).Count
            if ($null -ne $ExpectedComponentCount) {
                $ComponentCountMatch = ($ComponentCount -eq $ExpectedComponentCount)
            }
            $ProjectName = [string]$Intent.project.name
            if (-not $ProjectName) { $ProjectName = $null }
        }

        $CreateResponse = Join-Path $RunRoot 'manus\task_create_response.json'
        if (Test-Path -LiteralPath $CreateResponse) {
            $Task = Get-Content -LiteralPath $CreateResponse -Raw | ConvertFrom-Json
            $TaskId = $Task.task_id
            $TaskUrl = $Task.task_url
        }

        if ($ProjectName) {
            $ProjectDir = Join-Path $RunRoot ('projects\' + $ProjectName)
            $ErcPath = Join-Path $ProjectDir 'validation\erc.json'
            $DrcPath = Join-Path $ProjectDir 'validation\drc.json'
            $ImportPath = Join-Path $ProjectDir '.copper\reports\import.json'

            if (Test-Path -LiteralPath $ErcPath) {
                $Erc = Get-Content -LiteralPath $ErcPath -Raw | ConvertFrom-Json
                $ErcViolationCount = 0
                foreach ($Sheet in @($Erc.sheets)) { $ErcViolationCount += @($Sheet.violations).Count }
            }
            if (Test-Path -LiteralPath $DrcPath) {
                $Drc = Get-Content -LiteralPath $DrcPath -Raw | ConvertFrom-Json
                $DrcViolationCount = @($Drc.violations).Count
                $UnconnectedCount = @($Drc.unconnected_items).Count
            }
            if (Test-Path -LiteralPath $ImportPath) {
                $Import = Get-Content -LiteralPath $ImportPath -Raw | ConvertFrom-Json
                $ImportErrors = $Import.summary.error
                $ImportWarnings = $Import.summary.warning
                $ImportUnverified = $Import.summary.unverified
            }
        }
    }

    $PipelineError = $null
    if ($RunRoot -and (Test-Path -LiteralPath (Join-Path $RunRoot 'pipeline_error.txt'))) {
        $PipelineError = (Get-Content -LiteralPath (Join-Path $RunRoot 'pipeline_error.txt') -Raw).Trim()
    }

    if ($Process.ExitCode -ne 0) {
        if (-not $TaskId) { $Status = 'PREFLIGHT_OR_MANUS_START_FAILED' }
        elseif (-not $IntentPath -or -not (Test-Path -LiteralPath $IntentPath)) { $Status = 'MANUS_OUTPUT_MISSING' }
        else { $Status = 'LOCAL_COMPILE_OR_VALIDATION_FAILED' }
    } elseif ($null -ne $ComponentCountMatch -and -not $ComponentCountMatch) {
        $Status = 'COMPONENT_COUNT_MISMATCH'
    } elseif ($ImportErrors -gt 0) {
        $Status = 'COPPER_IMPORT_ERRORS'
    } elseif ($null -ne $ErcViolationCount -and $ErcViolationCount -gt 0) {
        $Status = 'ERC_VIOLATIONS'
    } elseif ($null -ne $DrcViolationCount -and $DrcViolationCount -gt 0) {
        $Status = 'DRC_VIOLATIONS'
    } elseif ($null -eq $ImportUnverified -or $ImportUnverified -gt 0) {
        $Status = 'COMPILED_WITH_UNVERIFIED_IMPORT'
    } elseif ($null -ne $UnconnectedCount -and $UnconnectedCount -gt 0) {
        $Status = 'COMPILED_UNROUTED_WITH_OPEN_NETS'
    } else {
        $Status = 'STRUCTURAL_VALIDATION_PASS'
    }

    $Results.Add([pscustomobject]@{
        case = $Case
        status = $Status
        exit_code = $Process.ExitCode
        elapsed_seconds = $ElapsedSeconds
        run_root = $RunRoot
        project_name = $ProjectName
        component_count = $ComponentCount
        expected_component_count = $ExpectedComponentCount
        component_count_match = $ComponentCountMatch
        erc_violations = $ErcViolationCount
        drc_violations = $DrcViolationCount
        drc_unconnected_items = $UnconnectedCount
        copper_import_errors = $ImportErrors
        copper_import_warnings = $ImportWarnings
        copper_import_unverified = $ImportUnverified
        manus_task_id = $TaskId
        manus_task_url = $TaskUrl
        pipeline_error = $PipelineError
        stdout = $StdOut
        stderr = $StdErr
    })

    if ($Process.ExitCode -eq 0 -and $ComponentCountMatch -ne $false -and $ImportErrors -eq 0 -and $ErcViolationCount -eq 0 -and $DrcViolationCount -eq 0) {
        $Color = if ($ImportUnverified -gt 0 -or $UnconnectedCount -gt 0) { 'Yellow' } else { 'Green' }
        Write-Host "$Status : $Case | components=$ComponentCount/$ExpectedComponentCount | ERC=$ErcViolationCount | DRC violations=$DrcViolationCount | unconnected=$UnconnectedCount | Copper unverified=$ImportUnverified" -ForegroundColor $Color
    } else {
        Write-Host "$Status : $Case | exit=$($Process.ExitCode) | components=$ComponentCount/$ExpectedComponentCount | run=$RunRoot" -ForegroundColor Red
    }

    if ($PauseBetweenRunsSeconds -gt 0) { Start-Sleep -Seconds $PauseBetweenRunsSeconds }
}

$SummaryJson = Join-Path $BatchRoot 'stress_summary.json'
$SummaryCsv = Join-Path $BatchRoot 'stress_summary.csv'
$Results | ConvertTo-Json -Depth 20 | Set-Content -LiteralPath $SummaryJson -Encoding UTF8
$Results | Export-Csv -LiteralPath $SummaryCsv -NoTypeInformation -Encoding UTF8

$Completed = @($Results | Where-Object {
    $_.exit_code -eq 0 -and
    $_.component_count_match -ne $false -and
    $_.copper_import_errors -eq 0 -and
    $_.erc_violations -eq 0 -and
    $_.drc_violations -eq 0
}).Count
$Failed = $Results.Count - $Completed
$FullyVerified = @($Results | Where-Object {
    $_.exit_code -eq 0 -and
    $_.component_count_match -eq $true -and
    $_.copper_import_errors -eq 0 -and
    $_.erc_violations -eq 0 -and
    $_.drc_violations -eq 0 -and
    $_.copper_import_unverified -eq 0 -and
    $_.drc_unconnected_items -eq 0
}).Count
Write-Host "`n========== STRESS SUMMARY ==========" -ForegroundColor Cyan
Write-Host "Pipeline completed: $Completed / $($Results.Count)"
Write-Host "Fully verified   : $FullyVerified / $($Results.Count)"
Write-Host "Failed pipeline  : $Failed / $($Results.Count)"
Write-Host 'Note: DRC unconnected_items and Copper UNVERIFIED are tracked separately; neither is hidden by a zero DRC violations count.'
Write-Host "JSON  : $SummaryJson"
Write-Host "CSV   : $SummaryCsv"

if ($Failed -gt 0) { exit 1 }
exit 0
