[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Initialize-Utf8.ps1')
$projectRoot = Split-Path -Parent $PSScriptRoot
$cmake = Join-Path $projectRoot '.tools/build-venv/Scripts/cmake.exe'
if (-not (Test-Path -LiteralPath $cmake)) { $cmake = (Get-Command cmake -ErrorAction Stop).Source }
$ctest = Join-Path (Split-Path -Parent $cmake) 'ctest.exe'
Push-Location $projectRoot
try {
    & $cmake --preset windows-x64
    if ($LASTEXITCODE -ne 0) { throw 'AutoHouse configure failed.' }
    & $cmake --build --preset release --parallel
    if ($LASTEXITCODE -ne 0) { throw 'AutoHouse build failed.' }
    & $ctest --preset release
    if ($LASTEXITCODE -ne 0) { throw 'AutoHouse tests failed.' }
} finally { Pop-Location }
Write-Host 'AutoHouse 构建与检查通过。产物：build/autohouse/Release'
