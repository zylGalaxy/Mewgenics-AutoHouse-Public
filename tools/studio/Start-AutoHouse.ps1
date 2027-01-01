#requires -Version 7.5
[CmdletBinding()]
param([string]$Snapshot,[string]$Catalog,[string]$Workspace,[switch]$SelfTest,[switch]$LiveDisposition,
      [string]$PreviewResidentId,[switch]$Developer)
$ErrorActionPreference='Stop'
if($SelfTest -and ($LiveDisposition -or $PreviewResidentId)){throw '自测禁止连接处置入口。'}
if($PreviewResidentId -and $LiveDisposition){throw '自动化预览不能打开执行入口。'}
. "$PSScriptRoot/../Initialize-Utf8.ps1"
Add-Type -AssemblyName PresentationFramework
. "$PSScriptRoot/HouseWindow.ps1"
if ([Threading.Thread]::CurrentThread.ApartmentState -ne 'STA') {throw '请用 pwsh -STA 启动。'}
$root=Split-Path (Split-Path $PSScriptRoot)
$bin=Join-Path $root 'build/autohouse/Release'
$rules=Join-Path $root 'config/rules-27561992.json'
function Request-StudioFile($file,$title) {
    if (!$file) {
        $dialog=[Microsoft.Win32.OpenFileDialog]::new()
        $dialog.Title=$title
        $dialog.Filter='JSON|*.json'
        if (!$dialog.ShowDialog()){throw '已取消选择。'}
        $file=$dialog.FileName
    }
    (Resolve-Path -LiteralPath $file).Path
}
function Read-StudioData($file) {
    Get-Content -LiteralPath $file -Raw -Encoding utf8 | ConvertFrom-Json -AsHashtable -DateKind String -Depth 100
}
function Write-StudioData($file,$data) {
    $text=ConvertTo-Json -InputObject $data -Depth 100
    $temp="$file.$([guid]::NewGuid()).tmp"
    [IO.File]::WriteAllText($temp,$text)
    [IO.File]::Move($temp,$file,$true)
}
function Invoke-StudioCompiler($target,[string]$settings) {
    $params=@($frozen,$Catalog,$rules,$target)
    if($settings){$params+=$settings}
    $msg=& "$bin/AutoHouseStudio.exe" @params 2>&1
    if($LASTEXITCODE -ne 0){throw "$msg"}
    Read-StudioData $target
}
$Snapshot=Request-StudioFile $Snapshot '选择完整猫舍快照 live-house.json'
$Catalog=Request-StudioFile $Catalog '选择与游戏版本相符的 catalog.json'
if(!$Workspace){$Workspace=Join-Path $root 'local/studio'}
# Keep headroom for the native writer's atomic temporary suffix on Windows.
# New-Item without -Force refuses to reuse an existing report directory.
function New-StudioReportDirectory([string]$Parent,[string]$Prefix='') {
    [void][IO.Directory]::CreateDirectory($Parent)
    $leaf=$Prefix+[guid]::NewGuid().ToString('N').Substring(0,16)
    (New-Item -ItemType Directory -Path (Join-Path $Parent $leaf) -ErrorAction Stop).FullName
}
if($SelfTest){$Workspace=New-StudioReportDirectory $Workspace 'test-'}
$session=New-StudioReportDirectory (Join-Path $Workspace 'reports')
$frozen=Join-Path $session 'snapshot.json'
[IO.File]::Copy($Snapshot,$frozen)
$model=Invoke-StudioCompiler "$session/model.json"
if(!$model.resident_library){throw "请先更新 AutoHouseStudio，旧版无法筛选在舍性状。"}
$directory=[IO.Directory]::CreateDirectory((Join-Path $Workspace "$($model.game_build_id)/$($model.save_id)")).FullName
$file=Join-Path $directory 'settings.json'
$roles=[ordered]@{manual='手动';breeding='繁育';genetics='遗传';outcross='洗血';mutation='变异';safe='疗养';storage='安置';fight='打架';mutation_fight='变异打架'}
$categories=[ordered]@{head='头部';body='身体';tail='尾巴';mouth='嘴';texture='毛皮';arms='手臂';legs='腿';eyes='眼睛';eyebrows='眉毛';ears='耳朵';abilities='主动技能';passives='被动技能'}
$labels=@{minimum_carriers='携带者';minimum_breeders='亲本';minimum_young='年轻亲本';young_max_age='年轻上限'}
function New-StudioSettings {
    $rooms=@(foreach($r in $model.rooms){
        @{id=$r.id;role='manual';capacity=[Math]::Max([long]1,[long]$r.count);safe=$false;breeding=$false;pair_capacity=0}
    })
    $policy=Read-StudioData "$root/config/settings.json"
    $policy.protected_ids=@($model.cats.Where({$_.locked}).ForEach({$_.id}))
    @{
        schema_version=1;save_id=$model.save_id;game_build_id=$model.game_build_id;catalog_version=$model.catalog_version
        policy=$policy;planner=@{rooms=$rooms;iterations=100;seed=42;greedy_passes=1;adaptive_rooms=$true;competition_scoring=$true;search_move_budget=5}
        enhancements=@{prefer_higher_stats=$false;protect_parental_target_mutations=$false;prefer_target_skills=$false}
        cleanup_dead=$false;cleanup_poop=$false
        expedition=Read-StudioData "$root/config/m6-expedition-example.json"
        population=Read-StudioData "$root/config/m6-population-example.json"
        furniture=Read-StudioData "$root/config/m6-furniture-example.json"
    }
}
$history=[IO.Directory]::CreateDirectory((Join-Path $Workspace 'catalogs')).FullName
$catalogHash=(Get-FileHash -LiteralPath $Catalog).Hash
$previousCatalog=$null
$reviewSource=$null
$cfg=New-StudioSettings
$notice='只读快照 · 保存后仍需明确部署才能生效。'
if(Test-Path -LiteralPath $file){
    $existing=Read-StudioData $file
    if($existing.save_id -cne $model.save_id -or $existing.game_build_id -cne $model.game_build_id){throw '配置所属存档或版本不一致。'}
    $hadBaseline=$existing.catalog_sha256 -cmatch '^[A-F0-9]{64}$'
    if($existing.catalog_version -cne $model.catalog_version -or ($hadBaseline -and $existing.catalog_sha256 -cne $catalogHash)){
        if($hadBaseline){$previousCatalog=Join-Path $history "$($existing.catalog_sha256).json"}
        $reviewSource=$file
        $reviewHash=(Get-FileHash -LiteralPath $file).Hash
        $notice='目录版本已变化，既有目标效果可能已改变。请先复核，旧文件将保留。'
        $file=Join-Path $directory "review-$([guid]::NewGuid()).json"
        $existing.catalog_version=$model.catalog_version
        $existing.policy.asset_library_initialized=$false
    }
    $cfg=$existing
}
$cfg.catalog_sha256=$catalogHash
$initialHash=if(Test-Path -LiteralPath $file){(Get-FileHash -LiteralPath $file).Hash}
$window=New-HouseWindow ([IO.File]::ReadAllText("$PSScriptRoot/Studio.xaml"))
$ui=@{}
foreach($match in [regex]::Matches([IO.File]::ReadAllText("$PSScriptRoot/Studio.xaml"),' Name="(\w+)"')){
    $id=$match.Groups[1].Value
    $ui[$id]=$window.FindName($id)
}
if(!$Developer -and !$SelfTest){
    foreach($control in 'PreviewTab','DeveloperTools','Preview','Expedition'){$ui[$control].Visibility='Collapsed'}
}
function Set-StudioStatus([string]$message,[bool]$failed=$false) {
    $ui.Status.Text=$message
    $ui.Status.Foreground=if($failed){'#9D3214'}else{'#362F2C'}
}
function New-StudioField($panel,$label,$value,[int]$width=60){
    $block=[Windows.Controls.TextBlock]::new()
    $block.Text=$label
    $block.VerticalAlignment='Center'
    $block.Margin='0,0,7,0'
    $null=$panel.Children.Add($block)
    $box=[Windows.Controls.TextBox]::new()
    $box.Width=$width
    $box.Text=$value
    $null=$panel.Children.Add($box)
    $box
}
function Get-StudioNumber($box,[int]$low,[int]$high){
    [int]$n=0
    if(![int]::TryParse($box.Text,[ref]$n) -or $n -lt $low -or $n -gt $high){throw "数值 $($box.Text) 超出允许范围 $low–$high"}
    $n
}
$ui.Identity.Text="$($model.save_id)    ·    第 $($model.day) 日    ·    Build $($model.game_build_id)"
$ui.Summary.Text="猫咪  $($model.cats.Count)      家具  $($model.furniture_count)      食物  $($model.food)      金币  $($model.coins)"
$ui.Version.Text="身份已核对    $($model.house_type)    ·    快照版本 $($model.state_version)`n目录  $($model.catalog_version)"
$ui.Version.ToolTip=$file
function Format-StudioTasks($tracking){
    if(!$tracking.in_scope){return '快照未包含本存档的运行时任务。'}
    if(!$tracking.ready){return "任务保护未就绪，请检查记录。$($tracking.error)"}
    "受保护 ID    $($tracking.protected_ids -join '、')"
    if(!$tracking.Contains('frontiers')){return '旧快照没有路线明细。'}
    if(!$tracking.frontiers.Count){return '当前没有进行中的路线。'}
    $stages=@{donor_cross='初配';intermediate='中间代';backcross='回交';expansion='扩繁'}
    $states=@{awaiting_compatibility='等待房间与相容性复核';expanding='等待存量达标';missing_donor='缺少已确认供体';route_exhausted='路线已用尽，请重新规划';waiting_for_participants='等待亲本或后代可用'}
    $states.identity_mismatch='原生身份不符，暂停路线'
    $states.waiting_for_pedigree='等待族谱确认'
    foreach($task in $tracking.frontiers){
        "$($task.id)    ·    $($task.profile_id)    ·    $($stages[$task.stage])    ·    $($states[$task.status])"
        $reasons=@{boxed='已入箱';outside='不在房间';pending_delivery='待送达';not_observed='未观察到'
            identity_mismatch='身份不符';unconfirmed='状态未知';breeding_unknown='繁殖资格未知';breeding_ineligible='暂不可繁殖'}
        foreach($member in $task.unavailable){"保留保护    $($member.id)    $($reasons[$member.reason])"}
        if($task.intermediate_ids.Count){"在舍后代    $($task.intermediate_ids -join '、')"}
        foreach($pair in $task.pairs){"候选配对    $($pair.a) × $($pair.b)"}
        foreach($gap in $task.donor_gaps){"暂缓    $($gap.a) × $($gap.b)    缺少 $($gap.missing -join '、')"}
    }
}
$ui.TaskSummary.Text=(Format-StudioTasks $model.tracking) -join [Environment]::NewLine
function Format-StudioClass([string]$id){
    if($model.class_names){
        $name=$model.class_names[$id.ToUpperInvariant()].'zh-cn'
        if($name){return $name.Replace([string][char]0x200B,'')}
    }
    $id
}
. "$PSScriptRoot/Injury-Changes.ps1"
function Format-StudioSelection($selection,$tracking){
    $labels=@{boxed='仍在盒内';home='在原房';other_room='已换房';outside='在屋外';dead='已确认死亡';dead_removed='当前未见'
        identity_mismatch='身份不符，暂停关联';not_observed='未观察到';unknown='待核对';pending_delivery='待送达'}
    "上次入箱    第 $($selection.day) 日    ·    仅核对当前状态，不推断冒险结算"
    foreach($member in (@($selection.members)+@($selection.earlier))){
        if(!$member){continue}
        $parts=@($member.id,$member.name,$labels[$member.status],"原房 $($roomNames[$member.origin] ?? $member.origin)")
        if($member.Contains('selected_day')){$parts=@("此前第 $($member.selected_day) 日入箱")+$parts}
        if($member.status -eq 'dead_removed'){$parts+="第 $($member.confirmed_dead_day) 日曾确认死亡"}
        if($member.status -eq 'other_room'){$parts+="现居 $($roomNames[$member.room_id] ?? $member.room_id)"}
        if($member.first_housed -and $member.before_staging -and $member.status -ne 'identity_mismatch'){
            $first=$member.first_housed
            $prior=$member.before_staging
            $changes=@("第 $($first.day) 日首次回房（$($roomNames[$first.room_id] ?? $first.room_id)）")
            foreach($key in 'level','class_id','injured','retired','breeding_eligible','expedition_eligible'){
                if(!$prior.Contains($key) -or !$first.Contains($key) -or $prior[$key] -eq $first[$key]){continue}
                $changes+=switch($key){
                    level {"等级 $($prior.level) → $($first.level)"}
                    class_id {"职业 $(Format-StudioClass $prior.class_id) → $(Format-StudioClass $first.class_id)"}
                    injured {if($first.injured){'新增伤势'}else{'伤愈'}}
                    retired {if($first.retired){'已退休'}else{'解除退休状态'}}
                    breeding_eligible {if($first.breeding_eligible){'恢复繁殖资格'}else{'失去繁殖资格'}}
                    expedition_eligible {if($first.expedition_eligible){'恢复出征资格'}else{'失去出征资格'}}
                }
            }
            foreach($injury in $first.injuries){$changes+="$($injury.name) × $($injury.count)"}
            $parts+="与集合前相比    $($changes -join '、')"
            if($member.status -in 'home','other_room'){$parts+='当前'}
        }
        if($member.status -in 'home','other_room'){
            if($member.returned_day){$parts+="第 $($member.returned_day) 日再次在舍"}
            if($member.health_unconfirmed){$parts+='伤势待核对'}
            elseif($member.injured){$parts+='受伤'}
            elseif(($member.first_housed.injured -or $member.last_injury_change) -and $member.injured -eq $false){$parts+='已伤愈'}
            foreach($injury in $member.injuries){$parts+="$($injury.name) × $($injury.count)"}
            $parts+=@(Format-RecentInjuryChange $member)
            if($member.retired){$parts+='退休'}
            if($member.Contains('breeding_eligible')){$parts+=$(if($member.breeding_eligible){'可繁殖'}else{'不可繁殖'})}
            if($member.Contains('expedition_eligible')){$parts+=$(if($member.expedition_eligible){'可出征'}else{'不可出征'})}
        }
        if($tracking.ready -and $member.status -ne 'identity_mismatch' -and $member.id -cin $tracking.protected_ids){$parts+='任务保护'}
        $parts -join '    '
    }
}
if($model.selection.members.Count -or $model.recovery.Count){
    $summary=@(if($model.recovery.Count){
        '上次集合待核对 · 请手动确认原房，旧操作不会重放'
        foreach($entry in $model.recovery){
            "$($entry.id)    $($entry.name)    屋外    原房 $($roomNames[$entry.origin] ?? $entry.origin)"
        }
    })
    if($model.selection.members.Count){$summary+=@(Format-StudioSelection $model.selection $model.tracking)}
    $ui.SelectionSummary.Text=$summary -join [Environment]::NewLine
    $ui.SelectionSummary.Visibility='Visible'
}
$ui.Limits.Text="出生候选 → 全屋随机保留名额    "+(@($model.limits.ForEach({"$($_.candidates) → $($_.prefix)"})) -join '     ')+"`n按快照房间人数估算。超出名额的候选仍可能因所在房间豁免而留屋。"
$roomEditors=@()
foreach($r in $model.rooms){
    $exempt=if($null -eq $r.exempt){'豁免未知'}elseif($r.exempt){'限额豁免'}else{'限额生效'}
    if($r.blocked){$exempt+=' · 禁育'}
    $roomName=$roomNames[$r.id] ?? $r.id
    $null=$ui.Observed.Items.Add("$roomName     $($r.count) 只      刺激 $($r.stimulation)      舒适倍率 $([Math]::Round($r.comfort,2))      $exempt")
    $setting=$cfg.planner.rooms.Where({$_.id -ceq $r.id})[0]
    if(!$setting){throw "房间发生变化，请重新核对配置 $($r.id)"}
    $line=[Windows.Controls.WrapPanel]::new()
    $null=$ui.RoomRows.Children.Add($line)
    $name=[Windows.Controls.TextBlock]::new()
    $name.Text="$roomName  ·  $($r.count)"
    $name.ToolTip=$r.id
    $name.Width=185
    $name.VerticalAlignment='Center'
    $null=$line.Children.Add($name)
    $combo=[Windows.Controls.ComboBox]::new()
    $combo.Width=130
    $combo.ItemsSource=@($roles.Values)
    $combo.SelectedItem=$roles[$setting.role]
    $combo.IsEnabled=$r.id -cne 'Floor1_Small'
    $null=$line.Children.Add($combo)
    $cap=New-StudioField $line '容量' $setting.capacity 70
    $safe=[Windows.Controls.CheckBox]::new()
    $safe.Content='安全房'
    $safe.IsChecked=$setting.safe
    $null=$line.Children.Add($safe)
    $roomEditors+=@{role=$combo;cap=$cap;safe=$safe;value=$setting}
}
$fields=@{}
foreach($key in $labels.Keys){$fields[$key]=New-StudioField $ui.Quotas $labels[$key] 2 48}
$ui.RequireAll7.IsChecked=$cfg.expedition.require_all7 ?? $true
foreach($key in 'size','reserve','max_pair_loss'){$cfg.expedition.Remove($key)}
$fields.appeal=New-StudioField $ui.FurnitureOptions '吸引力目标' $cfg.furniture.appeal_target
$evoModes=@('discover','target','extract','observe')
$evoFile=Join-Path $directory 'exploration-preview.json'
if(!$cfg.evolution){$cfg.evolution=@{enabled=$false;mode='discover'}}
$ui.EvoMode.SelectedIndex=[Math]::Max(0,[array]::IndexOf($evoModes,($cfg.evolution.mode ?? 'discover')))
$ui.EvoEnabled.IsChecked=$cfg.evolution.enabled ?? $false
$fields.evoBudget=New-StudioField $ui.EvoOptions '每日移动' ($cfg.evolution.moves ?? 5)
$fields.evoIn=New-StudioField $ui.EvoOptions '新增名额' ($cfg.evolution.admissions ?? 2)
$fields.evoStay=New-StudioField $ui.EvoOptions '最长夜数' ($cfg.evolution.max_nights ?? 7)
$fields.evoReserve=New-StudioField $ui.EvoOptions '安全预留' ($cfg.evolution.reserve ?? 1)
$fields.evoFight=New-StudioField $ui.EvoOptions '允许打架的冗余猫 ID（逗号分隔）' ($cfg.evolution.fight_ids -join ',') 140
$fields.food=New-StudioField $ui.FurnitureOptions '食物容量目标' $cfg.furniture.food_target
$fields.changes=New-StudioField $ui.FurnitureOptions '最多调整件数' $cfg.furniture.max_changes
$fields.packing=New-StudioField $ui.FurnitureOptions '自由摆放步数（0 关闭）' ($cfg.furniture.packing_iterations ?? 0)
$fields.shortlist=New-StudioField $ui.FurnitureOptions '长期复核方案上限' ($cfg.furniture.shortlist ?? 2)
$fields.samples=New-StudioField $ui.FurnitureOptions '初筛样本数' $cfg.furniture.samples
$ui.Strict.IsChecked=$cfg.expedition.reject_disorders
$ui.Adapt.IsChecked=$cfg.furniture.adapt_to_donors
$ui.Initialized.IsChecked=$cfg.policy.asset_library_initialized
$ui.Special.IsChecked=!$cfg.policy.selection.simplify_breeding_types
$ui.All7.IsChecked=$cfg.policy.selection.all7
$ui.ProtectSeven.IsChecked=$cfg.policy.selection.protect_all7_routes ?? $false
$ui.PlanSeven.IsChecked=$cfg.policy.selection.plan_all7_routes ?? $false
$ui.WashSeven.IsChecked=$cfg.policy.selection.outcross_all7 ?? $false
$ui.DualSeven.IsChecked=$cfg.policy.selection.dual_all7 ?? $false
$ui.DiscardSpecial.IsChecked=$cfg.policy.selection.discard_nonstandard_breeding
$ui.DiscardOther.IsChecked=$cfg.policy.selection.discard_redundant_live
$ui.Higher.IsChecked=$cfg.enhancements.prefer_higher_stats
$ui.Mutation.IsChecked=$cfg.enhancements.protect_parental_target_mutations
$ui.Skill.IsChecked=$cfg.enhancements.prefer_target_skills
$ui.Dead.IsChecked=$cfg.cleanup_dead
$ui.Poop.IsChecked=$cfg.cleanup_poop
$ui.VisitorLimit.Text=[string]($cfg.population.initial_adoptions ?? 0)
$ui.Purity.IsChecked=$cfg.population.compare_skill_purity ?? $false
$strategyNames=[ordered]@{daily='每日重排';complement='属性互补';kinship='低亲缘';staged='分阶段';weighted='缺口加权（实验）'}
$ui.PopulationStrategy.ItemsSource=@(foreach($key in $strategyNames.Keys){
    [pscustomobject]@{Id=$key;Label=$strategyNames[$key]}
})
$ui.PopulationStrategy.SelectedValue=if($cfg.population.prioritize_stage_gaps){'weighted'}else{$cfg.population.strategy ?? 'daily'}
Set-StudioStatus $notice
function Format-StudioMutation([string]$Description) {
    if($Description -ceq 'Observed part · no catalog entry'){return '已观察到该部位，目录未收录'}
    if(!$Description.StartsWith('[{')){return $Description}
    $stats=@{str='力量';dex='敏捷';con='体质';int='智力';spd='速度';cha='魅力';lck='幸运';shield='护盾'}
    $tags=@{common='普通';animal='动物';birth_defect='出生缺陷'}
    try {
        $entries=ConvertFrom-Json -InputObject $Description -AsHashtable -DateKind String -ErrorAction Stop
        $parts=foreach($pair in $entries){
            if(!$pair.key -or $null -eq $pair.value){return $Description}
            $value=[string]$pair.value
            if($pair.key -ceq 'tag'){"标签：$($tags[$value] ?? $value)"}
            elseif($stats[$pair.key] -and $value -match '^-?[0-9]+$'){
                $sign=if($value -match '^[1-9]'){'+'}else{''}
                "$($stats[$pair.key]) $sign$value"
            }else{"$($pair.key) $value"}
        }
        return $parts -join '    '
    }catch{return $Description}
}
$library=[Collections.Generic.Dictionary[string,object]]::new([StringComparer]::Ordinal)
$groups=@{}
foreach($key in $categories.Keys){$groups[$key]=[Collections.Generic.List[object]]::new()}
foreach($entry in $model.library){
    $group=if($entry.kind -eq 'mutations'){$entry.slot}else{$entry.kind}
    $name=([string]$entry.name).Replace([string][char]0x200B,'')
    $detail=([string]$entry.description).Replace([string][char]0x200B,'')
    if($entry.kind -eq 'mutations'){$detail=Format-StudioMutation $detail}
    $entry['description']=$detail
    $entry['Label']=if($name -and $name -cne $entry.id){$name}
        elseif($entry.kind -eq 'mutations'){"$($categories[$group])    $($entry.id)    $detail"}
        else{$entry.id}
    $entry['Group']=$group
    $library["$group/$($entry.id)"]=$entry
    $groups[$group].Add([pscustomobject]$entry)
}
$cats=@(foreach($cat in $model.cats){
    if($cat.resident){[pscustomobject]@{Label="$($cat.id)   $($cat.name)   ·   $($roomNames[$cat.room ?? ''] ?? $cat.room ?? '待核对')";Value=$cat}}
})
$ui.Cats.ItemsSource=$cats
$ui.LockCat.ItemsSource=@(foreach($row in $cats){
    $c=$row.Value
    $room=$roomNames[$c.room] ?? $c.room
    $caption=if($c.name){"$($c.name) · $room"}else{"未命名猫 · $room"}
    [pscustomobject]@{ProtectionLabel=$caption;Value=$c}
})
foreach($group in ($ui.LockCat.Items | Group-Object ProtectionLabel)){
    if($group.Count -gt 1){foreach($item in $group.Group){$item.ProtectionLabel+="  #$($item.Value.id)"}}
}
$ui.Cats.SelectedIndex=0
$ui.LockCat.SelectedIndex=0
$state=@{index=-1;updating=$false;job=$null}
function Update-StudioLibrary {
    if($ui.Category.SelectedIndex -lt 0){return}
    $key=@($categories.Keys)[$ui.Category.SelectedIndex]
    $q=$ui.Search.Text.Trim()
    $ui.Library.ItemsSource=@($groups[$key].Where({
        $_.id.Contains($q,[StringComparison]::OrdinalIgnoreCase) -or
        $_.Label.Contains($q,[StringComparison]::OrdinalIgnoreCase) -or
        $_.description.Contains($q,[StringComparison]::OrdinalIgnoreCase)
    }))
    $count=$ui.Library.Items.Count
    $ui.Matches.Text="$count / $($groups[$key].Count)"
    $ui.AddTrait.IsEnabled=$ui.KeepTrait.IsEnabled=$count -gt 0
    if(!$count){$ui.Description.Text='没有匹配的条目。试试其他关键词或切换类别。'}
    if($count){$ui.Library.SelectedIndex=0}
}
function Get-StudioTarget([bool]$globalOnly){
    if($globalOnly -or $state.index -eq 0){return $cfg.policy}
    if($state.index -lt 1){throw '请选择保种方案。'}
    $cfg.policy.profiles[$state.index-1]
}
function Get-StudioTraitField($entry,[bool]$asset){
    if($entry.kind -eq 'abilities'){if($asset){return 'valuable_skills'}return 'skills'}
    if($entry.kind -eq 'passives'){if($asset){return 'valuable_passives'}return 'passives'}
    if($asset){return 'valuable_parts'}
    'allowed'
}
function Update-StudioTraits {
    $target=Get-StudioTarget $false
    $rows=@(foreach($key in $categories.Keys){
        $kind=if($key -in 'abilities','passives'){$key}else{'mutations'}
        $field=Get-StudioTraitField @{kind=$kind} ($state.index -eq 0)
        $source=$target[$field]
        if($kind -eq 'mutations'){$source=$source[$key]}
        foreach($id in $source){
            $entry=$library["$key/$id"]
            $title=if($entry -and $kind -eq "mutations"){"$id    $($entry.description)"}elseif($entry){$entry.Label}else{"$id    ·    目录未收录"}
            [pscustomobject]@{Label="$($categories[$key])    $title";kind=$kind;slot=$key;id=$id}
        }
    })
    $ui.Traits.ItemsSource=$rows
}
function Edit-StudioBatch($list,[bool]$globalOnly,[bool]$remove){
    $items=@($list.SelectedItems)
    if(!$items.Count){throw '请先选择性状。'}
    foreach($item in $items){Edit-StudioTrait $item $globalOnly $remove $true}
    Update-StudioTraits
    Set-StudioStatus "已更新 $($items.Count) 项，保存配置后生效。"
}
function Edit-StudioTrait($entry,[bool]$globalOnly,[bool]$remove,[bool]$batch=$false){
    if(!$entry){throw '请先选择性状。'}
    $target=Get-StudioTarget $globalOnly
    $field=Get-StudioTraitField $entry ($globalOnly -or $state.index -eq 0)
    if($entry.kind -eq 'mutations'){$target=$target[$field];$field=$entry.slot}
    $ids=@($target[$field] | Where-Object {$_ -and $_ -cne $entry.id})
    if(!$remove){$ids+=$entry.id}
    $target[$field]=$ids
    if($batch){return}
    Update-StudioTraits
    Set-StudioStatus "已更新 $($entry.id)，保存配置后生效。"
}
function Save-StudioQuota {
    if($state.index -gt 0){
        $goal=Get-StudioTarget $false
        foreach($key in $labels.Keys){$goal[$key]=Get-StudioNumber $fields[$key] 0 10000}
    }
}
function Set-StudioGoal([int]$index){
    $state.index=$index
    $ui.Editing.Text="编辑目标    /    $($ui.Goals.Items[$index])"
    $ui.Quotas.IsEnabled=$index -gt 0
    $ui.RemoveGoal.IsEnabled=$index -gt 0
    if($index -gt 0){
        $goal=Get-StudioTarget $false
        foreach($key in $labels.Keys){$fields[$key].Text=$goal[$key]}
    }
    Update-StudioTraits
}
function Update-StudioGoals([int]$index){
    $state.updating=$true
    $ui.Goals.ItemsSource=@('全局保护库')+@($cfg.policy.profiles.ForEach({$_.id}))
    $ui.Goals.SelectedIndex=$index
    $state.updating=$false
    Set-StudioGoal $index
}
function Add-StudioGoal([bool]$import){
    Save-StudioQuota
    $id=$ui.GoalName.Text.Trim()
    if($import){
        $source=$ui.Cats.SelectedItem.Value
        if(!$source){throw '没有可导入的猫。'}
        $goal=$source.profile | ConvertTo-Json -Depth 20 | ConvertFrom-Json -AsHashtable
        if(!$id){$id=$goal.id}
    }else{
        $goal=@{skills=@();passives=@();allowed=@{};minimum_carriers=2;minimum_breeders=2;minimum_young=2;young_max_age=7}
    }
    if(!$id -or $id -in @('all7','全局保护库') -or $cfg.policy.profiles.Where({$_.id -ceq $id}).Count){throw '请使用未占用的方案名称。'}
    $goal.id=$id
    $cfg.policy.profiles+=@($goal)
    $ui.GoalName.Clear()
    Update-StudioGoals $cfg.policy.profiles.Count
}
$ui.Goals.Add_SelectionChanged({
    if(!$state.updating -and $ui.Goals.SelectedIndex -ge 0){
        try{Save-StudioQuota;Set-StudioGoal $ui.Goals.SelectedIndex}
        catch{$state.updating=$true;$ui.Goals.SelectedIndex=$state.index;$state.updating=$false;Set-StudioStatus "$_" $true}
    }
})
Update-StudioGoals 0
$ui.Category.ItemsSource=@($categories.Values)
$ui.Category.Add_SelectionChanged({Update-StudioLibrary})
$ui.Search.Add_TextChanged({Update-StudioLibrary})
function Show-StudioTraitDetail($row,$box){
    $box.Text=''
    if(!$row){return}
    $entry=$library["$($row.slot ?? $row.Group)/$($row.id)"]
    if($row.Group){$entry=$row}
    if($entry){$box.Text="$($entry.description)    ·    $($entry.holders) 只携带    ·    $($entry.id)"}
    else{$box.Text='当前猫舍未收录此性状。'}
}
$ui.Library.Add_SelectionChanged({
    $item=if($_.AddedItems.Count){$_.AddedItems[$_.AddedItems.Count-1]}else{$ui.Library.SelectedItem}
    Show-StudioTraitDetail $item $ui.Description
})
$ui.Traits.Add_SelectionChanged({
    $item=if($_.AddedItems.Count){$_.AddedItems[$_.AddedItems.Count-1]}else{$ui.Traits.SelectedItem}
    Show-StudioTraitDetail $item $ui.TraitDetail
})
foreach($list in @($ui.Library,$ui.Traits)){
    $list.Add_PreviewMouseLeftButtonUp({
        $container=[Windows.Controls.ItemsControl]::ContainerFromElement($this,$_.OriginalSource)
        if($container -is [Windows.Controls.ListBoxItem]){
            $box=if($this -eq $ui.Library){$ui.Description}else{$ui.TraitDetail}
            Show-StudioTraitDetail $container.Content $box
        }
    })
}
$draftPath="$root/local/trait-picks/$($model.game_build_id)/$($model.save_id).json"
$ui.ImportDraft.Add_Click({try{
    $draft=Read-StudioData $draftPath
    if($draft.catalog_version -cne $model.catalog_version -or $draft.save_id -cne $model.save_id){throw '请在游戏内重新选择。'}
    $items=@(foreach($key in $draft.keys){
        if(!$library.ContainsKey($key)){throw "该性状已不在舍内，请重新选择 $key"}
        $library[$key]
    })
    if(!$items.Count){throw '请先在游戏中保存选择。'}
    if(!$ui.GoalName.Text.Trim()){$ui.GoalName.Text="游戏内选择 $($draft.day) 日"}
    Add-StudioGoal $false
    foreach($item in $items){Edit-StudioTrait $item $false $false $true}
    Update-StudioTraits
    Set-StudioStatus "已导入 $($items.Count) 项，保存配置后生效。"
}catch{Set-StudioStatus "$_" $true}})
$ui.Category.SelectedIndex=0
$ui.AddGoal.Add_Click({try{Add-StudioGoal $false}catch{Set-StudioStatus "$_" $true}})
$ui.ImportCat.Add_Click({try{Add-StudioGoal $true}catch{Set-StudioStatus "$_" $true}})
$ui.RemoveGoal.Add_Click({
    if($state.index -gt 0 -and [Windows.MessageBox]::Show('删除选中的保种方案？','AutoHouse','YesNo') -eq 'Yes'){
        $id=(Get-StudioTarget $false).id
        $cfg.policy.profiles=@($cfg.policy.profiles.Where({$_.id -cne $id}))
        Update-StudioGoals 0
    }
})
$ui.AddTrait.Add_Click({try{Edit-StudioBatch $ui.Library $false $false}catch{Set-StudioStatus "$_" $true}})
$ui.KeepTrait.Add_Click({try{Edit-StudioBatch $ui.Library $true $false}catch{Set-StudioStatus "$_" $true}})
$ui.ShowAssets.Add_Click({$ui.Goals.SelectedIndex=0;$ui.Tabs.SelectedIndex=1})
$ui.RemoveTrait.Add_Click({try{Edit-StudioBatch $ui.Traits $false $true}catch{Set-StudioStatus "$_" $true}})
function Update-StudioProtection {
    $cat=$ui.LockCat.SelectedItem.Value
    $ui.ToggleLock.IsEnabled=[bool]$cat -and !$cat.locked
    $ui.ToggleLock.Content=if(!$cat){'无在舍猫'}elseif($cat.locked){'游戏中已保护'}elseif($cat.id -cin $cfg.policy.protected_ids){'取消保护'}else{'添加保护'}
    $names=@(foreach($item in $ui.LockCat.Items){
        if($item.Value.locked -or $item.Value.id -cin $cfg.policy.protected_ids){$item.ProtectionLabel}
    })
    $ui.Locks.Text=if($names.Count){"在舍已保护 $($names.Count) 只   "+($names -join '、')}else{'在舍猫尚未设置单猫保护'}
}
$ui.LockCat.Add_SelectionChanged({Update-StudioProtection})
Update-StudioProtection
$ui.ToggleLock.Add_Click({
    $cat=$ui.LockCat.SelectedItem.Value
    if(!$cat){return}
    if($cat.locked){Set-StudioStatus '实测已保护的猫不能在预览界面解锁。' $true;return}
    if($cat.id -cin $cfg.policy.protected_ids){$cfg.policy.protected_ids=@($cfg.policy.protected_ids.Where({$_ -cne $cat.id}))}
    else{$cfg.policy.protected_ids+=@($cat.id)}
    Update-StudioProtection
    Set-StudioStatus '单猫保护已修改，请保存配置。'
})
function Export-StudioSettings([bool]$persist){
    if((Get-FileHash -LiteralPath $Catalog).Hash -cne $catalogHash){throw '目录文件已变化，请重新打开。'}
    Save-StudioQuota
    foreach($e in $roomEditors){
        $room=$e.value
        $room.role=@($roles.Keys)[$e.role.SelectedIndex]
        $room.capacity=Get-StudioNumber $e.cap 1 512
        $room.safe=$room.role -ne 'manual' -and $e.safe.IsChecked
        $room.breeding=$room.role -in 'breeding','genetics','outcross','mutation'
        $room.pair_capacity=if($room.breeding){[int][Math]::Floor($room.capacity/2)}else{0}
    }
    $cfg.expedition.require_all7=$ui.RequireAll7.IsChecked
    $cfg.expedition.reject_disorders=$ui.Strict.IsChecked
    $cfg.population.initial_adoptions=Get-StudioNumber $ui.VisitorLimit 0 512
    $cfg.population.compare_skill_purity=$ui.Purity.IsChecked
    if(!$ui.PopulationStrategy.SelectedValue){throw '请选择种群模拟策略。'}
    $cfg.population.prioritize_stage_gaps=$ui.PopulationStrategy.SelectedValue -eq 'weighted'
    $cfg.population.strategy=if($cfg.population.prioritize_stage_gaps){'staged'}else{$ui.PopulationStrategy.SelectedValue}
    $cfg.furniture.appeal_target=Get-StudioNumber $fields.appeal 0 10000
    $cfg.furniture.food_target=Get-StudioNumber $fields.food 0 10000
    $cfg.furniture.max_changes=Get-StudioNumber $fields.changes 1 512
    $cfg.furniture.packing_iterations=Get-StudioNumber $fields.packing 0 200000
    $cfg.furniture.shortlist=Get-StudioNumber $fields.shortlist 1 16
    $cfg.furniture.samples=Get-StudioNumber $fields.samples (2*$cfg.furniture.days) 100000
    $cfg.furniture.adapt_to_donors=$ui.Adapt.IsChecked
    $cfg.evolution.enabled=$ui.EvoEnabled.IsChecked
    if(!$cfg.furniture.evolution){$cfg.furniture.evolution=@{}}
    $cfg.furniture.evolution.eligible_only=$true
    $cfg.evolution.mode=$evoModes[$ui.EvoMode.SelectedIndex]
    $cfg.evolution.moves=Get-StudioNumber $fields.evoBudget 0 32
    $cfg.evolution.admissions=Get-StudioNumber $fields.evoIn 0 32
    $cfg.evolution.max_nights=Get-StudioNumber $fields.evoStay 1 365
    $cfg.evolution.reserve=Get-StudioNumber $fields.evoReserve 1 512
    $cfg.evolution.fight_ids=@(($fields.evoFight.Text -split '[,， ]+') | Where-Object { $_ })
    $cfg.evolution.allow_fights=$cfg.evolution.fight_ids.Count -gt 0
    $cfg.policy.asset_library_initialized=$ui.Initialized.IsChecked
    $cfg.policy.selection.simplify_breeding_types=!$ui.Special.IsChecked
    $cfg.policy.selection.all7=$ui.All7.IsChecked
    $cfg.policy.selection.protect_all7_routes=$ui.ProtectSeven.IsChecked
    $cfg.policy.selection.plan_all7_routes=$ui.PlanSeven.IsChecked
    $cfg.policy.selection.outcross_all7=$ui.WashSeven.IsChecked
    $cfg.policy.selection.dual_all7=$ui.DualSeven.IsChecked
    $cfg.policy.selection.discard_nonstandard_breeding=$ui.DiscardSpecial.IsChecked
    $cfg.policy.selection.discard_redundant_live=$ui.DiscardOther.IsChecked
    $cfg.enhancements.prefer_higher_stats=$ui.Higher.IsChecked
    $cfg.enhancements.protect_parental_target_mutations=$ui.Mutation.IsChecked
    $cfg.enhancements.prefer_target_skills=$ui.Skill.IsChecked
    $cfg.cleanup_dead=$ui.Dead.IsChecked
    $cfg.cleanup_poop=$ui.Poop.IsChecked
    $out=New-StudioReportDirectory $session
    Write-StudioData "$out/settings.json" $cfg
    $compiled=Invoke-StudioCompiler "$out/compiled.json" "$out/settings.json"
    foreach($key in 'policy','planner','expedition','population','furniture'){Write-StudioData "$out/$key.json" $cfg[$key]}
    foreach($key in 'daily','cleanup','enhancements'){Write-StudioData "$out/$key.json" $compiled[$key]}
    Write-StudioData "$out/rules.json" $compiled.daily.rules
    Write-StudioData "$out/expedition-pool.json" @{schema_version=1;save_id=$model.save_id;catalog_version=$model.catalog_version;daily=$compiled.daily;expedition=$cfg.expedition}
    if($persist){
        $current=if(Test-Path -LiteralPath $file){(Get-FileHash -LiteralPath $file).Hash}
        if($current -ne $script:initialHash){throw '另一个窗口已修改配置，请重新打开。'}
        $cache=Join-Path $history "$catalogHash.json"
        if(!(Test-Path -LiteralPath $cache)){[IO.File]::Copy($Catalog,$cache)}
        if((Get-FileHash -LiteralPath $cache).Hash -cne $catalogHash){throw '目录历史副本不一致，请核对后再保存。'}
        if($current){[IO.File]::Copy($file,"$file.$([guid]::NewGuid()).bak")}
        Write-StudioData $file $cfg
        $script:initialHash=(Get-FileHash -LiteralPath $file).Hash
    }
    $state.out=$out
    Set-StudioStatus "校验通过 · $out"
}
$ui.Save.Add_Click({try{Export-StudioSettings $true;Set-StudioStatus "已保存到 $file"}catch{Set-StudioStatus "$_" $true}})
$timer=[Windows.Threading.DispatcherTimer]::new()
$timer.Interval=[TimeSpan]::FromMilliseconds(250)
function Format-StudioSkills($kind,$ids){
    if(!$ids.Count){return '无'}
    $names=foreach($id in $ids){
        $name=$library["$kind/$id"].name
        if($name){$name}else{$id}
    }
    $names -join '、'
}
function Format-DonorInventory($stock){
    if(!$stock){return}
    $counts="普通雄猫 $($stock.ordinary_males.Count) 只，普通雌猫 $($stock.ordinary_females.Count) 只"
    if($stock.other_breeders.Count){$counts+="，其他或类型未确认 $($stock.other_breeders.Count) 只"}
    "    完整命中且可繁殖    $counts"
    if($stock.sex_balance_shortfall){"    普通雌雄数量不足，缺 $($stock.sex_balance_shortfall) 对"}
    if($stock.matching_shortfall){"    受相容性、繁殖角色或亲本重叠限制，另缺 $($stock.matching_shortfall) 对"}
    foreach($key in $stock.sources.Keys){
        $kind,$target=$key -split ':',2
        $label=switch($kind){
            'slot' {$categories[$target]}
            'active' {"主动 $(Format-StudioSkills abilities @($target))"}
            'passive' {"被动 $(Format-StudioSkills passives @($target))"}
        }
        $ids=$stock.sources[$key]
        $text=if($ids.Count){$ids -join '、'}else{'未确认可繁殖供体'}
        "    $label    $text"
    }
}
function Format-FirstHits($arm,$profiles,[int]$trials){
    $rows=[Collections.Specialized.OrderedDictionary]::new([StringComparer]::Ordinal)
    $rows['first/all7']='基础全七'
    foreach($id in $profiles){
        $rows["first/target/$id"]="方案 $id"
        $rows["first/profile/$id"]="全七 + $id"
    }
    foreach($key in $arm.milestones.Keys){
        if($key -eq 'first/clean_skill'){$rows[$key]='技能纯化'}
        elseif($key -eq 'first/visitor_line'){$rows[$key]='访客后代'}
        elseif(!$rows.Contains($key)){$rows[$key]=$key}
    }
    foreach($key in $rows.Keys){
        $hit=$arm.milestones[$key]
        $count=$hit.reached ?? 0
        '{0}    命中 {1}/{2}（{3:P1}）    P50 {4}    P90 {5}' -f $rows[$key],$count,$trials,($count/$trials),($hit.p50 ?? '—'),($hit.p90 ?? '—')
    }
}
function Format-PartialDonors($path){
    $seen=@{}
    foreach($night in $path){
        foreach($route in $night.routes){
            if(!$route.partial_donor_slots){continue}
            foreach($cat in $route.partial_donor_slots.Keys){
                foreach($slot in $route.partial_donor_slots[$cat].Keys){
                    $key=@($route.goal,$cat,$slot) -join [char]0
                    if($seen.ContainsKey($key)){continue}
                    $seen[$key]=$true
                    "第 $($night.night) 夜    $($route.goal)    $cat    $($categories[$slot])单侧命中"
                }
            }
        }
    }
}
function Format-FurnitureDecision($result){
    $strategies=@{original='原布局';greedy='贪心';annealed='退火';fixed_exemptions='固定豁免';feedback='按分房重排';packed='自由摆放';packed_feedback='按分房自由摆放'}
    $why=@{
        sequence='逐步收放未通过';attributes='属性低于对照';retained_limit='超过留屋上限'
        stock='保种补缺可能下降';coverage='目标覆盖可能下降';utility='家具总效用下降'
        net='初筛净收益不足';dynamic_net='长期净收益不足';resources='资源或容量不足';incomplete='模拟未跑完'
    }
    $decision=$result.attribute_comparison
    $chosen=$result.candidates[$result.selected]
    $layout=$chosen.furniture
    $check=$result.sequence_checks[$chosen.furniture_strategy]
    $title=if($decision.fallback){'保留原布局'}else{"家具采用$($strategies[$chosen.furniture_strategy])，分房采用$($strategies[$chosen.cat_strategy])"}
    "家具联合预览    ·    $title"
    "加权属性    原布局 {0:N2}    贪心 {1:N2}    最终 {2:N2}    新方案最低要求 {3:N2}" -f $decision.original,$decision.greedy,$decision.selected,$decision.required
    if(!$decision.meets_floor){'没有通过全部检查的替换方案。原布局低于属性对照，本次未达标。'}
    "最终总效用 {0:N2}    豁免加分 {1:N2}    套装偏好 {2:N2}    搬动成本 {3:N2}" -f $layout.utility,$layout.exemption_score,$layout.set_score,$layout.change_cost
    if($result.evolution_model){
        $count=0
        foreach($entry in $layout.rooms.GetEnumerator()){
            $evo=$entry.Value.evolution
            if(!$evo.scored){continue}
            $count++
            $old=$result.search.original.rooms[$entry.Key]
            "{0} · {1}    变异值 {2} → {3}    房内活猫 {4} 只    变异评分 {5:N2}" -f ($roomNames[$entry.Key] ?? $entry.Key),$roles[$evo.role],$old.base.Evolution,$entry.Value.base.Evolution,$evo.living,$evo.score
            "每夜预计尝试 {0:N2} → {1:N2} 次    其中完整池 {2:N2} → {3:N2} 次" -f $old.evolution.expected_attempts,$evo.expected_attempts,$old.evolution.expected_full_pool_attempts,$evo.expected_full_pool_attempts
            if($evo.attempt_probability -le 0){'该房间的变异值未达正数，当前布局无法通过房间效果获得新变异。'}
            elseif($evo.living -eq 0){'该房间没有活猫，当前布局不产生变异尝试。'}
            elseif($evo.full_pool_given_attempt -le 0){'变异值超过 10 后才有机会进入完整池。'}
            elseif($evo.expected_full_pool_attempts -lt $old.evolution.expected_full_pool_attempts){'此方案减少了该房间的完整池尝试机会，请核对其他收益。'}
        }
        if($count){
            if($result.evolution_model.eligible_only){'仅计有可尝试部位且资料完整的在房活猫。完整池也包含普通变异。'}
            else{'按分房后的活猫数估算，尚未排除没有可变异部位的猫。完整池也包含普通变异。'}
        }
        else{'未指定变异或变异打架房，本次不计变异收益。'}
        if($result.evolution_model.legacy_weights_ignored){'已按房间用途计算变异收益，旧变异线性权重和固定档位奖励不再使用。'}
    }
    "收起 $($result.preview.store_first.Count) 件    放置 $($result.preview.place_after_storage.Count) 件    移房 $($chosen.cat_moves.Count) 步"
    "收放途中最低食物容量 $($check.minimum_food_capacity)    最终容量 $($layout.food_capacity)    全屋吸引力 $($layout.appeal)"
    $reasons=@()
    $passed=0
    foreach($option in $result.candidates.Values){
        if(!$option.screen){continue}
        if($option.screen.accepted){$passed++}
        foreach($reason in $option.screen.reasons){$reasons+=$why[$reason]}
    }
    "去重后 $($result.candidates.Count - 1) 个备选    初筛通过 $passed 个    长期复核 $($result.population_trials.Count) 个"
    if($reasons.Count){
        '初筛未通过的原因可重叠    '+(($reasons | Group-Object | ForEach-Object {"$($_.Name) $($_.Count)"}) -join '    ')
    }
    foreach($pair in $result.population_trials.GetEnumerator()){
        $option=$result.candidates[$pair.Key]
        $verdict=if($pair.Value.accepted){'通过'}else{($pair.Value.reasons.ForEach({$why[$_]})) -join '、'}
        "家具 {0}    分房 {1}    长期净收益下界 {2:N3}    {3}" -f $strategies[$option.furniture_strategy],$strategies[$option.cat_strategy],$pair.Value.net_lower_with_margin,$verdict
    }
    if($result.confirmation){
        if($decision.independent_confirmation){'独立种子复核通过。'}else{'独立种子复核未通过    '+($result.confirmation.reasons.ForEach({$why[$_]}) -join '、')}
    }
    foreach($entry in $result.donor_bottlenecks.GetEnumerator()){
        $emphasis=@{Comfort='舒适';Stimulation='刺激';none='无'}[$entry.Value.emphasis]
        "$($roomNames[$entry.Key] ?? $entry.Key)    供体 $($entry.Value.donors)    加权属性 $emphasis"
    }
    if($check.steps.Count){
        $names=@{}
        foreach($item in (Read-StudioData $frozen).furniture){
            $name=$item.catalog.name['zh-cn']
            $names[$item.instance_id]=if($name){$name.Replace([string][char]0x200B,'')}else{$item.type_id}
        }
        '以下顺序仅供预览。游戏内每步需重新核对；家具摆好后再重新规划移房。'
        $index=0
        foreach($step in $check.steps){
            $a=$step.action
            $verb=if($a.kind -eq 'StoreFurniture'){'收起'}else{'摆放'}
            $index++
            "$index. $verb    $($names[$a.subject_id]) #$($a.subject_id)    $($roomNames[$a.room_id] ?? $a.room_id) ($($a.xy -join ', '))    容量 $($step.food_capacity)"
        }
    }
    foreach($move in $chosen.cat_moves){
        "猫 $($move.subject_id)    $($roomNames[$move.source_room] ?? $move.source_room) → $($roomNames[$move.target_room] ?? $move.target_room)"
    }
}
function Compare-NightForecast($result,$signature){
    $mc=$result.monte_carlo_comparison
    if(!$result.final_selection.selected_layout){$state.lastForecast=$null;return}
    $previous=$state.lastForecast
    $moves=@($result.action_preview.actions | ForEach-Object {"$($_.subject_id)→$($roomNames[$_.target_room] ?? $_.target_room)"} | Sort-Object)
    $state.lastForecast=@{signature=$signature;seed=$mc.seed;moves=$moves}
    if(!$previous -or $previous.signature -cne $signature){return}
    if($previous.seed -eq $mc.seed){
        '种子与上次相同，这次不算独立复测。'
    }elseif(($previous.moves -join ',') -ceq ($moves -join ',')){
        "与上次种子 $($previous.seed) 的移房名单及目标房间一致。两次一致仍不能保证实际收益。"
    }else{
        $old=if($previous.moves.Count){$previous.moves -join '、'}else{'不移房'}
        "两次推荐不同，建议增加模拟次数后再决定。上次种子 $($previous.seed)    $old"
    }
}
function Format-NightForecast($result){
    $mc=$result.monte_carlo_comparison
    $choice=$result.final_selection
    $names=@{original='原布局';greedy='贪心';annealed='退火'}
    $metrics=@{newborn_recovery_candidates='保种缺口补充';distinct_retained_profile_candidates='命中方案的留屋幼猫'
        retained_target_skill_candidates='目标技能';retained_all7='全七';negative_native_coi_risk='降低近亲风险'
        negative_new_disorder_attempt_risk='降低新增障碍尝试风险';retained_policy_offspring='符合策略的留屋幼猫'}
    if(!$mc.layouts){
        "没有可预测的布局。请先检查分房预览中的容量和保护条件。$($result.reason)"
        return
    }
    $selected=$choice.selected_layout
    "第 $($mc.day) 日入夜    ·    每种布局 $($mc.samples) 次模拟    ·    种子 $($mc.seed)"
    if($mc.assumed_away_ids){"本次预测假设盒内猫 $($mc.assumed_away_ids -join '、') 不在舍。实际出发与否由你决定。"}
    '出生候选包含所有新生幼猫。留屋数已考虑全屋名额和房间豁免。± 后是单夜标准差，表示模拟中不同夜晚的波动。'
    foreach($key in 'original','greedy','annealed'){
        $layout=$mc.layouts[$key]
        if(!$layout){continue}
        $flag=if($key -eq $selected){'推荐'}elseif($key -in $choice.excluded_blocked_previews){'移房受阻'}else{'对照'}
        $born=$layout.potential_births
        $kept=$layout.retained_offspring
        '{0}（{1}）    移房 {2} 步    候选 {3:N2} ± {4:N2}    留屋 {5:N2} ± {6:N2}' -f
            $names[$key],$flag,$result[$key].moves,$born.mean,$born.single_night_standard_deviation,$kept.mean,$kept.single_night_standard_deviation
    }
    if(!$selected){
        '没有可按顺序执行的移房方案。本次仅显示模拟对照。'
        return
    }
    if(!$mc.layouts[$selected] -or $result.action_preview.selected_layout -cne $selected){
        throw '最终布局与移房预览不一致。'
    }
    '优先比较保种、育种目标等指标。仅增加留屋总数未必值得搬动。'
    foreach($decision in $choice.decisions){
        $why=switch($decision.reason){
            'higher-priority retained metric improves' {'改善'}
            'higher-priority retained metric worsens' {'变差'}
            'indistinguishable; kept fewer moves' {'未见差异，保留移动较少的方案'}
            default {'差异尚不确定，保留移动较少的方案'}
        }
        $metric=if($decision.evidence.Count -and $decision.reason.StartsWith('higher-priority')){
            $metrics[$decision.evidence[-1].metric]
        }
        $margin=if($metric){
            $ev=$decision.evidence[-1]
            '（差值含抽样余量 {0:+0.000;-0.000;0} 至 {1:+0.000;-0.000;0}）' -f
                $ev.difference_lower_with_sampling_margin,$ev.difference_upper_with_sampling_margin
        }
        "$($names[$decision.candidate]) 对比 $($names[$decision.incumbent])    $metric$why$margin"
    }
    $layout=$mc.layouts[$selected]
    "推荐布局 · $($names[$selected])    按出生房间统计，尚未计入次日移房"
    foreach($room in $model.rooms){
        $row=$layout.rooms[$room.id]
        if(!$row){throw "缺少房间预测 $($room.id)"}
        $limit=if($room.blocked){'禁育'}elseif($null -eq $room.exempt){'豁免未知'}elseif($room.exempt){'豁免'}else{'限额'}
        '{0}（{1}）    候选 {2:N2}    留屋 {3:N2}    产仔 {4:N2} 次    双胎 {5:N2} 次' -f
            ($roomNames[$room.id] ?? $room.id),$limit,$row.potential_births.mean,$row.retained_offspring.mean,$row.birth_events.mean,$row.twin_events.mean
    }
    foreach($entry in $layout.profiles.GetEnumerator()){
        $v=$entry.Value
        if($v.at_least_one_upper.mean -eq 0){
            "方案 $($entry.Key)    本轮模拟未出现命中并留屋的幼猫，不能据此判定概率为零。"
        }else{
            '方案 {0}    命中并留屋 {1:N3}–{2:N3} 只    至少一只的概率 {3:P3}–{4:P3}' -f
                $entry.Key,$v.retained_lower.mean,$v.retained_upper.mean,$v.at_least_one_lower.mean,$v.at_least_one_upper.mean
        }
    }
    if($layout.profiles.Count){'方案上下界反映未确定的遗传结果，同一只猫可命中多个方案。'}
    '预测尚未充分校准，移房仅供预览。'
    foreach($move in $result.action_preview.actions){
        "猫 $($move.subject_id)    $($roomNames[$move.source_room] ?? $move.source_room) → $($roomNames[$move.target_room] ?? $move.target_room)"
    }
}
function Format-StudioProtection($reasons){
    $labels=@{
        manual_room='手动房';manual_lock='手动锁定或指定保护';unknown_lock='锁定状态未知';unknown_liveness='生存状态未知'
        dead='已死亡';stray='未接收的野猫';boxed='已在出征盒';pending_delivery='待送达';outside='不在房间'
        unknown_resident='住户身份待核对';not_eligible='游戏判定不可出征';eligibility_unknown='出征资格未知'
        all7_bridge='全七组合暂留';not_all7='未确认基础属性全七';injured='受伤';injury_unknown='伤势未知';birth_defect='有出生缺陷'
        defects_unknown='出生缺陷未知';task='任务保护';safe_list='安全名单';planned_parent='当晚预定亲本'
        retired_or_unknown='已退休或退休状态未知';kitten='幼猫';disorder='有障碍';health_or_unknown='筛选资料不全'
        asset_library_not_initialized='保护库未初始化';unknown_skill_assets='技能资料不全'
        outside_resident_stock='暂不计入在舍存量';target_skill_donor='目标技能供体'
        profile_carrier='方案携带者';profile_skill_donor='方案技能供体';profile_trait_donor='方案性状供体'
        unique_profile_trait='唯一性状供体';valuable_part='重要部位'
    }
    $details=foreach($reason in $reasons){
        $key,$rest=$reason -split ':',2
        $label=$labels[$key] ?? $key
        if($key -eq 'valuable_part'){$rest=$categories[$rest] ?? $rest}
        if($key -in 'profile_trait_donor','unique_profile_trait' -and $rest -match '^(.+):([^:]+):([^:]+:[0-9]+)$'){
            $goal,$slot,$id=$Matches[1],$Matches[2],$Matches[3]
            $part=$library["$slot/$id"].name
            $rest="$goal · $($categories[$slot] ?? $slot) $($part ?? $id)"
        }
        if($rest){"$label（$rest）"}else{$label}
    }
    $details -join '、'
}
function Update-ExcludedCats {
    $q=$ui.ExcludedSearch.Text.Trim()
    $lines=@($state.excludedRows.Where({$_.Contains($q,[StringComparison]::OrdinalIgnoreCase)}))
    $ui.ExcludedCount.Text="显示 $($lines.Count) / $($state.excludedRows.Count) 只"
    $ui.ExcludedList.Text=$lines -join [Environment]::NewLine
}
$ui.ExcludedSearch.Add_TextChanged({Update-ExcludedCats})
$ui.Excluded.Add_Expanded({$ui.Trips.IsExpanded=$false})
$ui.Trips.Add_Expanded({$ui.Excluded.IsExpanded=$false})
function Show-StudioReport($kind,$result){
    if($result.game_writes -ne $false){throw '报告缺少只读标记。'}
    switch($kind){
        'Evolution' {
            $now=if(Test-Path -LiteralPath $evoFile){(Get-FileHash -LiteralPath $evoFile).Hash}
            if($now -ne $state.evoHash){throw '探索记录已变化，请重新预览。'}
            Write-StudioData $evoFile $result.ledger
            $state.evoReview=$null
            $state.evoRecord=$result.ledger
            $ui.EvoHolds.ItemsSource=@(foreach($p in $result.protected.GetEnumerator()){
                [pscustomobject]@{Label="$($p.Key)  $($result.rows[$p.Key].name)   $($p.Value.parts -join '、')";Id=$p.Key;Hold=$p.Value}
            })
            Format-ExplorationReport $result
        }
        'Forecast' {
            $lines=@(Format-NightForecast $result)
            Compare-NightForecast $result $state.job.signature
            $lines
        }
        'Disposition' {
            Show-ResidentDecisions $result
            $ui.DecisionCount.Text
        }
        'Routes' {
            $state.routeDir=$state.out
            $joint=$result.backcross_proposals.joint_start
            $items=@(foreach($route in $result.backcross_proposals.input.routes){
                $projection=$result.conditional_backcross_lookahead.routes.Where({$_.id -ceq $route.id})[0]
                if(!$projection){throw '缺少路线推演结果。'}
                $prob=$projection.generations[-1].complete_profile_probability_given_route_births
                $steps=@($route.steps | Select-Object -Skip 1 | ForEach-Object {$_.partner_id})
                $range=if($null -eq $prob.lower -or $null -eq $prob.upper){'未知'}else{'{0:P2} – {1:P2}' -f $prob.lower,$prob.upper}
                $recommended=$route.id -cin $joint.route_ids
                $mark=if($recommended){'建议 · '}else{''}
                $where=$route.steps[0].room_id
                $label="$mark$($route.profile_id)    $($roomNames[$where] ?? $where)    $($route.parent_a) × $($route.parent_b)    →    $($steps -join ' → ')    路线末代组合 $range"
                if($joint.donor_gaps[$route.id]){$label+="    供体不足 $($joint.donor_gaps[$route.id] -join '、')"}
                [pscustomobject]@{Label=$label;Route=$route;Recommended=$recommended}
            })
            $ui.Routes.ItemsSource=$items
            $ui.Routes.Visibility='Visible'
            $ui.Register.IsEnabled=$items.Count -gt 0 -and !$model.tracking.in_scope
            $ui.JointPanel.Visibility=if($items.Count){'Visible'}else{'Collapsed'}
            $ui.JointSelect.IsEnabled=$joint.route_ids.Count -gt 0
            $ui.JointNotice.Text='可手动多选。建议组合只检查首代配对，不会自动移房。'
            "可选路线 $($items.Count) 条    ·    选择一条或多条后导出。"
            if($joint.route_ids.Count){
                $layout=@{original='原布局';greedy='贪心';annealed='退火';capacity_repair='容量修复'}[$joint.layout]
                "建议组合覆盖 $($joint.route_ids.Count) 个方案    ·    $layout    ·    需要移房 $($joint.moves) 步"
                foreach($pair in $joint.shared_future_partners){
                    "第 $($pair.generation) 代有 $($pair.routes) 条路线共用亲本 $($pair.partner_id)，需错开配对或更新供体。"
                }
                if($joint.moves){'导出只登记任务，不会执行上述布局。移房前请重新核对当日计划。'}
            }
            if($joint.deferred_profiles.Count){"建议组合暂未覆盖    $($joint.deferred_profiles -join '、')"}
            '箭头后是后续亲本 ID。概率以各代都成功出生为条件，尚未计入留屋筛选。只有在舍后代才推进任务。'
            if($model.tracking.in_scope){'已绑定任务，不能覆盖现有台账。请在概览查看任务状态。'}
        }
        'Register' {
            if($result.status -ne 'offline_feasible' -or $result.tasks.tasks.Count -ne $state.selectedCount){
                throw '登记后无法满足分房约束或任务数不一致。'
            }
            foreach($task in $result.task_frontiers){
                if(!$task.pairs.Count){throw "路线 $($task.id) 供体或亲本不足，未导出。$($task.donor_gaps.missing -join '、')"}
            }
            $policy=Read-StudioData "$($state.out)/policy.json"
            if(!$policy.asset_library_initialized -or $result.save_id -cne $model.save_id -or
               $result.game_build_id -cne $model.game_build_id -or $result.day -ne $model.day){throw '保护库或快照身份无效。'}
            $target="$($state.out)/task-tracking.json"
            Write-StudioData $target @{schema_version=1;enabled=$true;save_id=$result.save_id;game_build_id=$result.game_build_id
                executable_sha256=$result.executable_sha256;policy=$policy;tasks=$result.tasks}
            "已导出 $($result.tasks.tasks.Count) 条任务    ·    尚未部署"
            foreach($task in $result.tasks.tasks){"$($task.id)    保护 $($task.protected_participant_ids -join '、')"}
            $target
        }
        'Plan' {
            "分房预览    ·    $($result.status)    $($result.reason)"
            $unsafe=@($result.room_scenarios.Where({!$_.safe -and $_.role -ne 'manual'}).id)
            if($unsafe.Count){
                $care=@((Read-StudioData $frozen).cats.Where({
                    $_.alive -and !$_.stray -and $_.room_id -cin $unsafe -and ($_.injured -or $_.is_kitten)
                }))
                foreach($cat in $care){
                    $why=if($cat.is_kitten){'幼猫'}else{'受伤'}
                    "需要安全房    $($cat.id) $($cat.name)    $why    当前在$($roomNames[$cat.room_id] ?? $cat.room_id)"
                }
            }
            if($result.capacity_diagnostics.safe_slot_shortfall){
                "安全房还缺 $($result.capacity_diagnostics.safe_slot_shortfall) 个位置"
            }
            $cleanup=$result.cleanup_preview.actions
            $dead=@($cleanup.Where({$_.kind -eq 'TrashDeadCat'}))
            $poop=@($cleanup.Where({$_.kind -eq 'CleanPoop'}))
            "移房 $($result.action_preview.actions.Count) 步    ·    清理预览    死猫 $($dead.Count) 只    粪便 $($poop.Count) 件"
            foreach($item in $dead){"死猫 $($item.subject_id)    $($roomNames[$item.source_room] ?? $item.source_room)"}
            foreach($group in ($poop | Group-Object source_room)){
                "$($roomNames[$group.Name] ?? $group.Name)    粪便 $($group.Count) 件"
            }
            foreach($v in $result.action_preview.actions){"$($v.subject_id)    $($roomNames[$v.source_room] ?? $v.source_room) → $($roomNames[$v.target_room] ?? $v.target_room)"}
            if($result.capacity_diagnostics){$result.capacity_diagnostics | ConvertTo-Json -Depth 10}
            foreach($entry in $result.assets.protected_cats.GetEnumerator()){"保护 $($entry.Key)    $(Format-StudioProtection $entry.Value)"}
        }
        'Expedition' {
            $state.poolDir=$state.out
            $state.parents=$result.planned_parents
            $state.trips=@()
            $ui.TripSummary.Text='尚未添加行程。'
            $ui.Travelers.ItemsSource=@(foreach($cat in $result.pool){
                $origin=$roomNames[$cat.origin] ?? $cat.origin
                $active=Format-StudioSkills abilities $cat.skills
                $passive=Format-StudioSkills passives $cat.passives
                $label="$($cat.id)    $($cat.name)    $origin    主动 $active    被动 $passive"
                if($cat.matches.Count){$label+="    匹配 $($cat.matches -join '、')"}
                [pscustomobject]@{Id=$cat.id;Label=$label}
            })
            $state.excludedRows=@(foreach($cat in $model.cats){
                if(!$result.excluded.Contains($cat.id)){continue}
                $room=if(!$cat.room){'屋外'}elseif($cat.room -eq 'AdventureBox'){'出征盒'}elseif($cat.room -eq 'HousePipe'){'待送达'}else{$roomNames[$cat.room] ?? $cat.room}
                "$($cat.id)    $($cat.name)    $room    $(Format-StudioProtection $result.excluded[$cat.id])"
            })
            $ui.ExcludedSearch.Clear()
            Update-ExcludedCats
            $ui.Excluded.Header="查看未入选原因    $($state.excludedRows.Count) 只"
            $ui.Excluded.Visibility='Visible'
            $ui.Excluded.IsExpanded=$result.pool.Count -eq 0
            $ui.Trips.Visibility='Visible'
            $ui.Trips.IsExpanded=$result.pool.Count -gt 0
            "候选群 $($result.pool.Count) 只    ·    自由配队    ·    预定亲本 $($result.planned_parents.Count) 只"
            "受管房初筛 $($result.counts.eligible)    ·    基础全七 $($result.counts.all7)    ·    无伤无缺陷全七 $($result.counts.healthy)    ·    再排除障碍 $($result.counts.strict)"
            if(!$result.tasks_observed){'未取得当日任务保护，仅可作为历史分析。'}
            foreach($item in $ui.Travelers.ItemsSource){$item.Label}
            if($result.profiles.donor_inventory){'供体按性状分别列出，包含已预留的亲本。请先核对任务与保护名单。'}
            foreach($a in $result.profiles){
                "$($a.id)    携带 $($a.carriers)    可繁殖 $($a.confirmed_breeders)    年轻亲本 $($a.young_breeders)    独立普通配对 $($a.maximum_disjoint_ordinary_pairs)"
                $gaps=@(if($a.carrier_deficit){"携带者 $($a.carrier_deficit) 只"}
                    if($a.breeder_deficit){"亲本 $($a.breeder_deficit) 只"}
                    if($a.young_deficit){"年轻亲本 $($a.young_deficit) 只"}
                    if($a.ordinary_pair_deficit){"独立普通配对 $($a.ordinary_pair_deficit) 对"})
                if($gaps.Count){"    保种缺口    $($gaps -join '、')"}
                Format-DonorInventory $a.donor_inventory
            }
        }
        'Furniture' {
            Format-FurnitureDecision $result
        }
        'Population' {
            $key=[string]$result.scenario.days
            $method=$result.scenario.strategy ?? 'daily'
            "种群策略    $($strategyNames[$method])"
            $partials=@(Format-PartialDonors $result.branches.daily.first_path)
            if($partials.Count){
                '首条模拟路径用到的单侧供体，按方案首次出现列出。单侧命中不保证后代继承。'
                $partials
            }
            if($method -eq 'staged'){
                if($result.scenario.prioritize_stage_gaps){'实验性缺口加权已开启，尚未观察到稳定增益。'}
                $phases=@{start='开荒';establish='建立全七';outcross='洗血';mutation='补变异';skills='合并技能'
                    merge='合并分支';recovery='恢复供体';expansion='补足保种配额';production='量产'}
                $prior=''
                '首条模拟路径的阶段变化'
                foreach($night in $result.branches.daily.first_path){
                    if(!$night.stage -or $night.stage -eq $prior){continue}
                    $prior=$night.stage
                    $targets=if($prior -eq 'expansion'){$night.expansion_targets}elseif($prior -eq 'skills'){$night.split_skills}
                    $why=if($targets){"    $($targets -join '、')"}else{''}
                    "第 $($night.night) 夜    $($phases[$prior])$why"
                }
                if(!$prior){'路径在首次重排前停止。'}
            }
            "种群模拟    ·    $key 夜    $($result.scenario.trials) 对路径    ·    模拟假设未经长期实机校准"
            if($result.assumed_away_ids){"各组均假设盒内猫 $($result.assumed_away_ids -join '、') 在这 $key 夜内不回舍。取消入箱或归来后请刷新快照。"}
            if($result.purity_minus_standard){
                $base=$result.branches.daily[$key].means_through_stop
                $extra=$result.skill_purity.daily[$key].means_through_stop
                $change=$result.purity_minus_standard.daily
                '技能纯化对照    ·    原策略 → 提高目标技能占比的排序权重'
                '只统计符合策略、完整命中含技能方案的新增留屋幼猫。同一只只计一次。纯化要求该方案指定的技能类别内没有额外技能。'
                '累计命中 {0:N2} → {1:N2}    其中纯化 {2:N2} → {3:N2}' -f $base.skill_hits,$extra.skill_hits,$base.clean_skill_hits,$extra.clean_skill_hits
                '期末在舍存活 {0:N2} → {1:N2}    其中纯化 {2:N2} → {3:N2}' -f $base.skill_alive,$extra.skill_alive,$base.clean_skill_alive,$extra.clean_skill_alive
                '纯化组减去原策略    移房 {0:N2}    耗粮 {1:N2}    超容量天数 {2:N2}    存活目标覆盖下界 {3:N2}' -f $change.moves,$change.consumed,$change.over_capacity_days,$change.surviving_lower
                if($change.pairs -gt 1){
                    '期末纯化存活差值 {0:N2}    配对标准误 {1:N2}' -f $change.clean_skill_alive,$change.paired_standard_error.clean_skill_alive
                }else{'仅一对路径，暂无法估计差值波动。'}
                if(!$change.complete){'部分路径提前停止，数量仅统计到停止时。'}
            }
            if($result.scenario.initial_adoptions){
                if(!$result.initial_visitors.Count){'没有符合接收规则的当前访客，请核对保护库、目标、洗血房及容量。'}
                foreach($guest in $result.initial_visitors){
                    "首日模拟接收    $($guest.id)    $($guest.name)    →    $($roomNames[$guest.room] ?? $guest.room)"
                }
            }
            '首次达成按新增留屋后代计算。方案单独统计时不要求全七。提前停止仍计入分母，未达相应比例显示 —。P50 和 P90 的单位为夜。'
            foreach($name in 'fixed','daily'){
                $arm=$result.branches[$name][$key]
                $means=$arm.means_through_stop
                $branchName=if($name -eq 'fixed'){'固定布局'}else{$strategyNames[$method]}
                "$branchName    完整路径 $($arm.completed)/$($result.scenario.trials)    平均候选 $($means.candidates)    平均留屋 $($means.retained)    平均移动 $($means.moves)"
                if($null -ne $arm.unresolved_part_fraction){
                    "留屋后代部位未确定比例 {0:P1}    未知部位不计作确认达标。" -f $arm.unresolved_part_fraction
                }
                if($result.adoption_minus_none){
                    $delta=$result.adoption_minus_none[$name]
                    "访客亲生留屋 {0:N2}    含后续世代 {1:N2}    期末在舍存活后代 {2:N2}" -f $means.visitor_parent_retained,$means.visitor_line_retained,$means.visitor_line_alive
                    "接收减去不接收    耗粮 {0:N2}    留屋 {1:N2}    存活目标覆盖下界 {2:N2}    超容量天数 {3:N2}" -f $delta.consumed,$delta.retained,$delta.surviving_lower,$delta.over_capacity_days
                    if($delta.pairs -gt 1){"留屋差值的配对标准误 {0:N2}" -f $delta.paired_standard_error.retained}
                    if(!$delta.complete){'接收对照有提前停止的路径。'}
                }
                if($result.travel_minus_home){
                    $diff=$result.travel_minus_home[$name]
                    "平均出征 $($means.departures) 只次    返回 $($means.returns)    仍在外 $($means.still_away)    未成行 $($means.missed_departures)    回归超容量 $($means.crowded_returns)"
                    "出征减去留家    耗粮 {0:N2}    候选 {1:N2}    留屋 {2:N2}    超容量天数 {3:N2}" -f $diff.consumed,$diff.candidates,$diff.retained,$diff.over_capacity_days
                    if($diff.pairs -gt 1){
                        "配对标准误    耗粮 {0:N2}    候选 {1:N2}    留屋 {2:N2}" -f $diff.paired_standard_error.consumed,$diff.paired_standard_error.candidates,$diff.paired_standard_error.retained
                    }else{'仅一对路径，暂无法估计差值波动。'}
                    if(!$diff.complete){'存在提前停止的路径，差值只统计到停止时。'}
                }
                Format-FirstHits $arm $result.tracked_profiles $result.scenario.trials
            }
            if($result.branches.comparison[$key].robust_coverage_gain){'本组样本通过增益门槛，仍需独立种子复核。'}else{'未通过稳健增益门槛。'}
        }
    }
}
function Add-StudioTrip {
    if($state.job){throw '请等待本次模拟完成。'}
    $ids=@(foreach($item in $ui.Travelers.SelectedItems){$item.Id})
    if(!$ids.Count){throw '请先从候选群选择猫。'}
    $start=Get-StudioNumber $ui.StartNight 1 $cfg.population.days
    $duration=Get-StudioNumber $ui.AwayNights 1 1000
    foreach($trip in $state.trips){
        if($trip.start_night -ge $start+$duration -or $start -ge $trip.start_night+$trip.away_nights){continue}
        foreach($id in $ids){if($id -cin $trip.cat_ids){throw "猫 $id 的出征时间重叠。"}}
    }
    $state.trips+=@(@{start_night=$start;away_nights=$duration;cat_ids=$ids})
    $ui.TripSummary.Text=@(foreach($trip in $state.trips){
        "第 $($trip.start_night) 夜起离家 $($trip.away_nights) 夜    $($trip.cat_ids -join '、')"
    }) -join [Environment]::NewLine
    $ui.Travelers.UnselectAll()
    Set-StudioStatus '行程仅在本窗口生效。点“模拟种群变化”查看同种子留家对照。重新计算候选群会清空行程。'
}
$ui.Schedule.Add_Click({try{Add-StudioTrip}catch{Set-StudioStatus "$_" $true}})
$ui.ClearTrips.Add_Click({$state.trips=@();$ui.TripSummary.Text='尚未添加行程。'})
function Start-StudioPreview([string]$kind){
    if($state.job){throw '已有预览正在运行。'}
    if($disposition.pending){throw '请等待单猫回执，勿重复提交。'}
    if($kind -eq 'Disposition'){Clear-ResidentReview}
    if($kind -eq 'Population' -and $ui.Purity.IsChecked -and
       !$cfg.policy.profiles.Where({$_.skills.Count -or $_.passives.Count}).Count){
        throw '技能纯化对照需要至少一个包含主动或被动技能的育种方案。'
    }
    Export-StudioSettings $false
    $out=$state.out
    if($kind -eq 'Population' -and $state.trips.Count){
        foreach($part in 'policy','planner','rules','expedition'){
            if((Get-FileHash "$out/$part.json").Hash -cne (Get-FileHash "$($state.poolDir)/$part.json").Hash){
                throw '选育目标、房间或出征条件已变化。请重新计算候选群后安排出征。'
            }
        }
        $scenario=Read-StudioData "$out/population.json"
        $scenario.expeditions=$state.trips
        $scenario.expedition_filters=Read-StudioData "$out/expedition.json"
        $scenario.expedition_filters.planned_parents=$state.parents
        $scenario.compare_staying_home=$true
        Write-StudioData "$out/population.json" $scenario
        $ui.Trips.IsExpanded=$false
    }
    $target="$out/result.json"
    $ui.Excluded.Visibility='Collapsed'
    $ui.Excluded.IsExpanded=$false
    if($kind -ne 'Register'){
        $ui.Register.IsEnabled=$false
        $ui.Routes.Visibility='Collapsed'
        $ui.JointPanel.Visibility='Collapsed'
        $ui.Routes.ItemsSource=$null
    }
    $program=if($kind -in 'Routes','Register','Forecast'){'Plan'}elseif($kind -eq 'Disposition'){'Studio'}elseif($kind -eq 'Evolution'){'Review'}else{$kind}
    $info=[Diagnostics.ProcessStartInfo]::new("$bin/AutoHouse$program.exe")
    $info.UseShellExecute=$false
    $info.CreateNoWindow=$true
    $info.RedirectStandardError=$true
    $info.StandardErrorEncoding=[Text.Encoding]::UTF8
    $info.RedirectStandardOutput=$true
    $info.StandardOutputEncoding=[Text.Encoding]::UTF8
    $paths=if($kind -eq 'Evolution'){
        $state.evoHash=$null
        $request=@{}
        if(Test-Path -LiteralPath $evoFile){
            $state.evoHash=(Get-FileHash -LiteralPath $evoFile).Hash
            $request.ledger=Read-StudioData $evoFile
        }
        if($state.evoReview){$request.reviews=@($state.evoReview);$state.evoReview=$null}
        Write-StudioData "$out/exploration.json" @{evolution=$request}
        @($frozen,"$out/daily.json","$out/exploration.json")
    }elseif($kind -eq 'Disposition'){
        @($frozen,$Catalog,$rules,$target,"$out/settings.json",'--review-disposition')
    }elseif($program -eq 'Plan'){
        @('--snapshot',$frozen,'--policy',"$out/policy.json",'--rules',"$out/rules.json",'--planner',"$out/planner.json",'--output',$target,'--manual','--cleanup-poop')
    }else{
        @($frozen,"$out/policy.json","$out/planner.json","$out/rules.json","$out/$($kind.ToLowerInvariant()).json",$target)
    }
    if($kind -eq "Expedition"){$paths+=$Catalog}
    if($kind -eq 'Forecast'){
        $samples=Get-StudioNumber $ui.ForecastSamples 2 100000
        $seed=Get-StudioNumber $ui.ForecastSeed 0 2147483647
        Write-StudioData "$out/mc.json" @{samples=$samples;seed=$seed}
        $signature=@($samples;foreach($part in 'policy','planner','rules'){
            (Get-FileHash -LiteralPath "$out/$part.json").Hash
        }) -join '/'
        $paths+=@('--mc',"$out/mc.json")
    }
    if($kind -eq 'Routes'){$paths+=@('--auto-lookahead','--catalog',$Catalog)}
    if($kind -eq 'Register'){
        if($model.tracking.in_scope -or !$ui.Register.IsEnabled -or !$ui.Routes.SelectedItems.Count){throw '请先选择未登记的路线。'}
        if(!$cfg.policy.asset_library_initialized){throw '请先核对并初始化保护库。'}
        if((Get-FileHash "$out/settings.json").Hash -cne (Get-FileHash "$($state.routeDir)/settings.json").Hash){
            throw '设置已改变，请重新推演。'
        }
        $chosen=@(foreach($row in $ui.Routes.SelectedItems){$row.Route})
        $state.selectedCount=$chosen.Count
        Write-StudioData "$out/selected.json" @{schema_version=1;routes=$chosen}
        $paths+=@('--start-tasks',"$out/selected.json")
    }
    foreach($path in $paths){$info.ArgumentList.Add($path)}
    $proc=[Diagnostics.Process]::Start($info)
    $state.job=@{proc=$proc;kind=$kind;target=$target;err=$proc.StandardError.ReadToEndAsync();log=$proc.StandardOutput.ReadToEndAsync()}
    if($kind -eq 'Forecast'){$state.job.signature=$signature}
    if($kind -eq 'Disposition'){$ui.Tabs.SelectedItem=$ui.DispositionTab}else{$ui.Tabs.SelectedItem=$ui.PreviewTab}
    $ui.Result.Text="正在运行 $kind 预览。已固定本次输入，之后的编辑不会影响计算。"
    Set-StudioStatus '计算中，关闭窗口可以停止本次本地计算。'
    $timer.Start()
}
function Complete-StudioPreview {
    $job=$state.job
    if(!$job -or !$job.proc.HasExited){return}
    $timer.Stop()
    try{
        if($job.proc.ExitCode -ne 0){
            if($job.kind -eq 'Furniture' -and $job.err.Result.Contains('Repair original room constraints')){
                throw '当前分房不满足家具优化条件。请先查看分房预览，核对容量、保护名单以及受伤猫和幼猫的安全房安排。预览不会实际移猫。'
            }
            if($job.kind -eq 'Forecast' -and $job.err.Result.Contains('MC resident/sample/layout budget exceeded')){
                throw '模拟规模超过上限。请减少每种布局模拟次数或育种方案数量。'
            }
            throw $job.err.Result
        }
        if($job.kind -eq 'Evolution'){
            $result=$job.log.Result | ConvertFrom-Json -AsHashtable -Depth 100 -DateKind String
            Write-StudioData $job.target $result
        }else{$result=Read-StudioData $job.target}
        $ui.Result.Text=(Show-StudioReport $job.kind $result) -join "`n`n"
        Set-StudioStatus "完成 · $($job.target)"
    }catch{
        $ui.Result.Text="预览未完成`n`n$_"
        Set-StudioStatus '请核对房间、保护库和快照中的出生增强设置。' $true
        if($SelfTest){throw}
    }finally{
        $job.proc.Dispose()
        $state.job=$null
    }
}
. "$PSScriptRoot/Resident-Review.ps1"
$timer.Add_Tick({Complete-StudioPreview})
$ui.Propose.Add_Click({try{Start-StudioPreview Routes}catch{Set-StudioStatus "$_" $true}})
$ui.JointSelect.Add_Click({
    $ui.Routes.UnselectAll()
    foreach($row in $ui.Routes.Items){if($row.Recommended){$null=$ui.Routes.SelectedItems.Add($row)}}
})
$ui.Routes.Add_SelectionChanged({
    $chosen=@($ui.Routes.SelectedItems)
    $shared=@(foreach($item in $chosen){$item.Route.parent_a;$item.Route.parent_b}) |
        Group-Object | Where-Object Count -gt 1 | Select-Object -ExpandProperty Name
    $ui.JointNotice.Text=if($shared){"首代共用亲本 $($shared -join '、')，请分批安排。导出后仍可跟踪多条路线。"}
        elseif($chosen.Count){"已选 $($chosen.Count) 条，首代亲本无重复。自行组合时还需核对房间与配对容量。"}
        else{'可手动多选。建议组合只检查首代配对，不会自动移房。'}
})
$ui.Register.Add_Click({try{Start-StudioPreview Register}catch{Set-StudioStatus "$_" $true}})
$ui.Preview.Add_Click({try{Start-StudioPreview Plan}catch{Set-StudioStatus "$_" $true}})
$ui.Forecast.Add_Click({try{Start-StudioPreview Forecast}catch{Set-StudioStatus "$_" $true}})
$ui.Expedition.Add_Click({try{Start-StudioPreview Expedition}catch{Set-StudioStatus "$_" $true}})
$ui.Simulate.Add_Click({try{Start-StudioPreview Population}catch{Set-StudioStatus "$_" $true}})
$ui.Furniture.Add_Click({try{Start-StudioPreview Furniture}catch{Set-StudioStatus "$_" $true}})
. "$PSScriptRoot/Exploration.ps1"
$ui.Folder.Add_Click({
    $where=if($state.job){Split-Path $state.job.target}elseif($state.out){$state.out}else{$session}
    Invoke-Item -LiteralPath $where
})
$review=@{rows=@()}
function Update-StudioReview {
    $query=$ui.ReviewSearch.Text.Trim()
    $ui.ReviewList.ItemsSource=@($review.rows.Where({
        (!$ui.TargetsOnly.IsChecked -or $_.Value.targets.Count) -and
        ($ui.Formatting.IsChecked -or $_.Value.status -ne '仅排版') -and
        $_.Search.Contains($query,[StringComparison]::OrdinalIgnoreCase)
    }))
    $ui.ReviewList.SelectedIndex=0
    if(!$ui.ReviewList.Items.Count){$ui.ReviewDetail.Text='无符合条件的记录。'}
}
function Show-StudioReview($old,$settings){
    $path=Join-Path $session "review-$([guid]::NewGuid()).json"
    $inputSettings=Read-StudioData $settings
    if($inputSettings.save_id -and $inputSettings.save_id -cne $model.save_id){throw '旧设置属于其他存档。'}
    if($inputSettings.catalog_sha256 -and (Get-FileHash -LiteralPath $old).Hash -cne $inputSettings.catalog_sha256){throw '旧目录与旧设置记录的散列不符。'}
    if((Get-FileHash -LiteralPath $Catalog).Hash -cne $catalogHash){throw '当前目录文件已变化，请重新打开。'}
    $msg=& python -X utf8 "$root/tools/Compare-Catalog.py" $old $Catalog $settings $path 2>&1
    if($LASTEXITCODE){throw "目录对照失败 $msg"}
    $report=Read-StudioData $path
    $names=@{mutations='变异';abilities='主动';passives='被动';sets='套装';disorders='障碍'}
    $review.rows=@(foreach($row in $report.rows){
        $label="$($row.status)   $($names[$row.kind])   $($row.name)   $($row.id)" -replace '[​⁠﻿]',''
        [pscustomobject]@{Label=$label;Value=$row;Search="$label $($row.targets -join ' ')"}
    })
    $ui.ReviewSummary.Text="目录 $($report.previous.Split(':')[0]) → $($report.current.Split(':')[0])    ·    关联目标中 $($report.affected) 项需复核    ·    搜索名称、ID 或方案"
    Update-StudioReview
}
function Compare-StudioTargets($old,$settings){
    try{
        if(!$settings){
            $settings=Join-Path $session "targets-$([guid]::NewGuid()).json"
            Write-StudioData $settings @{policy=$cfg.policy;expedition=$cfg.expedition}
        }
        Show-StudioReview $old $settings
    }catch{
        $review.rows=@()
        Update-StudioReview
        $ui.ReviewSummary.Text="无法复核。$_"
    }
}
$ui.ReviewList.Add_SelectionChanged({
    $item=$ui.ReviewList.SelectedItem
    if(!$item){return}
    $r=$item.Value
    $ui.ReviewDetail.Text=@(
        $item.Label
        if($r.targets.Count){$r.targets -join '、'}else{'未直接引用'}
        foreach($change in $r.changes){
            ""
            $change.field
            "旧    $(ConvertTo-Json -InputObject $change.before -Compress -Depth 80)"
            "新    $(ConvertTo-Json -InputObject $change.after -Compress -Depth 80)"
        }
    ) -join [Environment]::NewLine
})
$ui.ReviewSearch.Add_TextChanged({Update-StudioReview})
$ui.Formatting.Add_Click({Update-StudioReview})
$ui.TargetsOnly.Add_Click({Update-StudioReview})
$ui.CompareCatalog.Add_Click({
    try{Compare-StudioTargets (Request-StudioFile $null '选择旧 catalog.json') $null}catch{Set-StudioStatus "$_" $true}
})
$ui.CompareSettings.Add_Click({
    try{
        $prior=Request-StudioFile $null '选择旧 settings.json'
        Compare-StudioTargets (Request-StudioFile $null '选择对应的旧 catalog.json') $prior
    }catch{Set-StudioStatus "$_" $true}
})
if($reviewSource){
    $ui.ReviewTab.IsSelected=$true
    if($previousCatalog){Compare-StudioTargets $previousCatalog $reviewSource}
    else{$ui.ReviewSummary.Text='旧设置未记录目录副本。请选择对应的旧目录进行复核。'}
    $ui.Promote.Visibility='Visible'
}
$ui.Promote.Add_Click({
    try{
        if(!$reviewSource -or !$ui.Initialized.IsChecked){throw '请先核对受影响的目标并确认保护库。'}
        Export-StudioSettings $true
        if((Get-FileHash -LiteralPath $reviewSource).Hash -cne $reviewHash){throw '原设置已变化，请重新打开。'}
        [IO.File]::Replace($file,$reviewSource,"$reviewSource.$([guid]::NewGuid()).bak")
        $script:file=$reviewSource
        $script:reviewSource=$null
        $ui.Promote.Visibility='Collapsed'
        Set-StudioStatus '已备份旧设置，复核后的配置将在下次打开时使用。'
    }catch{Set-StudioStatus "$_" $true}
})
$window.Add_Closed({
    $receiptTimer.Stop()
    $timer.Stop()
    if($state.job){
        if(!$state.job.proc.HasExited){$state.job.proc.Kill()}
        $state.job.proc.Dispose()
    }
})

