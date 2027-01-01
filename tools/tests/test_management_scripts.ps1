[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$tools = Split-Path -Parent $PSScriptRoot
. (Join-Path $tools 'Initialize-Utf8.ps1')
. (Join-Path $tools 'Assert-ManagementPreview.ps1')
$root = Join-Path (Split-Path -Parent $tools) ('build/script-tests/' + [guid]::NewGuid().ToString('N'))
$game = Join-Path $root 'fixture'
$logs = Join-Path $game 'mod_logs/autohouse'
New-Item -ItemType Directory -Path $logs -Force | Out-Null

function Assert-RequestRejected([scriptblock]$Command, [string]$Reason) {
    try { & $Command } catch {
        if ($_.Exception.Message -notlike "*$Reason*") { throw }
        if (Test-Path -LiteralPath (Join-Path $logs 'management-request.json')) { throw 'Unexpected request published' }
        return
    }
    throw "Expected rejection $Reason"
}
$snapshot = @{management_ready=$true;source=@{session_id='99:1'};save_id='third.sav';day=547;state_version=3}
$snapshot | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $logs 'live-house.json') -Encoding utf8
$preview = Join-Path $root 'review.json'
$base = @{schema_version=1;session_id='99:1';save_id='third.sav';day=547;state_version=3;execute=$false}
$manual = $base + @{actions=@(@{kind='CleanPoop';subject_id='5'})}
$moves = $base + @{actions=@(@{kind='MoveCat'});planner_context=@{schema_version=1}}
$discard = $base + @{actions=@(@{kind='DiscardLiveCat'});selection_context=@{schema_version=1}}
Assert-AutoHousePreview $manual $snapshot Manual
Assert-AutoHousePreview $moves $snapshot RoomPlan
Assert-AutoHousePreview $discard $snapshot Disposition
Assert-AutoHousePreview ($base + @{actions=@();save_house=$true}) $snapshot Manual
Push-Location $root
try { Write-AutoHousePreview 'review.json' $discard } finally { Pop-Location }
$original = Get-Content -Raw -LiteralPath $preview
$script = Join-Path $tools 'Invoke-Management.ps1'
Assert-RequestRejected { & $script -GameDirectory $game -Execute -PreviewPath $preview } '类型与执行脚本'
Assert-RequestRejected { & (Join-Path $tools 'Invoke-RoomPlan.ps1') -GameDirectory $game -Execute -PreviewPath $preview } '类型与执行脚本'
Assert-RequestRejected { & $script -GameDirectory $game -Action SaveHouse -PreviewPath $preview } 'Open'
if ((Get-Content -Raw -LiteralPath $preview) -cne $original) { throw 'Existing preview overwritten' }
foreach ($key in 'day','save_id','state_version','session_id') {
    $stale = $discard.Clone()
    $stale[$key] = if ($key -in 'day','state_version') { 0 } else { 'other' }
    $stale | ConvertTo-Json -Depth 10 | Set-Content -LiteralPath $preview -Encoding utf8
    Assert-RequestRejected { & (Join-Path $tools 'Invoke-Disposition.ps1') -GameDirectory $game -Execute -PreviewPath $preview } '过期'
}
$manual | ConvertTo-Json -Depth 10 | Set-Content -LiteralPath $preview -Encoding utf8
Assert-RequestRejected { & $script -GameDirectory $game -Action SaveHouse -Execute -PreviewPath $preview } '指定动作'
Write-Host 'Validated preview types, identity, relative paths and no-overwrite behavior.'

