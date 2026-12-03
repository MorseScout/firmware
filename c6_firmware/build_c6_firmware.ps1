<#
.SYNOPSIS
  Builds the ESP32-C6 co-processor firmware (c6_hosted.bin) for this project.

.DESCRIPTION
  ESP-Hosted's co-processor application lives inside a managed component
  (managed_components/espressif__esp_hosted/slave; that folder name is
  Espressif's), which must stay pristine: editing it in place breaks the
  component manager's hashes and is silently destroyed by the next dependency
  update.

  So this script STAGES A COPY of that project into the build tree, applies
  our patches and extra sources to the copy, and builds that. The managed
  component is only ever read.

    managed_components/espressif__esp_hosted/slave ──copy──►  build/c6_stage
    c6_firmware/patches/*.patch                    ──apply──►      │
    c6_firmware/src/*                              ──add────►      │
                                                                   ▼
                                                   build/c6_build/network_adapter.bin
                                                                   │
                                                                   ▼
                                                   c6_firmware/c6_hosted.bin

  The Elecrow P4 build embeds this image. Install through the Diagnostics
  update screen; no C6 image needs to be copied onto the SD card.

.PARAMETER Clean
  Delete the staging and build directories first. Use after changing patches,
  sdkconfig, or the esp_hosted version.

.PARAMETER KeepBin
  Do not overwrite c6_firmware/c6_hosted.bin; leave the artifact in the build
  directory only. Useful for a build-only sanity check.

.PARAMETER ProductVersion
  Override only the staged product identifier, for an isolated acceptance build.
  Use -KeepBin to preserve the normal published image and version.txt.

.EXAMPLE
  .\c6_firmware\build_c6_firmware.ps1 -Clean
#>
[CmdletBinding()]
param(
    [switch]$Clean,
    [switch]$KeepBin,
    [string]$ProductVersion
)

$ErrorActionPreference = 'Stop'

$RepoRoot    = Split-Path -Parent $PSScriptRoot
$UpstreamSrc = Join-Path $RepoRoot 'managed_components\espressif__esp_hosted\slave'
$StageDir    = Join-Path $RepoRoot 'build\c6_stage'
$BuildDir    = Join-Path $RepoRoot 'build\c6_build'
$PatchDir    = Join-Path $PSScriptRoot 'patches'
$ExtraSrc    = Join-Path $PSScriptRoot 'src'
$Stage5Cfg   = Join-Path $PSScriptRoot 'sdkconfig.stage5'
$OutBin      = Join-Path $PSScriptRoot 'c6_hosted.bin'
if ([string]::IsNullOrWhiteSpace($ProductVersion)) {
    $ProductVersion = (Get-Content -LiteralPath (Join-Path $PSScriptRoot 'version.txt') -Raw).Trim()
}
if ($ProductVersion -notmatch '^MorseScout-C6-[0-9]{3,}$' -or $ProductVersion.Length -gt 31) {
    throw 'Invalid C6 product version; must fit the application descriptor.'
}
# Validate every directory used by recursive cleanup before doing any deletion.
$BuildRoot = [IO.Path]::GetFullPath((Join-Path $RepoRoot 'build')) + [IO.Path]::DirectorySeparatorChar
foreach ($candidate in @($StageDir, $BuildDir)) {
    if (-not [IO.Path]::GetFullPath($candidate).StartsWith($BuildRoot, [StringComparison]::OrdinalIgnoreCase)) {
        throw "Cleanup target is outside the project build directory: $candidate"
    }
}

if (-not (Test-Path $UpstreamSrc)) {
    throw "ESP-Hosted co-processor source not found at $UpstreamSrc - is espressif/esp_hosted installed?"
}
if (-not $env:IDF_PATH) {
    throw "ESP-IDF environment not active. Run the IDF export script first."
}

if ($Clean) {
    Write-Host "Cleaning staging and build directories..." -ForegroundColor Cyan
    foreach ($d in @($StageDir, $BuildDir)) {
        if (Test-Path $d) { Remove-Item -Recurse -Force $d }
    }
}

# --- 1. Stage a copy of the pristine co-processor project -----------------
Write-Host "Staging C6 project -> $StageDir" -ForegroundColor Cyan
if (Test-Path $StageDir) { Remove-Item -Recurse -Force $StageDir }
New-Item -ItemType Directory -Force -Path $StageDir | Out-Null
# -Exclude on Copy-Item is unreliable for directories, so copy then prune.
Copy-Item -Path (Join-Path $UpstreamSrc '*') -Destination $StageDir -Recurse -Force
foreach ($junk in @('build', 'sdkconfig', 'sdkconfig.old')) {
    $p = Join-Path $StageDir $junk
    if (Test-Path $p) { Remove-Item -Recurse -Force $p }
}

# --- 2. Apply our patches to the copy --------------------------------------
if (Test-Path $PatchDir) {
    $patches = Get-ChildItem -Path $PatchDir -Filter '*.patch' -ErrorAction SilentlyContinue |
               Sort-Object Name
    foreach ($p in $patches) {
        Write-Host "Applying patch: $($p.Name)" -ForegroundColor Cyan
        git apply --directory=(Resolve-Path -Relative $StageDir) --unsafe-paths $p.FullName
        if ($LASTEXITCODE -ne 0) { throw "Patch failed: $($p.Name)" }
    }
    if (-not $patches) { Write-Host "No patches to apply (clean upstream build)." }
}

# --- 3. Drop in our extra sources ------------------------------------------
# Our C6 sources plus the wire-format header shared with the host. The header
# is copied (not referenced) so the P4 and the C6 build the identical
# definition from one file in the host tree.
if (Test-Path $ExtraSrc) {
    $extras = Get-ChildItem -Path $ExtraSrc -File -ErrorAction SilentlyContinue
    foreach ($f in $extras) {
        Write-Host "Adding source: $($f.Name)" -ForegroundColor Cyan
        Copy-Item $f.FullName -Destination (Join-Path $StageDir 'main') -Force
    }
}
$sharedHdr = Join-Path $RepoRoot 'components\app_logic\include\wifi_cert_probe_msgs.h'
Copy-Item $sharedHdr -Destination (Join-Path $StageDir 'main') -Force
Write-Host "Adding shared header: wifi_cert_probe_msgs.h" -ForegroundColor Cyan

# --- 3b. Inject our sources + linker wrap into the C6 CMakeLists ----------
# The upstream main/CMakeLists.txt already ends with a target_link_libraries
# that wraps esp_wifi_init, so appending a second --wrap and our source is the
# same pattern the upstream project itself uses. Idempotent guard for reruns.
$cmakePath = Join-Path $StageDir 'main\CMakeLists.txt'
$cmake = Get-Content $cmakePath -Raw
if ($cmake -notmatch 'c6_stage5_tofu\.c') {
    Write-Host "Injecting Stage 5 TOFU into the C6 CMakeLists" -ForegroundColor Cyan
    $inject = @'

# --- Wi-Fi Stage 5: EAP server-certificate probe/pin (injected by build_c6_firmware.ps1) ---
target_sources(${COMPONENT_LIB} PRIVATE "c6_stage5_tofu.c")
# This component declares no explicit REQUIRES and does not expose mbedTLS's
# headers, which our verify callback needs. Pull the include dir the same way
# the file already resolves protocomm below. mbedTLS itself is already linked
# (the enterprise EAP client depends on it), so this only adds headers.
idf_component_get_property(mbedtls_dir mbedtls COMPONENT_DIR)
target_include_directories(${COMPONENT_LIB} PRIVATE
    "${mbedtls_dir}/mbedtls/include"
    "${mbedtls_dir}/mbedtls/tf-psa-crypto/include")
# Intercept the EAP adapter's authmode call so we can install a verify callback
# without forking wpa_supplicant. Same technique the line above uses for
# esp_wifi_init.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=mbedtls_ssl_conf_authmode")
'@
    Add-Content -Path $cmakePath -Value $inject -Encoding UTF8
}

# --- 3c. Call our init from the C6 app_main --------------------------------
# Anchored on the existing esp_hosted_coprocessor_init() call, which is the
# stable startup point the bundled examples also hook into.
$coprocPath = Join-Path $StageDir 'main\esp_hosted_coprocessor.c'
$coproc = Get-Content $coprocPath -Raw
if ($coproc -notmatch 'c6_stage5_tofu_init') {
    Write-Host "Injecting Stage 5 TOFU init into app_main" -ForegroundColor Cyan
    $anchor = "`tesp_hosted_coprocessor_init();"
    $replacement = @"
`tesp_hosted_coprocessor_init();

`t/* Wi-Fi Stage 5: arm the EAP certificate probe/pin handler (injected). */
`textern esp_err_t c6_stage5_tofu_init(void);
`t(void)c6_stage5_tofu_init();
"@
    if ($coproc -notmatch [regex]::Escape($anchor)) {
        throw "Anchor 'esp_hosted_coprocessor_init();' not found in esp_hosted_coprocessor.c - upstream layout changed."
    }
    # Replace only the FIRST occurrence.
    $idx = $coproc.IndexOf($anchor)
    $coproc = $coproc.Substring(0, $idx) + $replacement +
              $coproc.Substring($idx + $anchor.Length)
    Set-Content -Path $coprocPath -Value $coproc -Encoding UTF8 -NoNewline
}

