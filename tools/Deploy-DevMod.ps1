[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$GameDirectory,
    [string]$CatalogPath,
    [string]$SnapshotPolicyPath,
    [string]$TaskTrackingConfigPath,
    [string]$BirthEnhancementsPath,
    [string]$DailyCleanupConfigPath,
    [string]$DailyPlanningConfigPath,
    [switch]$EnableManagement,
    [switch]$EnableTestFoodRefill,
    [switch]$ExpeditionProbe,
    [string]$ExpeditionPoolPath,
    [switch]$ExpeditionPreviewOnly,
    [string]$ManagementSaveId,
    [string[]]$FurnitureRooms = @(),
    [switch]$EnablePlannerCoordination,
    [switch]$EnableLiveDisposition,
    [switch]$EnableReviewedPopulation,
    [switch]$DispositionPreviewOnly,
    [switch]$EnableNightObservation,
    [switch]$EnableSaveObservation,
    [switch]$BackupSaves
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Initialize-Utf8.ps1')
$projectRoot = Split-Path -Parent $PSScriptRoot
$gameRoot = (Resolve-Path -LiteralPath $GameDirectory).Path
if (-not (Test-Path -LiteralPath (Join-Path $gameRoot 'Mewgenics.exe'))) { throw '没有找到 Mewgenics.exe。' }
if (Get-Process -Name Mewgenics -ErrorAction SilentlyContinue) { throw '请先退出游戏，再部署开发版本。' }
& (Join-Path $PSScriptRoot 'Validate-MewUi.ps1') -GameExecutable (Join-Path $gameRoot 'Mewgenics.exe')
$release = Join-Path $projectRoot 'build/autohouse/Release'
$loader = Join-Path $release 'version.dll'
$mod = Join-Path $release 'AutoHouse.dll'
if (-not (Test-Path -LiteralPath $loader) -or -not (Test-Path -LiteralPath $mod)) { throw '请先运行 tools/Build.ps1。' }
$targets = @('version.dll', 'chainloader.ini', 'mods/autohouse-dev/AutoHouse.dll')
if ($EnableManagement -and -not $CatalogPath) { throw '启用 M1 管理需要 -CatalogPath。' }
if ($DispositionPreviewOnly -and (!$CatalogPath -or !$SnapshotPolicyPath -or $EnableManagement -or
    $ExpeditionProbe -or $ExpeditionPoolPath -or $BirthEnhancementsPath)) {throw '单猫只读预览需要独立的第三槽保护配置和目录。'}
if ($ExpeditionProbe -and (!$CatalogPath -or $EnableManagement -or $BirthEnhancementsPath)) {
    throw '出征候选群探针仅支持带目录的只读部署。'
}
if ($PSBoundParameters.ContainsKey('ManagementSaveId') -and
    (-not $EnableManagement -or $ManagementSaveId -cnotmatch '\A[A-Za-z0-9_.-]{1,96}\.sav\z')) {
    throw '管理存档范围需要 -EnableManagement 及明确的 .sav 存档 ID。'
}
if ($EnableTestFoodRefill -and (-not $EnableManagement -or $ManagementSaveId -cne 'steamcampaign03.sav')) {
    throw '测试补粮仅限显式启用管理的第三槽位。'
}
if ($FurnitureRooms.Count -and (-not $EnableManagement -or $ManagementSaveId -cne 'steamcampaign03.sav' -or $FurnitureRooms -contains '')) {
    throw '家具单步验收需要明确房间范围并启用第三槽管理。'
}
if ($EnablePlannerCoordination -and -not $EnableManagement) { throw '规划动作协调需要显式 -EnableManagement。' }
if ($EnableReviewedPopulation -and (!$EnableManagement -or $EnableLiveDisposition -or $ManagementSaveId -cne 'autohouseqa03.sav' -or !$DailyPlanningConfigPath -or !$TaskTrackingConfigPath -or !$SnapshotPolicyPath)){
    throw '独立验收批次必须使用专用副本、任务台账、保护策略和单独的确认模式。'
}
if ($EnableLiveDisposition -and -not $EnableManagement) { throw '活猫处置需要显式 -EnableManagement。' }
if ($DailyCleanupConfigPath -and -not $EnableManagement) { throw '每日清理需要显式 -EnableManagement。' }
if ($DailyPlanningConfigPath -and -not $DailyCleanupConfigPath) { throw '每日规划需要同一存档的每日清理配置。' }
if ($CatalogPath) {
    $CatalogPath = (Resolve-Path -LiteralPath $CatalogPath).Path
    $catalog = Get-Content -Raw -LiteralPath $CatalogPath -Encoding utf8 | ConvertFrom-Json
    $target = Get-Content -Raw -LiteralPath (Join-Path $projectRoot 'config/runtime-target.json') -Encoding utf8 | ConvertFrom-Json
    if ($catalog.schema_version -ne 1 -or $catalog.game_build_id -ne $target.game_build_id) { throw 'Catalog 与目标 build 不匹配。' }
    $targets += 'mods/autohouse-dev/catalog.json'
}
if ($SnapshotPolicyPath) {
    $SnapshotPolicyPath = (Resolve-Path -LiteralPath $SnapshotPolicyPath).Path
    $policy = Get-Content -Raw -LiteralPath $SnapshotPolicyPath -Encoding utf8 | ConvertFrom-Json
    if ($policy.schema_version -ne 1 -or -not $policy.save_id) { throw '快照保护配置缺少 schema_version=1 或 save_id。' }
    if ($DispositionPreviewOnly -and $policy.save_id -cne 'steamcampaign03.sav') {throw '单猫只读预览限定第三槽。'}
    $targets += 'mods/autohouse-dev/snapshot-policy.json'
}
if ($TaskTrackingConfigPath) {
    if (-not $CatalogPath) { throw '实际任务跟踪需要 build 对应 Catalog。' }
    $TaskTrackingConfigPath=(Resolve-Path -LiteralPath $TaskTrackingConfigPath).Path
    if ((Get-Item -LiteralPath $TaskTrackingConfigPath).Length -gt 64MB) { throw '任务配置超过 64 MiB。' }
    $taskConfig=Get-Content -Raw -LiteralPath $TaskTrackingConfigPath -Encoding utf8 | ConvertFrom-Json
    $target=Get-Content -Raw -LiteralPath (Join-Path $projectRoot 'config/runtime-target.json') -Encoding utf8 | ConvertFrom-Json
    if ($taskConfig.schema_version -ne 1 -or -not $taskConfig.save_id -or $taskConfig.game_build_id -cne $target.game_build_id -or
        $taskConfig.executable_sha256 -cne $target.executable_sha256 -or $taskConfig.enabled -isnot [bool]) { throw '任务配置必须绑定实际存档与目标 EXE。' }
    $targets += 'mods/autohouse-dev/task-tracking.json'
}
if ($BirthEnhancementsPath) {
    $BirthEnhancementsPath = (Resolve-Path -LiteralPath $BirthEnhancementsPath).Path
    $enhancements = Get-Content -Raw -LiteralPath $BirthEnhancementsPath -Encoding utf8 | ConvertFrom-Json -AsHashtable
    $knownKeys = @('schema_version','save_id','prefer_higher_stats','prefer_target_skills','target_active_ids','target_passive_ids',
        'protect_parental_target_mutations','target_mutation_ids')
    if ($enhancements.schema_version -ne 1 -or $enhancements.save_id -isnot [string] -or -not $enhancements.save_id -or
        @($enhancements.Keys | Where-Object { $_ -cnotin $knownKeys }).Count) {
        throw '出生增强配置需要 schema_version=1、明确的 save_id 和支持的设置。'
    }
    foreach ($key in @('prefer_higher_stats','prefer_target_skills','protect_parental_target_mutations')) {
        if ($enhancements.Contains($key) -and $enhancements[$key] -isnot [bool]) { throw "出生增强开关须为布尔值：$key" }
    }
    foreach ($key in @('target_active_ids','target_passive_ids')) {
        if (-not $enhancements.Contains($key)) { continue }
        $ids = $enhancements[$key]
        if ($ids -isnot [array] -or $ids.Count -gt 256) { throw "无效的目标技能列表：$key" }
        $seen = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
        foreach ($id in $ids) {
            if ($id -isnot [string] -or -not $id -or [Text.Encoding]::UTF8.GetByteCount($id) -gt 256 -or
                $id.Contains([char]0) -or $id -ceq 'None' -or ($key -eq 'target_active_ids' -and $id -cmatch '[0-9]$') -or
                ($key -eq 'target_passive_ids' -and $id -ceq 'SkillShare') -or -not $seen.Add($id)) {
                throw "无效或重复的遗传技能 ID：$key"
            }
        }
    }
    if ($enhancements.prefer_target_skills -and -not ($enhancements.target_active_ids -or $enhancements.target_passive_ids)) {
        throw '目标技能增强需要至少一个可遗传 ID。'
    }
    if ($enhancements.Contains('target_mutation_ids')) {
        $mutations = $enhancements.target_mutation_ids
        if ($mutations -isnot [System.Collections.IDictionary]) { throw '目标变异须按逻辑部位指定。' }
        $slots = @('head','body','tail','mouth','texture','arms','legs','eyes','eyebrows','ears')
        foreach ($slot in $mutations.Keys) {
            $ids = $mutations[$slot]
            if ($slot -cnotin $slots -or $ids -isnot [array] -or $ids.Count -lt 1 -or $ids.Count -gt 128) {
                throw "无效的目标变异部位或列表：$slot"
            }
            $seen = [Collections.Generic.HashSet[long]]::new()
            foreach ($id in $ids) {
                if ($id -isnot [long] -or $id -lt 0 -or $id -gt [uint32]::MaxValue -or -not $seen.Add($id)) {
                    throw "无效或重复的目标变异 ID：$slot"
                }
            }
        }
    }
    if ($enhancements.protect_parental_target_mutations -and -not $enhancements.target_mutation_ids.Count) {
        throw '变异保护需要至少一个已有的目标变异 ID。'
    }
    $targets += 'mods/autohouse-dev/birth-enhancements.json'
}
if ($DailyCleanupConfigPath) {
    $DailyCleanupConfigPath = (Resolve-Path -LiteralPath $DailyCleanupConfigPath).Path
    $cleanup = Get-Content -Raw -LiteralPath $DailyCleanupConfigPath -Encoding utf8 | ConvertFrom-Json -AsHashtable
    if ($cleanup.Count -ne (4 + [int]$cleanup.ContainsKey('donations') + [int]$cleanup.ContainsKey('room_scope') + [int]$cleanup.ContainsKey('whole_house')) -or $cleanup.schema_version -ne 1 -or
        $cleanup.save_id -isnot [string] -or $cleanup.save_id -cnotmatch '\A[A-Za-z0-9_.-]{1,96}\.sav\z' -or
        $cleanup.cleanup_dead -isnot [bool] -or $cleanup.cleanup_poop -isnot [bool]) {
        throw '每日清理配置需要 schema_version=1、明确的 save_id 和两个布尔清理开关。'
    }
    if ($ManagementSaveId -and $cleanup.save_id -cne $ManagementSaveId) {
        throw '每日清理的存档 ID 须与管理存档范围一致。'
    }
    if (!$DailyPlanningConfigPath -and ($cleanup.cleanup_dead -or $cleanup.cleanup_poop) -and
        !$cleanup.room_scope -and $cleanup.whole_house -ne $true) { throw '独立清理需声明 room_scope 或明确 whole_house=true。' }
    $targets += 'mods/autohouse-dev/daily-cleanup.json'
}
function Assert-AutoHouseBirthSettings($expected, $actual) {
    foreach ($flag in 'prefer_higher_stats','prefer_target_skills','protect_parental_target_mutations') {
        if ([bool]$expected.$flag -ne [bool]$actual.$flag) { throw "出生增强与每日规划的 $flag 开关不同。" }
    }
    if ($expected.prefer_target_skills) {
        foreach ($key in 'target_active_ids','target_passive_ids') {
            $left = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
            foreach ($id in $expected.$key) { [void]$left.Add($id) }
            if (!$left.SetEquals([string[]]@($actual.$key | Where-Object { $null -ne $_ }))) {
                throw "出生增强与每日规划的 $key 名单不同。"
            }
        }
    }
    if ($expected.protect_parental_target_mutations) {
        foreach ($slot in @($expected.target_mutation_ids.Keys) + @($actual.target_mutation_ids.Keys)) {
            $left = @($expected.target_mutation_ids[$slot] | Sort-Object -Unique) -join ','
            $right = @($actual.target_mutation_ids[$slot] | Sort-Object -Unique) -join ','
            if ($left -cne $right) { throw "出生增强与每日规划的目标变异不同，部位为 $slot。" }
        }
    }
}
if ($DailyPlanningConfigPath) {
    $DailyPlanningConfigPath = (Resolve-Path -LiteralPath $DailyPlanningConfigPath).Path
    $plan = Get-Content -Raw -LiteralPath $DailyPlanningConfigPath -Encoding utf8 | ConvertFrom-Json -AsHashtable
    $knownKeys = @('schema_version','policy','rules','planner','samples','coverage_days','move_cost','population_validation','husbandry','auto_plan_once_per_day','execute_moves','max_daily_disposals','max_daily_adoptions')
    if (@($plan.Keys | Where-Object { $_ -cnotin $knownKeys }).Count -or $plan.schema_version -ne 1 -or
        $plan.policy -isnot [System.Collections.IDictionary] -or $plan.rules -isnot [System.Collections.IDictionary] -or
        $plan.planner -isnot [System.Collections.IDictionary] -or $plan.samples -isnot [long] -or
        $plan.samples -lt 2 -or $plan.samples -gt 100000 -or
        ($plan.Contains('auto_plan_once_per_day') -and $plan.auto_plan_once_per_day -isnot [bool]) -or
        ($plan.Contains('execute_moves') -and $plan.execute_moves -isnot [bool])) {
        throw '每日规划配置需要 schema_version=1、policy、rules、planner 与 2–100000 次 MC 样本。'
    }
    $activeBirthSettings = if ($BirthEnhancementsPath -and $enhancements.save_id -ceq $cleanup.save_id) { $enhancements } else { @{} }
    Assert-AutoHouseBirthSettings $plan.rules.enhancements $activeBirthSettings
    $days = if ($plan.Contains('coverage_days')) { $plan.coverage_days } else { 0L }
    $cost = if ($plan.Contains('move_cost')) { $plan.move_cost } else { 0L }
    if ($days -isnot [long] -or $days -notin @(0,7,14) -or $plan.samples -lt 2*$days -or
        ($cost -isnot [double] -and $cost -isnot [long]) -or -not [double]::IsFinite($cost) -or
        $cost -lt 0 -or ($days -eq 0 -and $cost -ne 0)) {
        throw '每日覆盖评估需 7 或 14 夜、至少两个窗口及非负移动成本。'
    }
    if ($plan.execute_moves -and -not $EnablePlannerCoordination) { throw '每日自动分房需要显式 -EnablePlannerCoordination。' }
    foreach ($key in @('max_daily_disposals','max_daily_adoptions')) {
        if ($plan.Contains($key) -and ($plan[$key] -isnot [long] -or $plan[$key] -lt 0 -or $plan[$key] -gt 512)) {
            throw "每日猫数上限须为 0–512 的整数：$key"
        }
    }
    # A daily limit enables preview only.
    $targets += 'mods/autohouse-dev/daily-planning.json'
}
if ($ExpeditionPreviewOnly -and !$ExpeditionPoolPath) { throw '高亮预览需要指定 -ExpeditionPoolPath。' }
if ($ExpeditionPoolPath) {
    if ($ExpeditionProbe -or $EnableManagement -or $BirthEnhancementsPath -or !$CatalogPath -or
        !$SnapshotPolicyPath -or $policy.save_id -cne 'steamcampaign03.sav') {
        throw '候选群需要独立部署、目录和第三槽保护清单，不能同时开启管理或出生增强。'
    }
    $ExpeditionPoolPath=(Resolve-Path -LiteralPath $ExpeditionPoolPath).Path
    $pool=Get-Content -LiteralPath $ExpeditionPoolPath -Raw -Encoding utf8 | ConvertFrom-Json -AsHashtable
    if ($pool.ContainsKey('right_strip') -and ($pool.right_strip -isnot [bool] -or ($pool.right_strip -and !$pool.enable_box_transfer))) {throw '右侧候选栏需要独立入盒实验配置。'}
    if ($pool.ContainsKey('preview_only') -and $pool.preview_only -isnot [bool]) {throw 'preview_only 必须为布尔值。'}
    if ($pool.ContainsKey('enable_box_transfer') -and ($pool.enable_box_transfer -isnot [bool] -or
        ($pool.enable_box_transfer -and (!$TaskTrackingConfigPath -or !$taskConfig.enabled -or
        $taskConfig.save_id -cne $pool.save_id -or $ExpeditionPreviewOnly -or $pool.preview_only)))) {
        throw '入盒实验要求布尔开关、同槽任务保护和独立的非预览配置。'
    }
    if ($pool.schema_version -ne 1 -or $pool.save_id -cne 'steamcampaign03.sav' -or
        $pool.catalog_version -cne $catalog.catalog_version -or $pool.daily.policy.asset_library_initialized -ne $true -or
        $pool.daily.execute_moves -ne $false -or $pool.daily.max_daily_disposals -or $pool.daily.max_daily_adoptions -or
        $pool.daily.rules.executable_sha256 -cne $target.executable_sha256 -or $pool.expedition.reject_disorders -isnot [bool] -or
        $pool.daily.rules.enhancements.prefer_target_skills -or $pool.daily.rules.enhancements.prefer_higher_stats -or
        $pool.daily.rules.enhancements.protect_parental_target_mutations) { throw '候选群配置与保护范围或当前版本不匹配。' }
    $targets += 'mods/autohouse-dev/expedition-pool.json'
}
if ($EnableManagement -or $ExpeditionProbe -or $DispositionPreviewOnly) { $targets += 'mods/autohouse-dev/management.json' }
if ($EnableNightObservation) { $targets += 'mods/autohouse-dev/night-observation.json' }
if ($EnableSaveObservation) { $targets += 'mods/autohouse-dev/save-observation.json' }
foreach ($relative in (& (Join-Path $PSScriptRoot 'Get-DevDeploymentFiles.ps1'))) {
    if (Test-Path -LiteralPath (Join-Path $gameRoot $relative)) { throw "发现前次部署文件，请先按清单恢复：$relative" }
}
$recordRoot = Join-Path $projectRoot ('local/deployments/' + (Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
New-Item -ItemType Directory -Force $recordRoot | Out-Null
if ($BackupSaves) {
    & (Join-Path $PSScriptRoot 'Backup-Saves.ps1') -Destination (Join-Path $recordRoot 'save-backup')
}
# The target build calls a version.dll proxy after CRT initialization. Avoid
# the upstream entry-point fallback's early-thread/TLS race; see M0_PROGRESS.
$config = @'
[Chainloader]
ScanPath=mods/autohouse-dev
ScanGameDir=0
MewtatorManifest=
Enabled=1
Logging=1
EnableEPFallback=0
'@
$configPath = Join-Path $recordRoot 'chainloader.ini'
[IO.File]::WriteAllText($configPath, $config, [Text.UTF8Encoding]::new($false))
$sources = @($loader, $configPath, $mod)
if ($CatalogPath) { $sources += $CatalogPath }
if ($SnapshotPolicyPath) { $sources += $SnapshotPolicyPath }
if ($TaskTrackingConfigPath) { $sources += $TaskTrackingConfigPath }
if ($BirthEnhancementsPath) { $sources += $BirthEnhancementsPath }
if ($DailyCleanupConfigPath) { $sources += $DailyCleanupConfigPath }
function Assert-AutoHouseBirthSettings($expected, $actual) {
    foreach ($flag in 'prefer_higher_stats','prefer_target_skills','protect_parental_target_mutations') {
        if ([bool]$expected.$flag -ne [bool]$actual.$flag) { throw "出生增强与每日规划的 $flag 开关不同。" }
    }
    if ($expected.prefer_target_skills) {
        foreach ($key in 'target_active_ids','target_passive_ids') {
            $left = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
            foreach ($id in $expected.$key) { [void]$left.Add($id) }
            if (!$left.SetEquals([string[]]@($actual.$key | Where-Object { $null -ne $_ }))) {
                throw "出生增强与每日规划的 $key 名单不同。"
            }
        }
    }
    if ($expected.protect_parental_target_mutations) {
        foreach ($slot in @($expected.target_mutation_ids.Keys) + @($actual.target_mutation_ids.Keys)) {
            $left = @($expected.target_mutation_ids[$slot] | Sort-Object -Unique) -join ','
            $right = @($actual.target_mutation_ids[$slot] | Sort-Object -Unique) -join ','
            if ($left -cne $right) { throw "出生增强与每日规划的目标变异不同，部位为 $slot。" }
        }
    }
}
if ($DailyPlanningConfigPath) { $sources += $DailyPlanningConfigPath }
if ($ExpeditionPoolPath) {
    if ($ExpeditionPreviewOnly) {
        $pool.preview_only=$true
        $ExpeditionPoolPath=Join-Path $recordRoot 'expedition-pool.json'
        $pool | ConvertTo-Json -Depth 100 | Set-Content -LiteralPath $ExpeditionPoolPath -Encoding utf8
    }
    $sources += $ExpeditionPoolPath
}
if ($EnableManagement -or $ExpeditionProbe -or $DispositionPreviewOnly) {
    $managementPath = Join-Path $recordRoot 'management.json'
    $managementConfig = @{schema_version=1;enabled=$true;planner_coordination=[bool]$EnablePlannerCoordination;live_disposition=[bool]$EnableLiveDisposition}
    if($EnableReviewedPopulation){$managementConfig.reviewed_population=$true}
    if($DispositionPreviewOnly){
        $managementConfig.enabled=$false
        $managementConfig.disposition_preview_only=$true
        $managementConfig.save_id='steamcampaign03.sav'
    }
    if ($FurnitureRooms.Count) { $managementConfig.furniture_rooms = @($FurnitureRooms) }
    if ($ExpeditionProbe) {
        $managementConfig.enabled=$false
        $managementConfig.expedition_probe=$true
        $managementConfig.save_id='steamcampaign03.sav'
    }
    if ($EnableTestFoodRefill) { $managementConfig.test_food_refill = $true }
    if ($ManagementSaveId) { $managementConfig.save_id = $ManagementSaveId }
    [IO.File]::WriteAllText($managementPath, ($managementConfig | ConvertTo-Json -Compress), [Text.UTF8Encoding]::new($false))
    $sources += $managementPath
}
if ($EnableNightObservation) {
    $observationPath = Join-Path $recordRoot 'night-observation.json'
    [IO.File]::WriteAllText($observationPath, '{"schema_version":1,"enabled":true}', [Text.UTF8Encoding]::new($false))
    $sources += $observationPath
}
if ($EnableSaveObservation) {
    $saveObservationPath = Join-Path $recordRoot 'save-observation.json'
    [IO.File]::WriteAllText($saveObservationPath, '{"schema_version":1,"enabled":true}', [Text.UTF8Encoding]::new($false))
    $sources += $saveObservationPath
}
$entries = for ($index = 0; $index -lt $targets.Count; ++$index) {
    [ordered]@{ relative_path=$targets[$index]; sha256=(Get-FileHash -LiteralPath $sources[$index] -Algorithm SHA256).Hash }
}
$manifest = [ordered]@{ schema_version=1; game_directory=$gameRoot; files=@($entries); created_at=(Get-Date -Format o) }
$manifestPath = Join-Path $recordRoot 'manifest.json'
$manifest | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $manifestPath -Encoding utf8
try {
    # Activate the loader last. A failed configuration copy cannot enable a partial build.
    for ($index = $targets.Count - 1; $index -ge 0; --$index) {
        $destination = Join-Path $gameRoot $targets[$index]
        New-Item -ItemType Directory -Force (Split-Path -Parent $destination) | Out-Null
        [IO.File]::Copy($sources[$index], $destination, $false)
        if ((Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash -ne $entries[$index].sha256) {
            throw "部署文件读回与清单不一致：$destination"
        }
    }
} catch {
    throw "部署中断。检查清单 $manifestPath 及已复制文件。$($_.Exception.Message)"
}
Write-Host "已部署 AutoHouse（M1 手动管理：$([bool]$EnableManagement)）。回滚清单：$manifestPath"
Write-Host '尚未启动游戏；实机结果以 mod_logs/autohouse/startup.json 为准。'
