#requires -Version 7.5
[CmdletBinding()]
param([Parameter(Mandatory)][ValidateSet('check','install','pause','resume','uninstall','report','desk','set-display','restore-display')][string]$Action,
    [string]$GameDirectory,[string]$SaveId,[string]$Snapshot,[string]$Request,[string]$Daily,[string]$Catalog,[string]$RestoreManifest)
$ErrorActionPreference='Stop'
. "$PSScriptRoot/Initialize-Utf8.ps1"
$root=Split-Path $PSScriptRoot
$python=(Get-Command python.exe -CommandType Application -ErrorAction Stop | Select-Object -First 1).Source
& $python -B -c 'import sys;sys.exit(sys.version_info<(3,11))'
if($LASTEXITCODE){throw '需要 Python 3.11 或更高版本。'}
if($Action -notin 'uninstall','restore-display'){
    foreach($lib in 'MSVCP140.dll','VCRUNTIME140.dll','VCRUNTIME140_1.dll'){
        if(!(Test-Path -LiteralPath "$env:SystemRoot/System32/$lib" -PathType Leaf)){throw "缺少 Microsoft Visual C++ x64 运行库 $lib"}
    }
}
if($Action -eq 'desk'){
    & "$PSScriptRoot/Start-Desk.ps1" -Snapshot $Snapshot -GameDirectory $GameDirectory -Catalog $Catalog -Daily $Daily
    return
}
if($Action -eq 'report'){
    if(!$Snapshot){throw '请指定只读快照。'}
    $params=@($Snapshot)
    if($Request){$params+=@('--request',$Request)}
    if($Daily){$params+=@('--daily',$Daily)}
    if($Catalog){$params+=@('--catalog',$Catalog)}
    & $python -B -X utf8 "$root/tools/House.py" @params
    if($LASTEXITCODE){throw '读取报告失败。'}
    return
}
if(Get-Process -Name Mewgenics -ErrorAction SilentlyContinue){throw '请先正常退出游戏。'}
if($Action -eq 'restore-display'){
    if(!$RestoreManifest){throw '需要原套装清单。'}
    & "$PSScriptRoot/Install-SetDisplay.ps1" -RestoreManifest $RestoreManifest
    return
}
if(!$GameDirectory){throw '缺少游戏目录。'}
$game=(Resolve-Path -LiteralPath $GameDirectory).Path
if($Action -eq 'set-display'){
    $manifest=Get-Content "$root/package.json" -Raw | ConvertFrom-Json
    if((Get-FileHash -LiteralPath "$game/Mewgenics.exe").Hash -ine $manifest.executable_sha256){throw '不支持的游戏版本。'}
    $work="$root/local/display/$([guid]::NewGuid())"
    & $python -B -X utf8 "$PSScriptRoot/Extract-Catalog.py" --archive "$game/resources.gpak" --output "$work/resources"
    if($LASTEXITCODE){throw '提取失败。'}
    & $python -B -X utf8 "$PSScriptRoot/Build-Catalog.py" --resources "$work/resources" --build-id $manifest.game_build_id --output "$work/catalog.json"
    if($LASTEXITCODE){throw '目录生成失败。'}
    $aliasArgs=@()
    $existing=Join-Path $game 'data/text/combined.csv'
    if((Test-Path -LiteralPath $existing) -and ((Get-Content -LiteralPath $existing -Encoding utf8 -TotalCount 1) -split ',') -ccontains 'zh'){
        $aliasArgs+='--official-alias'
    }
    & $python -B -X utf8 "$PSScriptRoot/Build-SetDisplay.py" --resources "$work/resources" --catalog "$work/catalog.json" --output "$work/display" @aliasArgs
    if($LASTEXITCODE){throw '套装显示生成失败。'}
    & "$PSScriptRoot/Install-SetDisplay.ps1" -GameDirectory $game -LooseDirectory "$work/display-loose"
    return
}
if(!$SaveId -and $Action -ne 'uninstall'){throw '请明确选择存档文件名。'}
& $python -B -X utf8 "$PSScriptRoot/Player.py" $Action $game "$SaveId"
if($LASTEXITCODE){throw '未完成。请按上方提示核对安装记录。'}