if($PreviewResidentId){
    Start-StudioPreview Disposition
    if(!$state.job.proc.WaitForExit(120000)){$state.job.proc.Kill();throw '单猫评估超时。'}
    Complete-StudioPreview
    $found=@($ui.Residents.Items.Where({$_.Data.cat_id -ceq $PreviewResidentId}))
    if($found.Count -ne 1 -or !$found[0].Data.eligible){throw '目标不在待复核名单中。'}
    $ui.Residents.SelectedItem=$found[0]
    Submit-ResidentRequest $false
    $id=$disposition.pending.request.request_id
    Write-Output "请求 $id"
    while($disposition.pending){
        if([Environment]::TickCount64-$disposition.pending.start -gt 60000){throw "请按 $id 核对回执，禁止重发。"}
        Start-Sleep -Milliseconds 300
        Read-ResidentReceipt
    }
    if($ui.RemoveResident.IsEnabled -or !$disposition.previewOnly -or !$disposition.checked){throw '单猫预览未通过。'}
    Write-Output "只读预览通过 $PreviewResidentId    $($state.out)"
    return
}
if($SelfTest){
    $patient=@{id='7';name='测试';origin='Attic';status='home';health_unconfirmed=$true;last_injury_change=@{
        from_day=561;day=563;changes=@(@{name='腿断了';from=2;to=1},@{name='伤势 #7';from=1;to=0})}}
    $healthText=(Format-StudioSelection @{day=560;members=@($patient)} @{}) -join ' '
    if($healthText -notmatch '伤势待核对.*561→563 日.*腿断了 2 → 1（减轻）.*恢复' -or $healthText -match '已伤愈'){throw '伤势核对提示错误'}
    $patient.status='identity_mismatch'
    if(Format-RecentInjuryChange $patient){throw '不能显示其他身份的伤势'}
    $firstHits=@(Format-FirstHits @{milestones=@{'first/target/test'=@{reached=2;p50=3;p90=$null}}} @('test') 4)
    if(!($firstHits -match '方案 test.*2/4.*P50 3.*P90 —') -or !($firstHits -match '全七 \+ test.*0/4.*P50 —')){
        throw 'Missing milestone denominator or zero result'
    }
    $partialExample=@{night=3;routes=@(@{goal='A';partial_donor_slots=@{'7'=@{arms=0.5}}})}
    $partialRows=@(Format-PartialDonors @($partialExample,$partialExample))
    if($partialRows.Count -ne 1 -or $partialRows[0] -notmatch '第 3 夜.*手臂单侧命中'){throw 'Missing single-sided donor'}
    $demoInventory=@{ordinary_males=@('1','2');ordinary_females=@();other_breeders=@()
        sex_balance_shortfall=1;matching_shortfall=0;sources=@{'active:Fixture'=@('1','2');'slot:head'=@()}}
    $stockLines=Format-DonorInventory $demoInventory
    foreach($label in '普通雄猫 2 只，普通雌猫 0 只','缺 1 对','主动 Fixture    1、2','头部    未确认可繁殖供体'){
        if(!($stockLines -match $label)){throw "供体说明缺失 $label"}
    }
    $delayedRoute=@{id='test';profile_id='test';stage='backcross';status='waiting_for_pedigree'
        pairs=@();donor_gaps=@();intermediate_ids=@('2','3')
        unavailable=@(@{id='1';reason='pending_delivery'},@{id='2';reason='breeding_unknown'},
                      @{id='3';reason='breeding_ineligible'})}
    $taskLabels=Format-StudioTasks @{ready=$true;in_scope=$true;protected_ids=@('1','2','3');frontiers=@($delayedRoute)}
    foreach($label in '等待族谱确认','1    待送达','2    繁殖资格未知','3    暂不可繁殖'){
        if(!($taskLabels -match $label)){throw "任务说明缺失 $label"}
    }
    $window.ShowInTaskbar=$false
    $window.ShowActivated=$false
    $window.Left=-24000
    $window.Top=-24000
    $window.WindowStartupLocation='Manual'
    $window.Show()
    Assert-HouseLayout $window $ui.Save $ui.Tabs
    $window.UpdateLayout()
    $content=$window.Content
    $bitmap=[Windows.Media.Imaging.RenderTargetBitmap]::new([int]$content.ActualWidth,[int]$content.ActualHeight,96,96,[Windows.Media.PixelFormats]::Pbgra32)
    $bitmap.Render($content)
    $encoder=[Windows.Media.Imaging.PngBitmapEncoder]::new()
    $encoder.Frames.Add([Windows.Media.Imaging.BitmapFrame]::Create($bitmap))
    $stream=[IO.File]::Create("$session/overview.png")
    try{$encoder.Save($stream)}finally{$stream.Dispose()}
    if($ui.Goals.Items.Count -ne 1 -or !$ui.Library.Items.Count){throw 'Missing initial data'}
    if((Format-StudioMutation '[{"key":"spd","value":"-1"},{"key":"shield","value":"5"}]') -cne '速度 -1    护盾 +5'){throw '变异说明错误'}
    $ui.Tabs.SelectedIndex=2
    $window.UpdateLayout()
    $window.Dispatcher.Invoke([action]{},[Windows.Threading.DispatcherPriority]::ApplicationIdle)
    $ui.Category.IsDropDownOpen=$true
    $window.UpdateLayout()
    if(!$ui.Category.Template.FindName('PART_Popup',$ui.Category).IsOpen){throw '部位下拉菜单未打开'}
    $ui.Category.IsDropDownOpen=$false
    $ui.Search.Text='__missing_studio_entry__'
    if($ui.Library.Items.Count -or $ui.AddTrait.IsEnabled -or $ui.KeepTrait.IsEnabled){throw '空搜索仍可添加性状'}
    $ui.Search.Text=''
    $draftPath="$session/test-draft.json"
    Write-StudioData $draftPath @{catalog_version=$model.catalog_version;save_id=$model.save_id;day=$model.day;keys=@('abilities/Sparks','passives/Barbed')}
    $ui.ImportDraft.RaiseEvent([Windows.RoutedEventArgs]::new([Windows.Controls.Button]::ClickEvent))
    if($ui.Traits.Items.Count -ne 2){throw "Draft import failed $($ui.Status.Text)"}
    $cfg.policy.profiles=@()
    Update-StudioGoals 0
    $ui.GoalName.Text='技能组合'
    Add-StudioGoal $false
    $ui.Category.SelectedIndex=10
    if($ui.Library.SelectionMode -ne 'Extended' -or $ui.Traits.SelectionMode -ne 'Extended'){throw '多选模式未开启'}
    if($ui.Library.Items.Count -ge 2){
        $ui.Library.SelectedItems.Add($ui.Library.Items[1]) | Out-Null
        Edit-StudioBatch $ui.Library $false $false
        if($ui.Traits.Items.Count -ne 2){throw '批量添加失败'}
        $ui.Traits.SelectAll()
        Edit-StudioBatch $ui.Traits $false $true
        if($ui.Traits.Items.Count){throw '批量移除失败'}
    }
    $ui.Search.Text='Sparks'
    $selected=$ui.Library.ItemsSource.Where({$_.id -ceq 'Sparks'})[0]
    Edit-StudioTrait $selected $false $false
    Edit-StudioTrait $selected $false $false
    $ui.Category.SelectedIndex=11
    $ui.Search.Text='倒钩'
    Edit-StudioTrait $ui.Library.ItemsSource.Where({$_.id -ceq 'Barbed'})[0] $false $false
    if($ui.Traits.Items.Count -ne 2){throw 'Skill selection did not deduplicate'}
    $ui.Special.IsChecked=$true
    $ui.Initialized.IsChecked=$true
    $ui.Skill.IsChecked=$true
    foreach($e in $roomEditors){if($e.role.IsEnabled){$e.role.SelectedIndex=1;$e.safe.IsChecked=$true}}
    Export-StudioSettings $true
    $saved=Read-StudioData $file
    Show-StudioReview (Join-Path $history "$catalogHash.json") $file
    $ui.TargetsOnly.IsChecked=$true
    Update-StudioReview
    if($ui.ReviewList.Items.Count -ne 2 -or !$ui.ReviewDetail.Text.Contains('技能组合')){throw 'Missing review targets'}
    $ui.TargetsOnly.IsChecked=$false
    $ui.ReviewSearch.Text='mouth:329'
    if($ui.ReviewList.Items.Count -ne 1){throw 'Missing mouth comparison'}
    $synthetic=Read-StudioData $Catalog
    $synthetic.categories.mutations['mouth:328'].definition.entries[0].value='999'
    Write-StudioData "$session/old-test.json" $synthetic
    Write-StudioData "$session/old-goal.json" @{policy=@{profiles=@(@{id='测试方案';allowed=@{mouth=@('mouth:328')}})}}
    $ui.ReviewSearch.Text=''
    $ui.TargetsOnly.IsChecked=$true
    Show-StudioReview "$session/old-test.json" "$session/old-goal.json"
    if($ui.ReviewList.Items.Count -ne 1 -or !$ui.ReviewDetail.Text.Contains('测试方案') -or
        !$ui.ReviewDetail.Text.Contains('999')){throw 'Missing changed target or old value'}
    $verified=Read-StudioData "$($state.out)/compiled.json"
    if($saved.policy.selection.simplify_breeding_types -or $verified.daily.rules.enhancements.target_passive_ids[0] -cne 'Barbed' -or
        $verified.daily.rules.enhancements.target_active_ids[0] -cne 'Sparks' -or $verified.daily.execute_moves){throw 'Config mapping failed'}
    $reviewSource=$file
    $reviewHash=$initialHash
    $file=Join-Path $directory 'review-test.json'
    $initialHash=$null
    $ui.Initialized.IsChecked=$false
    $click=[Windows.RoutedEventArgs]::new([Windows.Controls.Button]::ClickEvent)
    $ui.Promote.RaiseEvent($click)
    if(!$reviewSource -or (Test-Path $file)){throw 'Unconfirmed settings replaced'}
    $ui.Initialized.IsChecked=$true
    $ui.Promote.RaiseEvent([Windows.RoutedEventArgs]::new([Windows.Controls.Button]::ClickEvent))
    $copies=@(Get-ChildItem -LiteralPath $directory -Filter 'settings.json.*.bak')
    if($reviewSource -or $copies.Count -ne 1 -or (Get-FileHash $copies[0].FullName).Hash -cne $reviewHash -or
        $file -cne (Join-Path $directory 'settings.json')){throw "Review backup failed. $($ui.Status.Text)"}
    $ui.Skill.IsChecked=$false
    Add-StudioGoal $true
    $source=$ui.Cats.SelectedItem.Value.profile
    $expected=@($source.skills)+@($source.passives)
    foreach($ids in $source.allowed.Values){$expected+=@($ids)}
    if(!$expected.Count -or $ui.Traits.Items.Count -ne $expected.Count -or
        @($ui.Traits.Items | Where-Object {$_.id -cnotin $expected}).Count){throw 'Cat profile import failed'}
    $ui.Traits.SelectedIndex=$ui.Traits.Items.Count-1
    if(!$ui.TraitDetail.Text){throw 'Missing trait details'}
    Export-StudioSettings $true
    $fields.food.Text='-1'
    $rejected=$false
    try{Export-StudioSettings $true}catch{$rejected=$true}
    if(!$rejected){throw 'Negative food capacity accepted'}
    $fields.food.Text='500'
    $cfg.population.trials=2
    $cfg.population.days=14
    $cfg.furniture.iterations=100
    $fields.samples.Text='28'
    $fields.packing.Text='100'
    $fields.shortlist.Text='2'
    $cfg.furniture.days=14
    $cfg.furniture.population.trials=2
    $cfg.furniture.population.days=14
    $cfg.policy.profiles=@($cfg.policy.profiles[0])
    Update-StudioGoals 0
    foreach($e in $roomEditors){
        if($e.role.IsEnabled){$e.cap.Text='48'}
        if($e.value.id -eq 'Attic'){$e.role.SelectedIndex=6;$e.safe.IsChecked=$false}
    }
    $ui.ForecastSamples.Text='64'
    foreach($kind in 'Routes','Register','Plan','Forecast','Disposition','Expedition','Population','Furniture','Evolution'){
        if($kind -eq 'Furniture'){
            # This isolated test uses a safe storage room for the original layout.
            foreach($editor in $roomEditors){
                if($editor.value.id -eq 'Attic' -and $editor.role.IsEnabled){$editor.safe.IsChecked=$true}
            }
        }
        if($kind -eq 'Expedition'){
            foreach($editor in $roomEditors){
                if($editor.value.id -eq 'Floor2_Small' -and $editor.role.IsEnabled){
                    $editor.role.SelectedIndex=[array]::IndexOf(@($roles.Keys),'outcross')
                }
            }
        }
        if($kind -eq 'Population'){
            $ui.VisitorLimit.Text='1';$ui.Purity.IsChecked=$true
            $ui.PopulationStrategy.SelectedValue='staged'
        }
        if($kind -eq 'Register'){
            $ui.JointSelect.RaiseEvent([Windows.RoutedEventArgs]::new([Windows.Controls.Button]::ClickEvent))
            if(!$ui.Routes.SelectedItems.Count -or !$ui.JointNotice.Text.Contains('首代亲本无重复')){
                throw 'Missing independent starts'
            }
            if($model.tracking.in_scope){
                if($ui.Register.IsEnabled){throw 'Existing task override allowed'}
                continue
            }
            if(!$ui.Routes.Items.Count){throw 'Missing proposed task routes'}
            $ui.Special.IsChecked=!$ui.Special.IsChecked
            $rejected=$false
            try{Start-StudioPreview Register}catch{$rejected=$_.Exception.Message.Contains('设置已改变')}
            $ui.Special.IsChecked=!$ui.Special.IsChecked
            if(!$rejected -or $state.job){throw 'Stale route accepted'}
        }
        if($kind -eq 'Disposition'){
            $originalDiscard=$ui.DiscardOther.IsChecked
            $ui.DiscardOther.IsChecked=$true
        }
        Start-StudioPreview $kind
        if(!$state.job.proc.WaitForExit(120000)){$state.job.proc.Kill();throw "Timeout $kind"}
        Complete-StudioPreview
        if($kind -eq 'Evolution' -and !$ui.Result.Text.Contains('变异探索')){throw 'Missing exploration report'}
        if($kind -eq 'Plan' -and (!$ui.Result.Text.Contains('清理预览') -or !$ui.Result.Text.Contains('粪便'))){
            throw 'Missing cleanup preview in packaged planner'
        }
        if($kind -eq 'Forecast'){
            foreach($label in '64 次模拟','单夜标准差','候选','留屋','推荐布局','命中并留屋','一楼小房'){
                if(!$ui.Result.Text.Contains($label)){throw "Forecast missing $label"}
            }
            Write-Host $ui.Result.Text
            $ui.ForecastSeed.Text='701'
            Start-StudioPreview Forecast
            if(!$state.job.proc.WaitForExit(120000)){$state.job.proc.Kill();throw 'Forecast repeat timeout'}
            Complete-StudioPreview
            if(!$ui.Result.Text.Contains('上次种子 42') -or !$ui.Result.Text.Contains('种子 701')){
                throw 'Missing independent forecast comparison'
            }
            Write-Host ($ui.Result.Text -split "`n")[0]
        }
        if($kind -eq 'Disposition'){
            if(!$ui.Residents.Items.Count -or $ui.CheckResident.IsEnabled -or $ui.RemoveResident.IsEnabled){throw 'Archive isolation failed'}
            $ui.Residents.SelectedIndex=0
            if(!$ui.Decision.Text.Contains('主动') -or $ui.RemoveResident.IsEnabled){throw 'Resident detail missing'}
            $ui.OnlyEligible.IsChecked=$true
            foreach($item in $ui.Residents.Items){
                if(!$item.Data.eligible -or $item.Data.room -eq 'Floor1_Small'){throw 'Manual room or blocked cat offered'}
            }
            if($ui.Residents.Items.Count){
                $ui.Residents.SelectedIndex=0
                $subject=$ui.Residents.SelectedItem.Data
                $request=New-ResidentRequest $disposition.report $subject $false
                Write-StudioData "$session/offline-preview.json" $request
                if($request.execute -or $request.actions.Count -ne 1){throw 'Not a single preview'}
                $receipt=@{request_id='other';success=$true;preview_only=$true;game_writes=$false;actions=$request.actions}
                if(Test-ResidentResult $request $receipt){throw 'Stale receipt'}
                $receipt.request_id=$request.request_id
                if(!(Test-ResidentResult $request $receipt)){throw 'Preview receipt'}
                $disposition.approved=$subject.native_id64
                $ui.Residents.SelectedIndex=-1
                if($disposition.approved -or $ui.RemoveResident.IsEnabled){throw 'Selection did not invalidate approval'}
                $rejected=$false
                try{Assert-ResidentLive $disposition.report}catch{$rejected=$true}
                if(!$rejected){throw 'SelfTest allowed live input'}
                $exec=New-ResidentRequest $disposition.report $subject $true
                $receipt=@{request_id=$exec.request_id;success=$true;preview_only=$false;game_writes=$true;actions=$exec.actions
                    results=@(@{action=$exec.actions[0];verified=$true});persistence=@{status='native_guarded_request_returned'}}
                if(!(Test-ResidentResult $exec $receipt)){throw 'Synthetic readback'}
                $receipt.persistence.status='unknown'
                $rejected=$false
                try{Test-ResidentResult $exec $receipt}catch{$rejected=$true}
                if(!$rejected){throw 'Unverified save accepted'}
                $receipt.actions=@(@{kind='DiscardLiveCat';subject_id='wrong'})
                $receipt.persistence.status='native_guarded_request_returned'
                $rejected=$false
                try{Test-ResidentResult $exec $receipt}catch{$rejected=$true}
                if(!$rejected){throw 'Wrong resident accepted'}
                Export-StudioSettings $false
                if((Get-FileHash "$($state.out)/settings.json").Hash -cne $disposition.hash){throw 'Unchanged settings refused'}
                $ui.Tabs.SelectedItem=$ui.DispositionTab
                $ui.Residents.SelectedIndex=0
                $window.UpdateLayout()
                $view=[Windows.Media.Imaging.RenderTargetBitmap]::new([int]$content.ActualWidth,[int]$content.ActualHeight,96,96,[Windows.Media.PixelFormats]::Pbgra32)
                $view.Render($content)
                $png=[Windows.Media.Imaging.PngBitmapEncoder]::new()
                $png.Frames.Add([Windows.Media.Imaging.BitmapFrame]::Create($view))
                $stream=[IO.File]::Create("$session/resident.png")
                try{$png.Save($stream)}finally{$stream.Dispose()}
            }
            $ui.DiscardOther.IsChecked=$originalDiscard
            $ui.OnlyEligible.IsChecked=$false
        }
        if($kind -eq 'Expedition'){
            & "$PSScriptRoot/Expedition-Picker.ps1" -Snapshot $frozen -Report "$($state.poolDir)/result.json" -SelfTest
            if($state.excludedRows.Count+$ui.Travelers.Items.Count -ne $model.cats.Count){throw 'Missing expedition reasons'}
            if($state.excludedRows.Count){
                $ui.Excluded.IsExpanded=$true
                $ui.ExcludedSearch.Text=($state.excludedRows[0] -split ' ')[0]
                if(!$ui.ExcludedList.Text.Contains($state.excludedRows[0]) -or $ui.Trips.IsExpanded){throw 'Exclusion search failed'}
                $ui.ExcludedSearch.Clear()
                $ui.Trips.IsExpanded=$true
                Assert-HouseLayout $window $ui.Save $ui.Result
            }
            if(!$ui.Result.Text.StartsWith("候选群 $($ui.Travelers.Items.Count) 只") -or
                !$ui.Result.Text.Contains('受管房初筛') -or
                (Format-StudioSkills abilities @('UnknownFixtureSkill')) -cne 'UnknownFixtureSkill' -or
                (Format-StudioSkills passives @()) -cne '无'){throw 'Candidate count or fallback label mismatch'}
            foreach($choice in $ui.Travelers.Items){
                if(!$ui.Result.Text.Contains($choice.Label) -or $choice.Label -match '    (Floor[12]_(Large|Small)|Attic)    '){
                    throw 'Traveler and report labels disagree or room not translated'
                }
            }
        }
        if($kind -eq 'Expedition' -and $ui.Travelers.Items.Count){
            $ui.Travelers.SelectedIndex=0
            Add-StudioTrip
            $ui.Travelers.SelectedIndex=0
            $rejected=$false
            try{Add-StudioTrip}catch{$rejected=$_.Exception.Message.Contains('重叠')}
            if(!$rejected){throw 'Overlapping trips accepted'}
        }
        if($kind -eq 'Population' -and $state.trips.Count -and !$ui.Result.Text.Contains('出征减去留家')){
            throw 'Travel control missing'
        }
        if($kind -eq 'Population'){
            if(!$ui.Result.Text.Contains('期末纯化存活差值')){throw 'Purity comparison missing'}
            if(!$ui.Result.Text.Contains('首条模拟路径的阶段变化')){throw 'Missing population stages'}
            Write-Output (($ui.Result.Text -split "`n").Where({$_ -match '累计命中|期末纯化存活差值'}))
            $ui.Purity.IsChecked=$false
            if(!$ui.Result.Text.Contains('接收减去不接收') -and !$ui.Result.Text.Contains('没有符合接收规则')){
                throw 'Visitor control missing'
            }
            Write-Output (($ui.Result.Text -split "`n").Where({$_ -match '首日模拟接收|接收减去不接收|没有符合接收规则'}))
            $ui.VisitorLimit.Text='0'
        }
        if($kind -eq 'Register'){
            $tracking=Read-StudioData "$($state.out)/task-tracking.json"
            if($tracking.tasks.tasks.Count -ne 1 -or $tracking.tasks.tasks[0].id -cne $ui.Routes.SelectedItem.Route.id){
                throw 'Unselected route registered'
            }
        }
        if($kind -eq 'Furniture' -and (!$ui.Result.Text.Contains('新方案最低要求') -or !$ui.Result.Text.Contains('途中最低食物容量'))){
            throw 'Missing furniture decision summary'
        }
        if(!$ui.Result.Text){throw "Empty $kind preview"}
        Write-Output ($ui.Result.Text -split "`n")[0]
    }
    $window.Close()
    Write-Output "Studio smoke test passed $file"
    return
}
[void]$window.ShowDialog()
