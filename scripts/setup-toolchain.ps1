# Checks Windows C++20 build prerequisites and optionally installs missing ones via winget.
param(
    [switch]$Install
)

$ErrorActionPreference = "Stop"

function Test-Cmd($name) {
    return $null -ne (Get-Command $name -ErrorAction SilentlyContinue)
}

Write-Host "=== Checking Windows C++20 Toolchain ===" -ForegroundColor Cyan
$hasCMake = Test-Cmd "cmake"
$hasNinja = Test-Cmd "ninja"
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$hasVS = (Test-Path $vswhere) -and ((& $vswhere -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath) -ne $null)
$hasWV2Runtime = (Test-Path "HKLM:\SOFTWARE\WOW6432Node\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}") -or
                 (Test-Path "HKCU:\Software\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}")

Write-Host ("VS C++ Tools : " + ($(if ($hasVS) { "OK" } else { "MISSING" })))
Write-Host ("CMake        : " + ($(if ($hasCMake) { "OK" } else { "MISSING" })))
Write-Host ("Ninja        : " + ($(if ($hasNinja) { "OK" } else { "MISSING" })))
Write-Host ("WebView2 RT  : " + ($(if ($hasWV2Runtime) { "OK" } else { "MISSING" })))

if (-not $Install) {
    if (-not ($hasVS -and $hasCMake -and $hasNinja)) {
        Write-Host "`nRun with -Install to install missing tools via winget, or install manually:" -ForegroundColor Yellow
        if (-not $hasVS)    { Write-Host "  winget install Microsoft.VisualStudio.2022.BuildTools --override `"--wait --passive --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended`"" }
        if (-not $hasCMake) { Write-Host "  winget install Kitware.CMake" }
        if (-not $hasNinja) { Write-Host "  winget install Ninja-build.Ninja" }
    }
    exit 0
}

if (-not $hasVS) {
    winget install Microsoft.VisualStudio.2022.BuildTools --accept-package-agreements --accept-source-agreements --override "--wait --passive --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"
}
if (-not $hasCMake) {
    winget install Kitware.CMake --accept-package-agreements --accept-source-agreements
}
if (-not $hasNinja) {
    winget install Ninja-build.Ninja --accept-package-agreements --accept-source-agreements
}
if (-not $hasWV2Runtime) {
    winget install Microsoft.EdgeWebView2Runtime --accept-package-agreements --accept-source-agreements
}
