[CmdletBinding()]
param([Parameter(Mandatory)][string]$ManifestPath)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Initialize-Utf8.ps1')
if (Get-Process -Name Mewgenics -ErrorAction SilentlyContinue) { throw '请先退出游戏，再恢复部署。' }
$manifest = Get-Content -Raw -LiteralPath $ManifestPath -Encoding utf8 | ConvertFrom-Json
$gameRoot = (Resolve-Path -LiteralPath $manifest.game_directory).Path.TrimEnd('\')
if (-not (Test-Path -LiteralPath (Join-Path $gameRoot 'Mewgenics.exe'))) { throw '清单中的游戏目录无效。' }
$allowed = & (Join-Path $PSScriptRoot 'Get-DevDeploymentFiles.ps1')
$toRemove = foreach ($entry in $manifest.files) {
    if ($entry.relative_path -notin $allowed) { throw '清单含有不属于本次开发部署的路径。' }
    $target = [IO.Path]::GetFullPath((Join-Path $gameRoot $entry.relative_path))
    if (-not $target.StartsWith($gameRoot + '\', [StringComparison]::OrdinalIgnoreCase)) { throw '文件路径超出游戏目录。' }
    if (Test-Path -LiteralPath $target) {
        if ((Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash -ne $entry.sha256) { throw "文件已变化，保留并停止恢复：$target" }
        $target
    }
}
foreach ($target in $toRemove) { Remove-Item -LiteralPath $target }
Write-Host '已移除清单中的开发部署文件。存档备份和诊断日志已保留。'
