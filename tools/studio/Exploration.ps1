# Local preview records are separate from live observations and collections.
function Format-ExplorationReport($r) {
    $why=@{care='优先照护';safeguard='转移保种';rotate='退出探索';vacate='先腾出安全位置';explore='进入探索';breed_backup='安排备份血线'
        no_safe_vacancy='没有安全空位';locked_or_pending='锁定或有待处理操作';move_budget='移动额度不足'
        needs_care='伤猫或幼猫';manual_lock_or_task='手动、锁定或任务';unknown='状态未知';asymmetric='左右部位不同'
        discovery_hold='发现暂留';no_open_part='无可用部位';food_or_population='粮食或人口限制';disorder='有病症'
        withdrawals_pending='先处理撤出';unsafe_exploration='房间有风险';valuable_or_last='关键性状'
        collection_or_retention='收藏或留用';no_exit_reserve='没有撤出预留';fight_not_approved='未批准打架'
        not_living_resident='非在舍活猫';no_suitable_room_or_slot='缺合适房间或部位';trip_or_npc='出征或捐赠暂留'
        target_closed='目标部位不可用';library_unreviewed='保护库未核对';observation_unavailable='观察不完整';time_limit='到达停留上限'
        evacuate='待转出';caregiver='待照护';maintain='继续保种';review_release='已有替代，可复核';missing='缺席';lost='死亡';away='外出'}
    "变异探索 · 第 $($r.day) 日    新发现 $($r.recent.Count)    暂留 $($r.protected.Count)    建议移动 $($r.moves.Count)    受阻 $($r.blocked.Count)"
    '仅为建议。请按顺序核对原房、位置和身份。下一次完整观察才确认安置。'
    foreach($e in $r.recent){"发现 #$($e.id)    $($e.held_parts -join '、')    变化部位 $($e.sides.Keys -join '、')    $($e.cause)"}
    foreach($m in $r.moves){"$($why[$m.reason])    #$($m.id) $($r.rows[$m.id].name)    $($roomNames[$m.from] ?? $m.from) → $($roomNames[$m.to] ?? $m.to)"}
    foreach($e in $r.blocked.GetEnumerator()){"待处理 #$($e.Key)    $($why[$e.Value] ?? $e.Value)"}
    foreach($e in $r.lineages.GetEnumerator()){
        "保种 #$($e.Key)    $($why[$e.Value.status] ?? $e.Value.status)"
        foreach($t in $e.Value.traits.GetEnumerator()){
            $mate=if($t.Value.mate){"可配 #$($t.Value.mate)"}else{'缺低亲缘配偶'}
            "    $($t.Key)    其他供体 $($t.Value.other_donors.Count)    稳定携带 $($t.Value.stable.Count)    $mate"
        }
    }
    '逐猫核对 · 数值只用于比较机会，具体变异的掉率未知。'
    foreach($e in $r.rows.GetEnumerator()){
        $v=$e.Value
        $slots=@($v.open | ForEach-Object {$categories[$_]}) -join '、'
        $info=@($v.reasons | ForEach-Object {$why[$_] ?? $_})
        $info+=@($v.options | ForEach-Object {"$($roomNames[$_.room] ?? $_.room) 净分 $([math]::Round($_.net,3))"})
        "#$($e.Key) $($v.name)    可尝试 $($slots ? $slots : '无')    未知 $($v.unknown.Count)    停留 $($v.nights) 夜    $($info -join '、')"
    }
}
function Request-ExplorationReview($op){
    $entry=$ui.EvoHolds.SelectedItem
    if(!$entry -or $state.job){throw '请先预览并选择一只暂留猫。'}
    if($op -eq 'release' -and [Windows.MessageBox]::Show($window,"仅解除 #$($entry.Id) 的工作区探索暂留？原有保护保持不变。",'确认复核','YesNo','Warning') -ne 'Yes'){return}
    $state.evoReview=@{id=$entry.Id;native_id64=$entry.Hold.native;op=$op;confirm=$true;revision=$state.evoRecord.revision;day=$model.day}
    try{Start-StudioPreview Evolution}finally{$state.evoReview=$null}
}
$ui.EvoPreview.Add_Click({try{Start-StudioPreview Evolution}catch{Set-StudioStatus "$_" $true}})
$ui.EvoRetain.Add_Click({try{Request-ExplorationReview retain}catch{Set-StudioStatus "$_" $true}})
$ui.EvoRelease.Add_Click({try{Request-ExplorationReview release}catch{Set-StudioStatus "$_" $true}})
$ui.EvoTarget.Add_Click({try{
    $entry=$ui.EvoHolds.SelectedItem
    if(!$entry.Hold.parts.Count){throw '请选择具有已确认变异的记录。'}
    foreach($part in $entry.Hold.parts){
        $slot=$part.Split(':')[0]
        $cfg.policy.valuable_parts[$slot]=@(@($cfg.policy.valuable_parts[$slot])+$part | Where-Object {$_} | Sort-Object -Unique)
    }
    Update-StudioTraits
    Set-StudioStatus '已加入保护库草稿。请核对并保存配置。'
}catch{Set-StudioStatus "$_" $true}})