# --- 4. Build ---------------------------------------------------------------
# Override only the staged application's identity, leaving the ESP-Hosted
# transport version macros intact for upstream compatibility checks.
$productCmakePath = Join-Path $StageDir 'CMakeLists.txt'
$productCmake = Get-Content -LiteralPath $productCmakePath -Raw
$productAnchor = 'include($ENV{IDF_PATH}/tools/cmake/project.cmake)'
if (-not $productCmake.Contains($productAnchor)) { throw 'C6 project version injection anchor missing.' }
$productCmake = $productCmake.Replace($productAnchor, "set(PROJECT_VER `"$ProductVersion`")`r`n$productAnchor")
Set-Content -LiteralPath $productCmakePath -Value $productCmake -Encoding UTF8 -NoNewline
# SDKCONFIG_DEFAULTS replaces IDF's automatic pickup of sdkconfig.defaults and
# sdkconfig.defaults.<target>, so all three must be listed, in order.
$defaults = @(
    'sdkconfig.defaults'
    'sdkconfig.defaults.esp32c6'
    'sdkconfig.stage5'
) -join ';'
Copy-Item $Stage5Cfg -Destination $StageDir -Force

Write-Host "Building C6 firmware (esp32c6)..." -ForegroundColor Cyan
$env:IDF_TARGET = 'esp32c6'
# idf.py writes progress AND harmless CMake deprecation warnings to stderr.
# Windows PowerShell 5.1 wraps every native-stderr line in a NativeCommandError,
# which $ErrorActionPreference='Stop' then treats as fatal — so a build that
# succeeded would "fail" on a warning. Judge the build by its exit code alone.
$prevEap = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
& idf.py -C $StageDir -B $BuildDir `
    "-DIDF_TARGET=esp32c6" `
    "-DSDKCONFIG=$BuildDir\sdkconfig" `
    "-DSDKCONFIG_DEFAULTS=$defaults" `
    build
$buildExit = $LASTEXITCODE
$ErrorActionPreference = $prevEap
Remove-Item Env:\IDF_TARGET -ErrorAction SilentlyContinue
if ($buildExit -ne 0) { throw "C6 build failed (exit $buildExit)." }

# --- 5. Publish the artifact ------------------------------------------------
$artifact = Join-Path $BuildDir 'network_adapter.bin'
if (-not (Test-Path $artifact)) { throw "Expected artifact not found: $artifact" }

$size = (Get-Item $artifact).Length
Write-Host ""
Write-Host "Built: $artifact ($size bytes)" -ForegroundColor Green

# Verify the two configs we actually depend on made it into the build. A silent
# default flip here would produce a C6 image that looks fine and quietly lacks
# the enterprise RPCs or the custom-RPC channel.
$cfg = Get-Content (Join-Path $BuildDir 'sdkconfig') -Raw
foreach ($req in @('CONFIG_ESP_WIFI_ENTERPRISE_SUPPORT=y',
                   'CONFIG_ESP_HOSTED_ALLOW_FULL_APP_DESC=y',
                   'CONFIG_ESP_HOSTED_ENABLE_PEER_DATA_TRANSFER=y')) {
    if ($cfg -match [regex]::Escape($req)) {
        Write-Host "  OK  $req" -ForegroundColor Green
    } else {
        Write-Host "  MISSING  $req" -ForegroundColor Red
        throw "Required C6 config missing: $req"
    }
}

if (-not $KeepBin) {
    Copy-Item $artifact -Destination $OutBin -Force
    Write-Host ""
    Write-Host "Published -> $OutBin" -ForegroundColor Green
    Write-Host "Deploy: rebuild/flash P4, then use Diagnostics > Update C6 Firmware." -ForegroundColor Yellow
}
