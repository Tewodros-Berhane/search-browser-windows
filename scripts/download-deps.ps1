# Downloads Microsoft.Web.WebView2 NuGet package into deps/webview2/ without requiring NuGet CLI.
param(
    [string]$WebView2Version = "1.0.2903.40"
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$dest = Join-Path $root "deps\webview2"
$nupkg = Join-Path $root "deps\webview2.zip"

New-Item -ItemType Directory -Force -Path (Join-Path $root "deps") | Out-Null

if (Test-Path (Join-Path $dest "build\native\include\WebView2.h")) {
    Write-Host "WebView2 SDK already present at $dest"
    exit 0
}

$url = "https://www.nuget.org/api/v2/package/Microsoft.Web.WebView2/$WebView2Version"
Write-Host "Downloading Microsoft.Web.WebView2 $WebView2Version ..."
Invoke-WebRequest -Uri $url -OutFile $nupkg
if (Test-Path $dest) { Remove-Item -Recurse -Force $dest }
Expand-Archive -Path $nupkg -DestinationPath $dest -Force
Remove-Item $nupkg -Force
Write-Host "WebView2 SDK unpacked to $dest"
