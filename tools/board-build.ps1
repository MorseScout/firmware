[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidateSet('waveshare', 'elecrow')]
    [string]$Board,

    [ValidateSet('reconfigure', 'build', 'verify')]
    [string]$Action = 'build',

    # Opt-in battery-calibration power test harness (Elecrow only). Builds in
    # build-<board>-powertest and is never a release.
    [switch]$PowerTest,

    # Battery-only failure capture. Journals estimator, reset, heap and Wi-Fi
    # evidence to SD while suppressing automatic battery-triggered sleep.
    [switch]$BatteryDiagnostic,

    # Issue #97 controlled A/B images. The variants differ only in the
    # retained C6_EN level during deep sleep.
    [ValidateSet('On', 'Off')]
    [string]$C6SleepVariant,

    # Online Room spike (ticket 13, Elecrow only): a Vail repeater client that
    # connects while Send Practice is open. Builds in build-elecrow-online-room
    # and is never a release.
    [switch]$OnlineRoom,

    # Online Room spike: the repeater URL, including ?repeater=<room>.
    [string]$OnlineRoomUrl = 'wss://vailmorse.com/chat?repeater=MorseScoutTest',

    # Online Room spike: do not play the device's own echo (two-device test
    # or a public room). By default the echo plays, for the round-trip test.
    [switch]$NoLoopback
)

$ErrorActionPreference = 'Stop'

# Git Bash (MSYS) injects MSYSTEM into every Windows process it starts. With
# it set, ESP-IDF v6.0.1's idf.py warns "MSys/Mingw is no longer supported",
# builds nothing and still exits 0. That would look like a successful build,
# so clear it for this process before idf.py runs.
if (Test-Path Env:MSYSTEM) {
    Write-Warning "Ignoring MSYSTEM=$env:MSYSTEM inherited from an MSYS/Git Bash parent"
    Remove-Item Env:MSYSTEM
}

$projectRoot = Split-Path -Parent $PSScriptRoot
$buildDirectory = Join-Path $projectRoot "build-$Board"
$extraArguments = @()
if (@($PowerTest.IsPresent, $BatteryDiagnostic.IsPresent, [bool]$C6SleepVariant,
       $OnlineRoom.IsPresent).Where({ $_ }).Count -gt 1) {
    throw "PowerTest, BatteryDiagnostic, C6SleepVariant and OnlineRoom select different diagnostic builds"
}
if ($OnlineRoom) {
    if ($Board -ne 'elecrow') {
        throw "The Online Room spike is Elecrow-only"
    }
    if ($Action -eq 'verify') {
        throw "An Online Room spike build is never a release"
    }
    if ($OnlineRoomUrl -notmatch '^wss://[^\s"]+\?repeater=[A-Za-z0-9_-]+$') {
        throw "OnlineRoomUrl must be wss://<host>/chat?repeater=<room>"
    }
    $buildDirectory = Join-Path $projectRoot "build-$Board-online-room"
    $loopback = if ($NoLoopback) { '0' } else { '1' }
    $extraArguments = @('-D', 'MORSESCOUT_ONLINE_ROOM=ON',
                        '-D', "MORSESCOUT_ONLINE_ROOM_URL=$OnlineRoomUrl",
                        '-D', "MORSESCOUT_ONLINE_ROOM_LOOPBACK=$loopback")
} elseif ($NoLoopback -or $PSBoundParameters.ContainsKey('OnlineRoomUrl')) {
    throw "OnlineRoomUrl and NoLoopback apply only with -OnlineRoom"
}
if ($BatteryDiagnostic) {
    if ($Board -ne 'elecrow') {
        throw "The battery diagnostic is Elecrow-only"
    }
    if ($Action -eq 'verify') {
        throw "A battery diagnostic build is never a release"
    }
    $buildDirectory = Join-Path $projectRoot "build-$Board-battery-diagnostic"
    $extraArguments = @('-D', 'MORSESCOUT_BATTERY_DIAGNOSTIC=ON')
}
if ($PowerTest) {
    if ($Board -ne 'elecrow') {
        throw "The power test harness is Elecrow-only"
    }
    if ($Action -eq 'verify') {
        throw "A power test build is never a release; verify the normal build instead"
    }
    $buildDirectory = Join-Path $projectRoot "build-$Board-powertest"
    $extraArguments = @('-D', 'MORSESCOUT_POWER_TEST=ON')
}
if ($C6SleepVariant) {
    if ($Board -ne 'elecrow') {
        throw "C6 sleep diagnostic variants are Elecrow-only"
    }
    if ($Action -eq 'verify') {
        throw "A C6 sleep diagnostic build is never a release"
    }
    $variantName = $C6SleepVariant.ToLowerInvariant()
    $buildDirectory = Join-Path $projectRoot "build-$Board-c6-$variantName"
    $cmakeVariant = if ($C6SleepVariant -eq 'On') { 'C6_ON' } else { 'C6_OFF' }
    $extraArguments = @('-D', "MORSESCOUT_C6_SLEEP_VARIANT=$cmakeVariant")
}

Push-Location $projectRoot
try {
    if ($Action -eq 'verify') {
        & py -m unittest discover -s tests -p 'test_*.py'
        if ($LASTEXITCODE -ne 0) {
            throw "Host tests failed with exit code $LASTEXITCODE"
        }
        & py (Join-Path $PSScriptRoot 'verify_board_release.py') --board $Board
        if ($LASTEXITCODE -ne 0) {
            throw "Release verification failed for $Board with exit code $LASTEXITCODE"
        }
        return
    }
    & idf.py -B $buildDirectory -D "BOARD_PROFILE=$Board" @extraArguments $Action
    if ($LASTEXITCODE -ne 0) {
        throw "ESP-IDF $Action failed for $Board with exit code $LASTEXITCODE"
    }
} finally {
    Pop-Location
}
