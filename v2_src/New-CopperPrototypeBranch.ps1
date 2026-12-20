[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$RepoPath,
    [Parameter(Mandatory = $true)][string]$PrototypeZip,
    [string]$BaseBranch = 'main',
    [string]$BranchName = 'prototype/copper-r3-prompt-dfm',
    [string]$DestinationRelativePath = 'prototypes/copper_r3_legacy',
    [string]$CommitMessage = 'Add isolated Copper R3 prompt-to-DFM prototype',
    [switch]$NoPush
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$RepoPath = (Resolve-Path -LiteralPath $RepoPath).Path
$PrototypeZip = (Resolve-Path -LiteralPath $PrototypeZip).Path

function Invoke-Git {
    param([Parameter(Mandatory = $true)][string[]]$Arguments)
    $output = & git -C $script:RepoPath @Arguments 2>&1
    $code = $LASTEXITCODE
    if ($code -ne 0) {
        throw "git $($Arguments -join ' ') failed with exit code $code`n$($output -join "`n")"
    }
    return $output
}

if (-not (Get-Command git -ErrorAction SilentlyContinue)) { throw 'Git is not available on PATH.' }
$top = (Invoke-Git -Arguments @('rev-parse','--show-toplevel') | Select-Object -First 1).Trim()
if ([System.IO.Path]::GetFullPath($top) -ne [System.IO.Path]::GetFullPath($RepoPath)) {
    throw "RepoPath must be the repository root. Git root is: $top"
}
$status = @(Invoke-Git -Arguments @('status','--porcelain'))
if ($status.Count -gt 0 -and -not [string]::IsNullOrWhiteSpace(($status -join ''))) {
    throw 'Working tree is not clean. Commit/stash your current work before creating the prototype branch.'
}

Write-Host 'Fetching origin...' -ForegroundColor Cyan
Invoke-Git -Arguments @('fetch','origin','--prune') | Out-Null
$baseRef = "refs/remotes/origin/$BaseBranch"
Invoke-Git -Arguments @('rev-parse','--verify',$baseRef) | Out-Null
$existingLocal = @(Invoke-Git -Arguments @('branch','--list',$BranchName))
$existingRemote = @(Invoke-Git -Arguments @('branch','-r','--list',"origin/$BranchName"))
if (($existingLocal -join '').Trim() -or ($existingRemote -join '').Trim()) {
    throw "Branch already exists locally or remotely: $BranchName. Choose another BranchName; this script never force-pushes."
}

$tempRoot = Join-Path ([System.IO.Path]::GetTempPath()) ('copper_proto_' + [guid]::NewGuid().ToString('N'))
$target = Join-Path $RepoPath $DestinationRelativePath
try {
    New-Item -ItemType Directory -Force -Path $tempRoot | Out-Null
    Expand-Archive -LiteralPath $PrototypeZip -DestinationPath $tempRoot -Force
    $payload = Join-Path $tempRoot 'copper_r3_prototype'
    if (-not (Test-Path -LiteralPath (Join-Path $payload 'CMakeLists.txt'))) {
        throw "Archive does not contain copper_r3_prototype/CMakeLists.txt: $PrototypeZip"
    }
    if (Test-Path -LiteralPath $target) { throw "Destination already exists: $target" }

    Write-Host "Creating $BranchName from origin/$BaseBranch..." -ForegroundColor Cyan
    Invoke-Git -Arguments @('switch','--create',$BranchName,$baseRef) | Out-Null
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $target) | Out-Null
    Copy-Item -LiteralPath $payload -Destination $target -Recurse -Force

    Invoke-Git -Arguments @('add','--',$DestinationRelativePath) | Out-Null
    $staged = @(Invoke-Git -Arguments @('diff','--cached','--name-only','--',$DestinationRelativePath))
    if ($staged.Count -eq 0) { throw 'No prototype files were staged; aborting commit.' }
    Invoke-Git -Arguments @('commit','-m',$CommitMessage) | Out-Null

    if ($NoPush) {
        Write-Host "Committed locally on $BranchName. Push was skipped (-NoPush)." -ForegroundColor Yellow
    } else {
        Write-Host "Pushing $BranchName to origin..." -ForegroundColor Cyan
        Invoke-Git -Arguments @('push','--set-upstream','origin',$BranchName) | Out-Null
        Write-Host "Pushed branch: $BranchName" -ForegroundColor Green
    }
    Write-Host "Imported to: $target"
    Write-Host 'The existing repository root project was left unchanged.'
}
finally {
    if (Test-Path -LiteralPath $tempRoot) { Remove-Item -LiteralPath $tempRoot -Recurse -Force }
}
