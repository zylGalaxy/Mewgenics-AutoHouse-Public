#requires -Version 7.5
[CmdletBinding()]
param([string]$Snapshot,[string]$GameDirectory,[string]$Catalog,[string]$Daily,[string]$Previous,
      [string]$PoolStatus,[string]$BuildDirectory,[string]$Workspace)
$ErrorActionPreference='Stop'
. "$PSScriptRoot/Initialize-Utf8.ps1"
$root=Split-Path $PSScriptRoot
if(!$BuildDirectory){$BuildDirectory="$root/build/autohouse"}
$bin=(Resolve-Path "$BuildDirectory/Release").Path
$edition=(& "$bin/AutoHouseReview.exe" | ConvertFrom-Json).edition
if($LASTEXITCODE -or $edition -notin 'user','developer'){throw '无法核实版本。'}
if([bool]$Snapshot -eq [bool]$GameDirectory){throw '请选择一份完整快照或已部署的游戏目录。'}
$params=@('--bin',$bin)
if($GameDirectory){
    $user=$edition -eq 'user'
    $dir=if($user){'autohouse-user'}else{'autohouse'}
    $mod=if($user){'autohouse-user'}else{'autohouse-dev'}
    $Snapshot="$GameDirectory/mod_logs/$dir/live-house.json"
    if(!$Catalog){$Catalog="$GameDirectory/mods/$mod/catalog.json"}
    if(!$Daily -and (Test-Path "$GameDirectory/mods/$mod/daily-planning.json")){$Daily="$GameDirectory/mods/$mod/daily-planning.json"}
    $params+='--live'
}
if($Workspace){$params+=@('--data',$Workspace)}
if($Catalog){$params+=@('--catalog',$Catalog)}
if($Daily){$params+=@('--daily',$Daily)}
if($Previous){$params+=@('--previous',$Previous)}
if($PoolStatus){$params+=@('--status',$PoolStatus)}
& python -B -X utf8 "$PSScriptRoot/Desk.py" $Snapshot @params
if($LASTEXITCODE){throw '打开手册失败，请核对快照、版本和目录。'}
