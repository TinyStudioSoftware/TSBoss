# deploy.ps1 — build a fresh SELF-CONTAINED portable copy in .\deploy
#
# Use this only when you want a standalone TSBoss.exe to share or run without
# Qt on PATH. For everyday testing of your own changes, use .\run.ps1 instead
# (it runs build-win directly and is much faster — no DLL bundling).
#
# Closes TSBoss first if it is running from build-win\ or deploy\ (a running
# .exe can't be rebuilt/overwritten). An installed TSBoss is left open.

$ErrorActionPreference = 'Stop'

# Paths are relative to this script, so the repo can live on any drive.
$Root      = $PSScriptRoot
$BuildDir  = Join-Path $Root 'build-win'
$BuildExe  = Join-Path $BuildDir 'TSBoss.exe'
$DeployDir = Join-Path $Root 'deploy'
$DeployExe = Join-Path $DeployDir 'TSBoss.exe'
$QtBin     = 'C:\Qt\6.8.3\mingw_64\bin'
$WinDeploy = Join-Path $QtBin 'windeployqt6.exe'

# CMake, Ninja and MinGW live under C:\Qt\Tools (not on the system PATH), so
# put them on PATH for this script only.
$ToolBins = @('C:\Qt\Tools\CMake_64\bin', 'C:\Qt\Tools\Ninja', 'C:\Qt\Tools\mingw1310_64\bin')
$env:PATH = (@($ToolBins | Where-Object { Test-Path $_ }) + $env:PATH) -join ';'

# 1. Close the two exes this script writes, if they are running (so the build
# can relink and the deploy exe can be overwritten). Any other TSBoss — an
# installed copy, say — does not get in the way, and force-closing it would
# throw away unsaved work for nothing.
$ours = @($BuildExe, $DeployExe)
$running = @(Get-Process TSBoss -ErrorAction SilentlyContinue |
             Where-Object { $_.Path -and ($ours -contains $_.Path) })
if ($running) {
    Write-Host 'Closing running build/deploy copy of TSBoss...' -ForegroundColor Yellow
    $running | Stop-Process -Force
    $running | Wait-Process -Timeout 5 -ErrorAction SilentlyContinue
}

# 2. Build the latest
Write-Host 'Building...' -ForegroundColor Cyan
cmake --build $BuildDir --parallel
if ($LASTEXITCODE -ne 0) {
    Write-Host "Build FAILED (exit $LASTEXITCODE) - deploy aborted." -ForegroundColor Red
    exit $LASTEXITCODE
}

# 3. Copy the fresh exe into deploy
if (-not (Test-Path $DeployDir)) { New-Item -ItemType Directory -Path $DeployDir | Out-Null }
Write-Host 'Copying latest exe into deploy...' -ForegroundColor Cyan
Copy-Item $BuildExe $DeployExe -Force

# 3b. Bundle Resources: only what the app opens, named one by one. The folder
# also holds working files (papers, driver lists) that must not be shipped, so
# never copy it whole. Installer picks this up via deploy\*.
$Shipped = @('Thiele-Small Report (interactive).html')   # the Educate button
Write-Host 'Copying Resources...' -ForegroundColor Cyan
$DeployRes = Join-Path $DeployDir 'Resources'
if (Test-Path $DeployRes) { Remove-Item $DeployRes -Recurse -Force }
New-Item -ItemType Directory -Path $DeployRes | Out-Null
foreach ($name in $Shipped) {
    Copy-Item -LiteralPath (Join-Path (Join-Path $Root 'Resources') $name) -Destination $DeployRes
}

# 4. Top up the bundled Qt DLLs/plugins (idempotent — safe to re-run)
Write-Host 'Running windeployqt...' -ForegroundColor Cyan
$env:PATH = "$QtBin;$env:PATH"
# windeployqt emits warnings on stderr (e.g. missing dxcompiler.dll, which this
# app doesn't use). Under ErrorActionPreference=Stop those abort the script, so
# relax it for this call and judge success by the exit code alone.
$ErrorActionPreference = 'Continue'
& $WinDeploy --release --no-translations $DeployExe 2>&1 | ForEach-Object { "$_" }
$ErrorActionPreference = 'Stop'
if ($LASTEXITCODE -ne 0) {
    Write-Host "windeployqt FAILED (exit $LASTEXITCODE)." -ForegroundColor Red
    exit $LASTEXITCODE
}

Write-Host "Deploy refreshed: $DeployExe" -ForegroundColor Green
