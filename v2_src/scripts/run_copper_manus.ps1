[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$PromptFile,
    [string[]]$ContextFile = @(),
    [string]$ManusProfile = 'standard',
    [int]$TimeoutMinutes = 20,
    [int]$PollSeconds = 3,
    [string]$CopperExe,
    [string]$OutDir
)

$ErrorActionPreference = 'Stop'
$ProjectRoot = Split-Path -Parent $PSScriptRoot
$PythonRunner = Join-Path $ProjectRoot 'tools\copper_manus.py'

if ([string]::IsNullOrWhiteSpace($env:MANUS_API_KEY)) {
    throw 'MANUS_API_KEY is not set in this PowerShell session. Set it before invoking the runner.'
}
if (-not (Test-Path -LiteralPath $PythonRunner)) {
    throw "Manus Python adapter not found: $PythonRunner"
}
if (-not (Test-Path -LiteralPath $PromptFile)) {
    throw "Prompt file not found: $PromptFile"
}
if ($TimeoutMinutes -lt 1 -or $TimeoutMinutes -gt 240) {
    throw 'TimeoutMinutes must be between 1 and 240.'
}
if ($PollSeconds -lt 1 -or $PollSeconds -gt 60) {
    throw 'PollSeconds must be between 1 and 60.'
}

$PromptResolved = (Resolve-Path -LiteralPath $PromptFile).Path
$Stamp = Get-Date -Format 'yyyyMMdd_HHmmss_fff'
if ([string]::IsNullOrWhiteSpace($OutDir)) {
    $CaseName = [IO.Path]::GetFileNameWithoutExtension($PromptResolved)
    $OutDir = Join-Path $ProjectRoot (Join-Path 'deliveries\work' ("Manus_{0}_{1}" -f $Stamp, $CaseName))
}

$Python = Get-Command 'py' -ErrorAction SilentlyContinue
if ($Python) {
    $PythonArgs = @('-3', $PythonRunner)
    $PythonCommand = $Python.Source
} else {
    $Python = Get-Command 'python' -ErrorAction SilentlyContinue
    if (-not $Python) { throw 'Python 3 was not found. Install Python or add py.exe/python.exe to PATH.' }
    $PythonArgs = @($PythonRunner)
    $PythonCommand = $Python.Source
}

$PythonArgs += @(
    '--prompt-file', $PromptResolved,
    '--out-dir', $OutDir,
    '--profile', $ManusProfile,
    '--timeout-minutes', [string]$TimeoutMinutes,
    '--poll-seconds', [string]$PollSeconds
)
if (-not [string]::IsNullOrWhiteSpace($CopperExe)) {
    $PythonArgs += @('--exe', $CopperExe)
}
foreach ($Context in $ContextFile) {
    if (-not (Test-Path -LiteralPath $Context)) { throw "Context file not found: $Context" }
    $PythonArgs += @('--context-file', (Resolve-Path -LiteralPath $Context).Path)
}

Write-Host "Copper + Manus runner: $PromptResolved" -ForegroundColor Cyan
& $PythonCommand @PythonArgs
$ExitCode = $LASTEXITCODE
if ($ExitCode -ne 0) {
    Write-Host "Manus run failed with exit code $ExitCode. Preserve the run folder and inspect manus\task_*.json." -ForegroundColor Red
}
exit $ExitCode
