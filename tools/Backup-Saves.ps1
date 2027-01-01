[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Destination,
    [switch]$VerifyHash
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Initialize-Utf8.ps1')
if (Get-Process -Name Mewgenics -ErrorAction SilentlyContinue) { throw '游戏仍在运行，停止存档备份；请正常退出后重试。' }
$saveRoot = Join-Path $env:APPDATA 'Glaiel Games/Mewgenics'
if (-not (Test-Path -LiteralPath $saveRoot)) { throw '没有找到存档目录。' }
if (Test-Path -LiteralPath $Destination) { throw '备份目录已经存在，不覆盖旧备份。' }
$sourceFiles = @(Get-ChildItem -LiteralPath $saveRoot -Recurse -File -Force)
if (-not $sourceFiles.Count) { throw '存档目录为空。' }
New-Item -ItemType Directory -Force (Split-Path -Parent ([IO.Path]::GetFullPath($Destination))) | Out-Null
Copy-Item -LiteralPath $saveRoot -Destination $Destination -Recurse -Force
$destinationRoot = (Resolve-Path -LiteralPath $Destination).Path
$copies = @(Get-ChildItem -LiteralPath $destinationRoot -Recurse -File -Force)
if ($sourceFiles.Count -ne $copies.Count) { throw '备份文件数量不一致。' }
$entries = @(foreach ($file in $sourceFiles) {
    $relative = [IO.Path]::GetRelativePath($saveRoot, $file.FullName)
    $copyPath = Join-Path $destinationRoot $relative
    if ((Get-Item -LiteralPath $copyPath).Length -ne $file.Length) { throw "备份文件大小不一致：$relative" }
    $entry = [ordered]@{relative_path=$relative.Replace('\','/');size_bytes=$file.Length}
    if ($VerifyHash) {
        $expected = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash
        if ((Get-FileHash -LiteralPath $copyPath -Algorithm SHA256).Hash -ne $expected) { throw "备份内容校验失败：$relative" }
        $entry.sha256 = $expected
    }
    $entry
})
$manifest = [ordered]@{source_directory=$saveRoot;backup_directory=$destinationRoot;before_game_launch=$true;
    verification=$(if ($VerifyHash) {'sha256'} else {'file_count_and_sizes'});
    verified_at=(Get-Date -Format o);file_count=$entries.Count;total_bytes=($sourceFiles | Measure-Object Length -Sum).Sum;files=@($entries)}
$manifest | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath ($destinationRoot + '.manifest.json') -Encoding utf8
Write-Host "存档已备份，文件数量和大小一致：$($entries.Count) 个文件。位置：$destinationRoot"
