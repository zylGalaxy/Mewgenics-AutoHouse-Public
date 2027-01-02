[CmdletBinding(DefaultParameterSetName='Install')]
param(
    [Parameter(Mandatory,ParameterSetName='Install')][string]$GameDirectory,
    [Parameter(Mandatory,ParameterSetName='Install')][string]$LooseDirectory,
    [Parameter(Mandatory,ParameterSetName='Restore')][string]$RestoreManifest
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Initialize-Utf8.ps1')
if (Get-Process -Name Mewgenics -ErrorAction SilentlyContinue) { throw '请先正常退出游戏。' }
function Resolve-Target([string]$Root, [string]$Relative) {
    if ($Relative -cne 'data/text/combined.csv' -and $Relative -cnotmatch '^data/items/[A-Za-z0-9_-]+\.gon$') {
        throw "不允许的套装补丁路径：$Relative"
    }
    $target = [IO.Path]::GetFullPath((Join-Path $Root $Relative))
    if (-not $target.StartsWith($Root.TrimEnd('\') + '\', [StringComparison]::OrdinalIgnoreCase)) { throw '路径超出游戏目录。' }
    return $target
}
if ($PSCmdlet.ParameterSetName -eq 'Restore') {
    $manifestPath = (Resolve-Path -LiteralPath $RestoreManifest).Path
    $recordRoot = Split-Path -Parent $manifestPath
    $manifest = Get-Content -Raw -LiteralPath $manifestPath -Encoding utf8 | ConvertFrom-Json
    if ($manifest.schema_version -ne 1 -or $manifest.kind -cne 'autohouse_set_display') { throw '无效的套装补丁清单。' }
    $gameRoot = (Resolve-Path -LiteralPath $manifest.game_directory).Path
    $verified = @(foreach ($entry in $manifest.files) {
        $target = Resolve-Target $gameRoot $entry.relative_path
        if (-not (Test-Path -LiteralPath $target) -or (Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash -ne $entry.installed_sha256) {
            throw "文件已变化，保留并停止恢复：$target"
        }
        $original = Join-Path $recordRoot ('original/' + $entry.relative_path)
        if ($entry.existed -and (-not (Test-Path -LiteralPath $original) -or (Get-FileHash -LiteralPath $original -Algorithm SHA256).Hash -ne $entry.original_sha256)) {
            throw '原文件备份缺失或已变化。'
        }
        [pscustomobject]@{target=$target;original=$original;existed=$entry.existed}
    })
    foreach ($entry in $verified) {
        if ($entry.existed) { Copy-Item -LiteralPath $entry.original -Destination $entry.target -Force }
        else { Remove-Item -LiteralPath $entry.target }
    }
    Write-Host '套装显示补丁已恢复；原有本地化文件已还原，清单与备份保留。'
    return
}
$gameRoot = (Resolve-Path -LiteralPath $GameDirectory).Path
$looseRoot = (Resolve-Path -LiteralPath $LooseDirectory).Path
$packageFile=Join-Path (Split-Path $PSScriptRoot) 'package.json'
$package=if(Test-Path -LiteralPath $packageFile){Get-Content -Raw -LiteralPath $packageFile -Encoding utf8|ConvertFrom-Json}
if($package -and $package.edition -ceq 'user'){
    # Data-only patch. No runtime, loader or developer probes are installed here.
    $rules=Get-Content -LiteralPath (Join-Path (Split-Path $PSScriptRoot) 'config/rules-27561992.json') -Raw|ConvertFrom-Json
    if($package.game_build_id -cne $rules.game_build_id -or $package.executable_sha256 -ine $rules.executable_sha256 -or
        (Get-FileHash -LiteralPath (Join-Path $gameRoot 'Mewgenics.exe')).Hash -ine $rules.executable_sha256){
        throw '套装资源与游戏版本不一致。'
    }
}else{
    & (Join-Path $PSScriptRoot 'Validate-MewUi.ps1') -GameExecutable (Join-Path $gameRoot 'Mewgenics.exe')
}
$files = @(Get-ChildItem -LiteralPath $looseRoot -Recurse -File)
if (-not $files.Count) { throw '没有生成的套装补丁。' }
$prepared = @(foreach ($file in $files) {
    $relative = [IO.Path]::GetRelativePath($looseRoot, $file.FullName).Replace('\','/')
    $target = Resolve-Target $gameRoot $relative
    # Existing item overrides need a separate merge; never silently replace them.
    if ($relative -cne 'data/text/combined.csv' -and (Test-Path -LiteralPath $target)) { throw "已有物品覆盖，请先合并：$target" }
    [pscustomobject]@{relative=$relative;source=$file.FullName;target=$target}
})
$recordRoot = Join-Path (Split-Path -Parent $PSScriptRoot) ('local/deployments/' + (Get-Date -Format 'yyyyMMdd-HHmmss-fff') + '-setdisplay')
New-Item -ItemType Directory -Path $recordRoot | Out-Null
$entries = @(foreach ($file in $prepared) {
    $existed = Test-Path -LiteralPath $file.target
    $originalHash = $null
    if ($existed) {
        $original = Join-Path $recordRoot ('original/' + $file.relative)
        New-Item -ItemType Directory -Force (Split-Path -Parent $original) | Out-Null
        Copy-Item -LiteralPath $file.target -Destination $original
        $originalHash = (Get-FileHash -LiteralPath $original -Algorithm SHA256).Hash
    }
    [ordered]@{relative_path=$file.relative;existed=[bool]$existed;original_sha256=$originalHash;
        installed_sha256=(Get-FileHash -LiteralPath $file.source -Algorithm SHA256).Hash}
})
$manifestPath = Join-Path $recordRoot 'manifest.json'
[ordered]@{schema_version=1;kind='autohouse_set_display';game_directory=$gameRoot;files=$entries} |
    ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $manifestPath -Encoding utf8
foreach ($file in $prepared) {
    New-Item -ItemType Directory -Force (Split-Path -Parent $file.target) | Out-Null
    Copy-Item -LiteralPath $file.source -Destination $file.target -Force
}
Write-Host "已安装套装显示补丁。回滚清单：$manifestPath"
