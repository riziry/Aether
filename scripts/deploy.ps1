# SPDX-License-Identifier: GPL-3.0-or-later
# Copies the Qt runtime (DLLs, plugins, QML modules) and, for MinGW builds, the compiler runtime next to
# Aether.exe so the build output runs without a Qt installation on PATH.
#
#   scripts\deploy.ps1 -Build build\local -QtBin C:\Qt\6.12.1\mingw_64\bin [-MinGWBin C:\Qt\Tools\mingw1510_64\bin]
param(
    [string]$Build = "build\local",
    [string]$QtBin = $env:AETHER_QT_BIN,
    [string]$MinGWBin = ""
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
if (-not $QtBin) { throw "Pass -QtBin <Qt>\bin or set AETHER_QT_BIN" }
$exe = Join-Path $root "$Build\bin\Aether.exe"
if (-not (Test-Path $exe)) { throw "not found: $exe (build first)" }
if ($MinGWBin) { $env:PATH = "$MinGWBin;$env:PATH" }
$env:PATH = "$QtBin;$env:PATH"
& (Join-Path $QtBin 'windeployqt.exe') --qmldir (Join-Path $root 'src\app\qml') --no-translations --compiler-runtime $exe
if ($LASTEXITCODE -ne 0) { throw "windeployqt failed" }
Write-Output "Deployed: $exe"
