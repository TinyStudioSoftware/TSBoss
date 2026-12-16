# run.ps1 — TSBoss Windows dev loop: stop -> build -> launch
# Usage:  .\run.ps1
# After any code change, run this. It closes the dev build if it is running
# (so the .exe isn't locked), rebuilds, and relaunches only if the build
# succeeded. An installed TSBoss, or the portable copy in deploy\, is left open.

$ErrorActionPreference = 'Stop'

# Paths are relative to this script, so the repo can live on any drive.
$Root     = $PSScriptRoot
$BuildDir = Join-Path $Root 'build-win'
$Exe      = Join-Path $BuildDir 'TSBoss.exe'
$QtBin    = 'C:\Qt\6.8.3\mingw_64\bin'

# CMake, Ninja and MinGW live under C:\Qt\Tools (not on the system PATH), so
# put them on PATH for this script only.
$ToolBins = @('C:\Qt\Tools\CMake_64\bin', 'C:\Qt\Tools\Ninja', 'C:\Qt\Tools\mingw1310_64\bin')
$env:PATH = (@($ToolBins | Where-Object { Test-Path $_ }) + $env:PATH) -join ';'

# 0. Sanity: is the build configured? (fresh clone won't have a cache yet)
if (-not (Test-Path (Join-Path $BuildDir 'CMakeCache.txt'))) {
    Write-Host "No build configured at $BuildDir." -ForegroundColor Red
    Write-Host "Run the one-time configure step first:" -ForegroundColor Yellow
    Write-Host "  & 'C:\Qt\Tools\CMake_64\bin\cmake.exe' -S '$Root' -B '$BuildDir' -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=C:/Qt/6.8.3/mingw_64 -DCMAKE_CXX_COMPILER=C:/Qt/Tools/mingw1310_64/bin/g++.exe -DCMAKE_MAKE_PROGRAM=C:/Qt/Tools/Ninja/ninja.exe"
    exit 1
}

# 1. Close the dev build if it is running (Windows locks a running .exe -> the
# link step fails). Only the exe this script rebuilds is closed: any other
# TSBoss (an installed copy, the portable one in deploy\) does not get in the
# way, and force-closing it would throw away unsaved work for nothing.
$running = @(Get-Process TSBoss -ErrorAction SilentlyContinue |
             Where-Object { $_.Path -and ($_.Path -ieq $Exe) })
if ($running) {
    Write-Host 'Closing running dev build...' -ForegroundColor Yellow
    $running | Stop-Process -Force
    $running | Wait-Process -Timeout 5 -ErrorAction SilentlyContinue
}

# 2. Build
Write-Host 'Building...' -ForegroundColor Cyan
cmake --build $BuildDir --parallel
if ($LASTEXITCODE -ne 0) {
    Write-Host "Build FAILED (exit $LASTEXITCODE) - not launching." -ForegroundColor Red
    exit $LASTEXITCODE
}

# 3. Launch (Qt DLLs must be on PATH or the exe exits with 0xC0000135)
Write-Host 'Launching TSBoss...' -ForegroundColor Green
$env:PATH = "$QtBin;$env:PATH"
Start-Process -FilePath $Exe
