# SPDX-License-Identifier: CC0-1.0
[CmdletBinding()]
param(
    [ValidateSet("Debug", "Release")]
    [string]$Configuration = "Release",
    [string]$BuildDirectory = "build-windows",
    [string]$InstallDirectory = "dist-windows",
    [string]$Generator = "Ninja",
    [string]$FfmpegExecutable = ""
)

$ErrorActionPreference = "Stop"
$sourceDirectory = Split-Path -Parent $PSScriptRoot
$buildPath = Join-Path $sourceDirectory $BuildDirectory
$installPath = Join-Path $sourceDirectory $InstallDirectory

cmake -S $sourceDirectory -B $buildPath -G $Generator `
    -DCMAKE_BUILD_TYPE=$Configuration `
    -DCMAKE_INSTALL_PREFIX=$installPath
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

cmake --build $buildPath --config $Configuration
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

cmake --install $buildPath --config $Configuration
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$application = Get-ChildItem $installPath -Filter "onvifviewer.exe" -Recurse |
    Select-Object -First 1
if (-not $application) {
    throw "onvifviewer.exe was not found below $installPath"
}

$deployQt = Get-Command windeployqt.exe -ErrorAction Stop
& $deployQt.Source --qmldir (Join-Path $sourceDirectory "src") `
    --no-translations $application.FullName
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

if ($FfmpegExecutable) {
    Copy-Item $FfmpegExecutable (Join-Path $application.DirectoryName "ffmpeg.exe")
}

Write-Host "Windows build created at $($application.DirectoryName)"
Write-Host "Keep the KDE Frameworks, Kirigami and KDSoap runtime DLLs from your build environment beside the executable."
