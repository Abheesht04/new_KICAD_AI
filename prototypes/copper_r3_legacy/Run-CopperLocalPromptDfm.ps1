[CmdletBinding()]
param(
    [string]$PrototypeRoot = (Split-Path -Parent $PSScriptRoot),
    [ValidateSet('Release','Debug')][string]$Configuration = 'Release',
    [string]$WorkRoot = '',
    [string]$ProjectName = '',
    [string]$Prompt = 'Build an unloaded 5 V to 3 V resistor divider using a 1 kOhm upper resistor and a 1.5 kOhm lower resistor. Keep the board to two layers.',
    [long]$GridNm = 250000,
    [long]$TraceWidthNm = 200000,
    [long]$ClearanceNm = 200000,
    [long]$EdgeClearanceNm = 200000,
    [switch]$SkipCTest
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$PrototypeRoot = (Resolve-Path -LiteralPath $PrototypeRoot).Path
$BuildRoot = Join-Path $PrototypeRoot 'build-vs2026'
$CopperExe = Join-Path $BuildRoot (Join-Path $Configuration 'copper.exe')
if (-not (Test-Path -LiteralPath $CopperExe -PathType Leaf)) {
    throw "Copper executable not found: $CopperExe. Build the $Configuration target first, or pass -Configuration Debug."
}
$script:CopperExe = $CopperExe

$RequiredPaths = @(
    'examples\english_voltage_divider.r3.json',
    'tests\fixtures\design_pipeline\parts.sx',
    'tests\fixtures\catalogue_resolution\kicad\symbols',
    'tests\fixtures\catalogue_resolution\kicad\footprints',
    'jlcpcb_rules.rules'
)
foreach ($RelativePath in $RequiredPaths) {
    $FullPath = Join-Path $PrototypeRoot $RelativePath
    if (-not (Test-Path -LiteralPath $FullPath)) {
        throw "Required prototype input is missing: $FullPath"
    }
}

if ([string]::IsNullOrWhiteSpace($WorkRoot)) {
    $WorkRoot = Join-Path (Split-Path -Parent $PrototypeRoot) 'Copper_CLI_TestRuns'
}
$WorkRoot = [System.IO.Path]::GetFullPath($WorkRoot)
if ([string]::IsNullOrWhiteSpace($ProjectName)) {
    $ProjectName = 'DividerPromptSmoke_' + (Get-Date -Format 'yyyyMMdd_HHmmss')
}
if ($ProjectName -notmatch '^[A-Za-z0-9_-]+$') {
    throw 'ProjectName may contain only letters, numbers, underscores and hyphens.'
}
$ProjectDir = Join-Path $WorkRoot $ProjectName
if (Test-Path -LiteralPath $ProjectDir) {
    throw "Project already exists; choose a new -ProjectName: $ProjectDir"
}
New-Item -ItemType Directory -Force -Path $WorkRoot | Out-Null
$LogPath = Join-Path $WorkRoot ($ProjectName + '.transcript.txt')

function Invoke-Copper {
    param(
        [Parameter(Mandatory = $true)][string[]]$Arguments,
        [int[]]$AllowedExitCodes = @(0),
        [string]$Stage = 'Copper command'
    )
    Write-Host "`n> copper $($Arguments -join ' ')" -ForegroundColor DarkCyan
    & $script:CopperExe @Arguments 2>&1 | ForEach-Object { Write-Host $_ }
    $Code = $LASTEXITCODE
    if ($AllowedExitCodes -notcontains $Code) {
        throw "$Stage failed with exit code $Code. See transcript: $script:LogPath"
    }
    return $Code
}

$TranscriptStarted = $false
try {
    Start-Transcript -Path $LogPath -Force | Out-Null
    $TranscriptStarted = $true

    Write-Host 'COPPER LOCAL PROMPT -> BUILD -> ROUTE -> CONNECTIVITY -> DFM TEST' -ForegroundColor Cyan
    Write-Host "Prototype : $PrototypeRoot"
    Write-Host "Executable: $CopperExe"
    Write-Host "Work root : $WorkRoot"
    Write-Host "Project   : $ProjectDir"

    if (-not $SkipCTest) {
        if (-not (Get-Command ctest -ErrorAction SilentlyContinue)) {
            throw 'ctest is not on PATH. Run from a Visual Studio Developer PowerShell or add the CMake bin directory to PATH.'
        }
        if (-not (Test-Path -LiteralPath (Join-Path $BuildRoot 'CTestTestfile.cmake'))) {
            throw "CTest metadata not found under $BuildRoot. Reconfigure the existing build first."
        }
        Write-Host "`n========== CTEST ($Configuration) ==========" -ForegroundColor Cyan
        & ctest --test-dir $BuildRoot -C $Configuration --output-on-failure
        $TestExit = $LASTEXITCODE
        if ($TestExit -ne 0) {
            throw "CTest failed with exit code $TestExit. Fix or inspect these failures before the circuit workflow."
        }
    } else {
        Write-Host 'CTest skipped by request.' -ForegroundColor Yellow
    }

    Write-Host "`n========== CLI HELP ==========" -ForegroundColor Cyan
    Invoke-Copper -Arguments @('help') -Stage 'CLI help' | Out-Null

    # Start with a deterministic, known-good electrical fixture before testing
    # a live model-generated R3 intent. All output is outside the source tree.
    Push-Location $WorkRoot
    try {
        Invoke-Copper -Arguments @('new', "$ProjectName.kicad_sch") -Stage 'Project creation' | Out-Null
    }
    finally { Pop-Location }

    $CopperDir = Join-Path $ProjectDir '.copper'
    $IntentDir = Join-Path $CopperDir 'intents'
    $CatalogueDir = Join-Path $CopperDir 'catalogues'
    $SymbolsDir = Join-Path $CopperDir 'kicad\symbols'
    $FootprintsDir = Join-Path $CopperDir 'kicad\footprints'
    $ReportsDir = Join-Path $CopperDir 'reports'
    foreach ($Directory in @($IntentDir, $CatalogueDir, $SymbolsDir, $FootprintsDir, $ReportsDir)) {
        New-Item -ItemType Directory -Force -Path $Directory | Out-Null
    }

    $IntentSource = Join-Path $PrototypeRoot 'examples\english_voltage_divider.r3.json'
    $IntentDestination = Join-Path $IntentDir 'design.r3.json'
    Copy-Item -LiteralPath $IntentSource -Destination $IntentDestination
    Copy-Item -LiteralPath (Join-Path $PrototypeRoot 'tests\fixtures\design_pipeline\parts.sx') `
        -Destination (Join-Path $CatalogueDir 'parts.sx')

    $SymbolSource = Join-Path $PrototypeRoot 'tests\fixtures\catalogue_resolution\kicad\symbols'
    Get-ChildItem -LiteralPath $SymbolSource -Force | Copy-Item -Destination $SymbolsDir -Recurse -Force
    $FootprintSource = Join-Path $PrototypeRoot 'tests\fixtures\catalogue_resolution\kicad\footprints'
    Get-ChildItem -LiteralPath $FootprintSource -Force | Copy-Item -Destination $FootprintsDir -Recurse -Force

    $BuildConfig = [ordered]@{
        schema = 'copper.build-config'
        schema_version = 1
        r3_intent = '.copper/intents/design.r3.json'
        board = [ordered]@{ width_nm = 180000000; height_nm = 100000000; maximum_components = 64 }
        catalogues = @([ordered]@{ path = '.copper/catalogues/parts.sx'; source = 'user'; name = 'project'; priority = 200 })
        assets = [ordered]@{ symbol_root = '.copper/kicad/symbols'; footprint_root = '.copper/kicad/footprints' }
        models = @([ordered]@{ model_id = 'dc_source_ideal'; element = 'voltage_source'; pins = @('1','2'); use_intent_value = $true })
        require_verified_identity = $false
    }
    $BuildConfigPath = Join-Path $CopperDir 'build.json'
    [System.IO.File]::WriteAllText(
        $BuildConfigPath,
        ($BuildConfig | ConvertTo-Json -Depth 12),
        [System.Text.UTF8Encoding]::new($false)
    )

    Write-Host "`n========== RAW PROMPT CAPTURE ==========" -ForegroundColor Cyan
    Push-Location $ProjectDir
    try {
        Invoke-Copper -Arguments @('design','prompt',$Prompt) -Stage 'Prompt capture' | Out-Null
        Write-Host "`n========== R3 BUILD / MNA / KICAD CANDIDATE ==========" -ForegroundColor Cyan
        Invoke-Copper -Arguments @('build') -Stage 'Deterministic build' | Out-Null
        Invoke-Copper -Arguments @('status','--project',$ProjectDir) -Stage 'Project status' | Out-Null
        Invoke-Copper -Arguments @('report','--project',$ProjectDir) -Stage 'Project report' | Out-Null
    }
    finally { Pop-Location }

    $CandidateRoot = Join-Path $CopperDir 'derived\r4_candidates'
    $DesignId = 'unloaded-divider-5v-to-3v'
    $Candidate = Get-ChildItem -LiteralPath $CandidateRoot -Filter "$DesignId.kicad_pcb" -File -Recurse -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1
    if (-not $Candidate) {
        throw "Generated candidate PCB not found below $CandidateRoot. Inspect the build output and project report."
    }
    $CandidateBoard = $Candidate.FullName

    $RoutedDir = Join-Path $CopperDir 'derived\routed'
    New-Item -ItemType Directory -Force -Path $RoutedDir | Out-Null
    $RoutedBoard = Join-Path $RoutedDir "$DesignId.routed.kicad_pcb"

    Write-Host "`n========== ROUTE ==========" -ForegroundColor Cyan
    Invoke-Copper -Arguments @(
        'user','route',$CandidateBoard,'--out',$RoutedBoard,
        '--grid-nm',([string]$GridNm),'--trace-width-nm',([string]$TraceWidthNm),
        '--clearance-nm',([string]$ClearanceNm),'--edge-clearance-nm',([string]$EdgeClearanceNm),
        '--layer','F.Cu'
    ) -Stage 'Board routing' | Out-Null

    Write-Host "`n========== POST-ROUTE CONNECTIVITY ==========" -ForegroundColor Cyan
    $ConnectivityJson = Join-Path $ReportsDir 'connectivity_routed.json'
    Invoke-Copper -Arguments @('user','connectivity',$RoutedBoard,'--json',$ConnectivityJson) -Stage 'Physical connectivity' | Out-Null
    $Connectivity = Get-Content -LiteralPath $ConnectivityJson -Raw -Encoding UTF8 | ConvertFrom-Json
    if ($Connectivity.summary.verdict -ne 'PASS' -or [int]$Connectivity.summary.fail -ne 0 -or [int]$Connectivity.summary.unverified -ne 0) {
        throw "Post-route connectivity is not a fully evidenced PASS. Verdict=$($Connectivity.summary.verdict); report=$ConnectivityJson"
    }

    Write-Host "`n========== COPPER DFM ==========" -ForegroundColor Cyan
    $DfmText = Join-Path $ReportsDir 'dfm_routed.txt'
    $DfmJson = Join-Path $ReportsDir 'dfm_routed.json'
    $RulesPath = Join-Path $PrototypeRoot 'jlcpcb_rules.rules'
    $DfmExit = Invoke-Copper -Arguments @(
        'user','dfm-check',$RoutedBoard,'--rules',$RulesPath,'--copper-oz','1',
        '--edge','routed','--mask-color','green','--report',$DfmText,'--json',$DfmJson,
        '--project',$ProjectDir
    ) -AllowedExitCodes @(0,3) -Stage 'Copper DFM'
    $Dfm = Get-Content -LiteralPath $DfmJson -Raw -Encoding UTF8 | ConvertFrom-Json
    if ([int]$Dfm.summary.fail -gt 0 -or $Dfm.summary.verdict -eq 'FAIL') {
        throw "DFM found failing findings. Review $DfmText and $DfmJson"
    }

    $Summary = [ordered]@{
        project = $ProjectDir
        prompt_capture = 'PASS_RAW_PROMPT_ONLY'
        llm_live_call = 'NOT_RUN; supplied fixture R3 intent used'
        r3_intent = $IntentDestination
        candidate_board = $CandidateBoard
        routed_board = $RoutedBoard
        connectivity = $Connectivity.summary
        dfm = $Dfm.summary
        dfm_exit_code = $DfmExit
        native_kicad_erc_drc = 'NOT_RUN_BY_THIS_SCRIPT'
        fabrication_release = 'NOT_RELEASED_FOR_FABRICATION'
    }
    $SummaryPath = Join-Path $ReportsDir 'prompt_to_dfm_summary.json'
    [System.IO.File]::WriteAllText(
        $SummaryPath,
        ($Summary | ConvertTo-Json -Depth 16),
        [System.Text.UTF8Encoding]::new($false)
    )

    Write-Host "`n========== RESULT ==========" -ForegroundColor Cyan
    Write-Host "Connectivity : $($Connectivity.summary.verdict) | pass=$($Connectivity.summary.pass) fail=$($Connectivity.summary.fail) unverified=$($Connectivity.summary.unverified)"
    Write-Host "DFM          : $($Dfm.summary.verdict) | pass=$($Dfm.summary.pass) fail=$($Dfm.summary.fail) unverified=$($Dfm.summary.unverified)"
    Write-Host 'LLM          : not called; this is the deterministic fixture baseline.' -ForegroundColor Yellow
    Write-Host 'KiCad ERC/DRC: not run by this script.' -ForegroundColor Yellow
    Write-Host 'Manufacturing: NOT RELEASED FOR FABRICATION.' -ForegroundColor Yellow
    Write-Host "Candidate PCB: $CandidateBoard"
    Write-Host "Routed PCB   : $RoutedBoard"
    Write-Host "DFM report   : $DfmText"
    Write-Host "DFM JSON     : $DfmJson"
    Write-Host "Summary      : $SummaryPath"
    Write-Host "Transcript   : $LogPath"

    if ($Dfm.summary.verdict -eq 'UNVERIFIED' -or [int]$Dfm.summary.unverified -gt 0) {
        Write-Host 'PIPELINE COMPLETE WITH UNVERIFIED DFM FINDINGS (expected for this prototype).' -ForegroundColor Yellow
    }
    else {
        Write-Host 'PIPELINE COMPLETE: DFM PASS. This is not a fabrication release.' -ForegroundColor Green
    }
}
finally {
    if ($TranscriptStarted) {
        Stop-Transcript | Out-Null
    }
}
