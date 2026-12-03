# SPDX-License-Identifier: GPL-3.0-or-later
# Builds the Windows installer: dist\v<version>\AETHER-Setup-<version>.exe (+ a SHA-256 checksum file).
#
#   installer\build-installer.ps1 -QtBin C:\Qt\6.12.1\mingw_64\bin -MinGWBin C:\Qt\Tools\mingw1510_64\bin [-Build build\local]
#
# 1. stages Aether.exe and aether-cli.exe with their Qt and compiler runtime (windeployqt) in build\stage\AETHER;
# 2. compiles the setup program (installer\setup.cpp: plain Win32, statically linked, no other DLLs);
# 3. packs the staged folder into it (LZMS-compressed payload appended to the setup program).
param(
    [string]$QtBin = $env:AETHER_QT_BIN,
    [string]$MinGWBin = $env:AETHER_MINGW_BIN,
    [string]$Build = "build\local",
    [string]$Version = "1.0.0"
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
if (-not $QtBin -or -not $MinGWBin) { throw "Pass -QtBin <Qt>\bin and -MinGWBin <MinGW>\bin" }
$env:PATH = "$MinGWBin;$QtBin;$env:PATH"

$bin = Join-Path $root "$Build\bin"
foreach ($f in 'Aether.exe', 'aether-cli.exe') { if (-not (Test-Path (Join-Path $bin $f))) { throw "not found: $bin\$f (build first)" } }

# 1. stage
$stage = Join-Path $root "build\stage\AETHER"
if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
New-Item -ItemType Directory -Force $stage | Out-Null
Copy-Item (Join-Path $bin 'Aether.exe'), (Join-Path $bin 'aether-cli.exe') $stage
Copy-Item (Join-Path $root 'LICENSE'), (Join-Path $root 'THIRD_PARTY_LICENSES.md') $stage
& (Join-Path $QtBin 'windeployqt.exe') --qmldir (Join-Path $root 'src\app\qml') --no-translations --compiler-runtime (Join-Path $stage 'Aether.exe') | Out-Null
if ($LASTEXITCODE -ne 0) { throw "windeployqt failed" }

# 2. compile the setup program
$obj = Join-Path $root "build\installer"
New-Item -ItemType Directory -Force $obj | Out-Null
Push-Location (Join-Path $root 'installer')
try {
    & windres setup.rc -O coff -o (Join-Path $obj 'setup_res.o')
    if ($LASTEXITCODE -ne 0) { throw "windres failed" }
    & g++ -std=c++20 -O2 -s -static -municode -mwindows -Wall setup.cpp (Join-Path $obj 'setup_res.o') `
        -lcomctl32 -lole32 -luuid -lshell32 -lcabinet -ladvapi32 -o (Join-Path $obj 'setup-stub.exe')
    if ($LASTEXITCODE -ne 0) { throw "compiling setup.cpp failed" }
} finally { Pop-Location }

# 3. pack
$dist = Join-Path $root "dist\v$Version"
New-Item -ItemType Directory -Force $dist | Out-Null
$out = Join-Path $dist "AETHER-Setup-$Version.exe"
$p = Start-Process -FilePath (Join-Path $obj 'setup-stub.exe') -ArgumentList @('--pack', "`"$stage`"", "`"$out`"") -PassThru -Wait -NoNewWindow
if ($p.ExitCode -ne 0) { throw "packing failed ($($p.ExitCode))" }
$hash = (Get-FileHash $out -Algorithm SHA256).Hash.ToLower()
Set-Content -Path "$out.sha256" -Value "$hash  AETHER-Setup-$Version.exe" -Encoding ascii
$staged = (Get-ChildItem $stage -Recurse -File | Measure-Object Length -Sum)
Write-Output ("Installer: {0} ({1:N1} MB; {2} files, {3:N1} MB installed)" -f $out, ((Get-Item $out).Length / 1MB), $staged.Count, ($staged.Sum / 1MB))
Write-Output "SHA-256:   $hash"