# Only synthetic files in a private directory. The real EXE gate has its own test.
$sandbox = Join-Path $root 'tools'
$release = Join-Path $root 'build/autohouse/Release'
New-Item -ItemType Directory -Path $sandbox,$release,(Join-Path $game 'mods/autohouse-dev') -Force | Out-Null
foreach ($file in 'Deploy-DevMod.ps1','Get-DevDeploymentFiles.ps1','Initialize-Utf8.ps1','Restore-DevDeployment.ps1') {
    Copy-Item -LiteralPath (Join-Path $tools $file) -Destination $sandbox
}
'param($GameExecutable)' | Set-Content -LiteralPath (Join-Path $sandbox 'Validate-MewUi.ps1')
foreach ($file in 'version.dll','AutoHouse.dll') { 'fixture' | Set-Content -LiteralPath (Join-Path $release $file) }
'fixture' | Set-Content -LiteralPath (Join-Path $game 'Mewgenics.exe')
$deploy = Join-Path $sandbox 'Deploy-DevMod.ps1'
# The fixture does not use a game process.
& {
    function Get-Process { param($Name,$ErrorAction) }
    New-Item -ItemType Directory -Path "$root/config" | Out-Null
    '{"schema_version":1,"game_build_id":"27561992"}' | Set-Content "$root/config/runtime-target.json"
    $daily = Join-Path $root 'daily.json'
    $clean = Join-Path $root 'clean.json'
    $birth = Join-Path $root 'birth.json'
    '{"schema_version":1,"save_id":"third.sav","cleanup_dead":false,"cleanup_poop":false}' | Set-Content $clean
    '{"schema_version":1,"save_id":"third.sav","prefer_target_skills":true,"target_active_ids":["Blizzard"]}' | Set-Content $birth
    '{"schema_version":1,"policy":{},"planner":{},"samples":64,"rules":{"enhancements":{"prefer_target_skills":true,"target_active_ids":["Inferno"]}}}' | Set-Content $daily
    Assert-RequestRejected { & $deploy -GameDirectory $game -EnableManagement -CatalogPath "$root/config/runtime-target.json" -DailyCleanupConfigPath $clean -DailyPlanningConfigPath $daily -BirthEnhancementsPath $birth } 'target_active_ids'
    if (Test-Path -LiteralPath (Join-Path $game 'version.dll')) { throw 'Configuration mismatch was deployed' }
    foreach ($name in 'birth-enhancements','daily-planning','management','task-tracking') {
        $file = Join-Path $game "mods/autohouse-dev/$name.json"
        'previous deployment' | Set-Content -LiteralPath $file
        Assert-RequestRejected { & $deploy -GameDirectory $game } "$name.json"
        if ((Test-Path -LiteralPath (Join-Path $game 'version.dll')) -or
            (Get-Content -LiteralPath $file) -ne 'previous deployment') { throw 'Unexpected partial deployment' }
        Remove-Item -LiteralPath $file
    }
    & $deploy -GameDirectory $game -EnableNightObservation -EnableSaveObservation
    $path = (Get-ChildItem -LiteralPath (Join-Path $root 'local/deployments') -Recurse -Filter manifest.json).FullName
    $manifest = Get-Content -Raw -LiteralPath $path | ConvertFrom-Json
    if ($manifest.files.Count -ne 5) { throw 'Unexpected manifest size' }
    foreach ($entry in $manifest.files) {
        if ((Get-FileHash -LiteralPath (Join-Path $game $entry.relative_path)).Hash -ne $entry.sha256) {
            throw 'Fixture deployment content differs'
        }
    }
    & (Join-Path $sandbox 'Restore-DevDeployment.ps1') -ManifestPath $path
    foreach ($entry in $manifest.files) {
        if (Test-Path -LiteralPath (Join-Path $game $entry.relative_path)) { throw 'Fixture rollback incomplete' }
    }
}
Write-Host 'Validated stale deployment rejection, file readback and rollback.'

$furniture = $base + @{furniture_context=@{};actions=@(@{kind='StoreFurniture';subject_id='8';room_id='A';xy=@(-10,-11)})}
Assert-AutoHousePreview $furniture $snapshot Furniture
Assert-RequestRejected { Assert-AutoHousePreview $furniture $snapshot Manual } '预览类型'
$furniture.actions += $furniture.actions
Assert-RequestRejected { Assert-AutoHousePreview $furniture $snapshot Furniture } '预览类型'
