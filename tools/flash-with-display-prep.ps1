<#
.SYNOPSIS
Prepares the Morse Scout display, records the result on SD, then flashes it.

.DESCRIPTION
Sends the same panel-shutdown request used by the browser updater over the
USB TO UART port. The firmware acknowledges only after display preparation
has completed. An adjustable delay is then applied before esptool resets the
ESP32-P4 into its ROM loader.

.EXAMPLE
.\tools\flash-with-display-prep.ps1 -Port COM13 -PostPrepareDelayMs 750

.EXAMPLE
.\tools\flash-with-display-prep.ps1 -Port COM13 -PrepareOnly

.EXAMPLE
.\tools\flash-with-display-prep.ps1 -Port COM13 -PowerTest
Builds and flashes the battery-calibration power test firmware
(build-elecrow-powertest). Remove test-bench/power-test.json from the SD card
first: every boot during flashing would otherwise start, and use up, a run.

.NOTES
Builds always go through tools/board-build.ps1. A custom -BuildDirectory is
flash-only and therefore requires -SkipBuild.
#>

[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidatePattern('^COM[0-9]+$')][string]$Port,
    [ValidateRange(0, 10000)][int]$PostPrepareDelayMs = 750,
    [ValidateRange(100, 10000)][int]$AckTimeoutMs = 3000,
    [ValidateRange(0, 30000)][int]$OpenSettleMs = 5000,
    [ValidateRange(100, 5000)][int]$CommandRetryMs = 500,
    [ValidateRange(115200, 2000000)][int]$FlashBaud = 460800,
    [string]$BuildDirectory,
    [switch]$SkipBuild,
    [switch]$PowerTest,
    [switch]$PrepareOnly,
    [switch]$ContinueWithoutAck
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$repositoryRoot = Split-Path -Parent $PSScriptRoot
$customBuildDirectory = -not [string]::IsNullOrWhiteSpace($BuildDirectory)
if ($customBuildDirectory -and $PowerTest) {
    throw "-PowerTest selects build-elecrow-powertest; do not combine it with -BuildDirectory."
}
if ($customBuildDirectory -and -not $SkipBuild -and -not $PrepareOnly) {
    throw "-BuildDirectory is flash-only; add -SkipBuild, or omit it to build through tools/board-build.ps1."
}
if (-not $customBuildDirectory) {
    $buildName = if ($PowerTest) { 'build-elecrow-powertest' } else { 'build-elecrow' }
    $BuildDirectory = Join-Path $repositoryRoot $buildName
}
$BuildDirectory = [IO.Path]::GetFullPath($BuildDirectory)
$profile = 'C:\Espressif\tools\Microsoft.v6.0.1.PowerShell_profile.ps1'
if (-not (Test-Path -LiteralPath $profile -PathType Leaf)) {
    throw "ESP-IDF v6.0.1 profile not found: $profile"
}

$operation = if ($PrepareOnly) { 'display preparation' } else { 'display-prepared flash' }
Write-Host "Starting $operation on $Port..."

if ($PowerTest -and -not $PrepareOnly) {
    Write-Warning ("Power test firmware: remove test-bench/power-test.json from the SD card " +
        "before flashing. Every boot during and after flashing would otherwise start a run " +
        "and use up its run_id.")
}

if (-not $PrepareOnly -and -not $SkipBuild) {
    # Build through the board wrapper (AGENTS.md): it selects the profile and
    # build directory and clears MSYSTEM inherited from Git Bash.
    $boardBuild = Join-Path $PSScriptRoot 'board-build.ps1'
    $powerTestArgument = if ($PowerTest) { ' -PowerTest' } else { '' }
    $buildCommand = ". '$profile'; & '$boardBuild' -Board elecrow$powerTestArgument -Action build; exit `$LASTEXITCODE"
    & powershell.exe -ExecutionPolicy Bypass -NoProfile -Command $buildCommand
    if ($LASTEXITCODE -ne 0) {
        throw "ESP-IDF build failed with exit code $LASTEXITCODE."
    }
}

if (-not $PrepareOnly) {
    $flashArgs = Join-Path $BuildDirectory 'flash_args'
    if (-not (Test-Path -LiteralPath $flashArgs -PathType Leaf)) {
        throw "Flash arguments not found: $flashArgs. Build the Elecrow target first."
    }
}

$idfPython = 'C:\Espressif\tools\python\v6.0.1\venv\Scripts\python.exe'
$prepareHelper = Join-Path $PSScriptRoot 'send-display-prep.py'
if (-not (Test-Path -LiteralPath $idfPython -PathType Leaf)) {
    throw "ESP-IDF Python not found: $idfPython"
}
Write-Host "Preparing display and waiting for acknowledgement (port settle: $OpenSettleMs ms; acknowledgement timeout: $AckTimeoutMs ms)..."
& $idfPython $prepareHelper --port $Port --settle-ms $OpenSettleMs `
    --ack-timeout-ms $AckTimeoutMs --retry-ms $CommandRetryMs
$prepareExitCode = $LASTEXITCODE
if ($prepareExitCode -ne 0) {
    $message = "Display preparation failed with exit code $prepareExitCode."
    if (-not $ContinueWithoutAck) {
        throw $message
    }
    Write-Warning "$message Continuing because -ContinueWithoutAck was supplied."
}

if ($PostPrepareDelayMs -gt 0) {
    Write-Host "Waiting $PostPrepareDelayMs ms after preparation..."
    Start-Sleep -Milliseconds $PostPrepareDelayMs
}

if ($PrepareOnly) {
    Write-Host 'Preparation-only run complete. Reset the device to restore the display.' -ForegroundColor Yellow
    exit 0
}

$flashCommand = ". '$profile'; Set-Location -LiteralPath '$BuildDirectory'; python -m esptool --chip esp32p4 -p '$Port' -b $FlashBaud --before default-reset --after hard-reset write-flash '@flash_args'; exit `$LASTEXITCODE"
& powershell.exe -ExecutionPolicy Bypass -NoProfile -Command $flashCommand
if ($LASTEXITCODE -ne 0) {
    throw "esptool flash failed with exit code $LASTEXITCODE."
}
Write-Host 'Display-prepared flash completed.' -ForegroundColor Green
