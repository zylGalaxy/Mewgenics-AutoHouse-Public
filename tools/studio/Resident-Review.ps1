# The Studio snapshot and review stay immutable. Only the two explicit buttons
# can submit a preview and a single confirmed request respectively.
$collectionSummary=(Read-StudioData $frozen).collection
if($collectionSummary.unread_count){$ui.Collection.Content="★ 收藏 · $($collectionSummary.unread_count) 未读"}
$ui.Picker.Add_Click({
    try {
        $livePool=$false
        if(!$SelfTest -and ((Read-StudioData $frozen).expedition_box -or (Test-Path -LiteralPath (Join-Path (Split-Path $Snapshot) 'expedition-pool-status.json')))){
            $source=(Read-StudioData $frozen).source
            $proc=Get-Process -Id $source.process_id -ErrorAction SilentlyContinue
            $livePool=$proc -and $proc.Name -ieq 'Mewgenics' -and
                "$($proc.Id):$($proc.StartTime.ToFileTimeUtc())" -ceq $source.session_id -and
                $Snapshot -ieq (Join-Path (Split-Path $proc.Path) 'mod_logs/autohouse/live-house.json')
        }
        if($livePool){& "$PSScriptRoot/Expedition-Picker.ps1" -Snapshot $Snapshot -Live}
        elseif($state.poolDir){& "$PSScriptRoot/Expedition-Picker.ps1" -Snapshot $frozen -Report "$($state.poolDir)/result.json"}
        else{Start-StudioPreview Expedition;Set-StudioStatus '正在计算候选群。完成后请再打开「选猫与归来」。'}
    } catch {Set-StudioStatus "$_" $true}
})
$ui.Collection.Add_Click({
    try {
        $liveBook=$false
        if(!$SelfTest -and $collectionSummary.ready){
            $source=(Read-StudioData $frozen).source
            $gameProcess=Get-Process -Id $source.process_id -ErrorAction SilentlyContinue
            $liveBook=$gameProcess -and $gameProcess.Name -ieq 'Mewgenics' -and
                "$($gameProcess.Id):$($gameProcess.StartTime.ToFileTimeUtc())" -ceq $source.session_id -and
                $Snapshot -ieq (Join-Path (Split-Path $gameProcess.Path) 'mod_logs/autohouse/live-house.json')
        }
        $bookPath=if($liveBook){$Snapshot}else{$frozen}
        & "$PSScriptRoot/Collection.ps1" -Snapshot $bookPath -Live:$liveBook
        if($liveBook){Set-StudioStatus '主窗口仍显示打开时的快照。请重新打开以刷新处置和分房预览。'}
    } catch {Set-StudioStatus "$_" $true}
})
$disposition=@{rows=@();pending=$null;approved=$null;done=$false}
$receiptTimer=[Windows.Threading.DispatcherTimer]::new()
$receiptTimer.Interval=[TimeSpan]::FromMilliseconds(300)
$reviewMode=if($LiveDisposition){'已请求实机复核。只对开启活猫处置的当前游戏有效。'}else{'本地只读评估。待复核仅表示策略允许，未请求游戏操作。'}
$ui.DecisionStatus.Text=$reviewMode
function Clear-ResidentReview {
    $disposition.rows=@()
    $disposition.approved=$null
    $ui.Residents.ItemsSource=$null
    $ui.Decision.Text=''
    $ui.DecisionCount.Text=''
    $ui.CheckResident.IsEnabled=$false
    $ui.RemoveResident.IsEnabled=$false
    $ui.DecisionStatus.Text=$reviewMode
}
function Update-ResidentList {
    $q=$ui.FindResident.Text.Trim()
    $ui.Residents.ItemsSource=@(foreach($item in $disposition.rows){
        if($ui.OnlyEligible.IsChecked -and !$item.Data.eligible){continue}
        if($item.Search.Contains($q,[StringComparison]::OrdinalIgnoreCase)){$item}
    })
    $ui.DecisionCount.Text="显示 $($ui.Residents.Items.Count) / $($disposition.rows.Count) 只    待复核 $($disposition.count) 只"
}
function Show-ResidentDecisions($report) {
    if($report.preview_only -ne $true -or $report.actions -or $report.save_id -cne $model.save_id -or
       $report.day -ne $model.day -or $report.state_version -ne $model.state_version){throw '复核报告与本次输入不符。'}
    $descriptions=@{
        breeding_temporarily_unavailable='长期育种 · 暂不可繁殖，继续保留'
        defense='保卫战留用';post_defense='战后待决定';long_term_review='长期育种 · 可替代，待人工复核';retention_identity_conflict='留用身份待核对'
        collection='永久收藏';collection_identity_conflict='收藏身份待核对';collection_unavailable='收藏台账不可用'
        manual_room='手动房或非受管位置';manual_protection='手动锁、安全名单或任务保护';active_task='进行中的任务'
        runtime_actual_task='实机任务参与者';runtime_task_protection_unavailable='实机任务未就绪'
        native_low_kinship_donor='低亲缘供体或亲缘资料不足';asset_library_not_initialized='保护库未初始化'
        advanced_discard_policy_disabled='高级处置偏好不允许';auxiliary_or_adventure_location='屋外、已入箱或待送达'
        target_skill_donor='目标技能供体';profile_skill_donor='方案技能供体';valuable_part='重要部位';unknown_selection_input='筛选资料不全'
        unknown_skill_assets='技能资料不全';retired='已退休';kitten='幼猫';injured='受伤，暂缓处置';unique_profile_trait='唯一性状供体'
        profile_stock_floor='保种或年轻替代不足';stable_profile_stock_floor='稳定携带者不足'
        disjoint_pair_stock_floor='独立配对不足';last_profile_trait_donor='最后的性状供体'
    }
    $disposition.report=$report
    $disposition.hash=(Get-FileHash (Join-Path (Split-Path $state.job.target) 'settings.json')).Hash
    $disposition.count=0
    $disposition.rows=@(foreach($c in $report.decisions){
        $room=$roomNames[$c.room] ?? $c.room
        $age=if($null -eq $c.age){'未知'}else{"$($c.age) 天"}
        if($c.eligible){
            $disposition.count++
            $label='待复核'
            $reason=if($c.special){'简化模式下的特殊类型，当前策略允许处置。'}else{'已允许处置普通冗余猫，当前未命中保护项。'}
        }else{
            $label='保留'
            $reason=$descriptions[($c.reason -split ':')[0]] ?? '资产保护'
            $reason+="  ($($c.reason))"
        }
        $header="$label    $($c.cat_id)    $($c.name)    $room"
        [pscustomobject]@{Label=$header;Data=$c;Search="$header $reason";Detail=@(
            $header,"年龄    $age","主动    $(Format-StudioSkills abilities $c.skills)",
            "被动    $(Format-StudioSkills passives $c.passives)",$reason,
            "第 $($report.day) 日    观察 #$($report.state_version)    $($report.save_id)"
        ) -join [Environment]::NewLine}
    })
    Update-ResidentList
    if(!$model.tracking.in_scope){$ui.DecisionStatus.Text+='    未启用实机任务跟踪，请核对任务保护名单。'}
}
function Assert-ResidentLive($report){
    if((!$LiveDisposition -and !$PreviewResidentId) -or $SelfTest -or $disposition.done){throw '未连接实机复核，或本次观察已使用。'}
    $logs=Split-Path $Snapshot
    $game=Split-Path (Split-Path $logs)
    $source=Read-StudioData "$logs/startup.json"
    $cap=$source.capabilities
    $disposition.previewOnly=$cap.disposition_preview_only -eq $true -and $cap.live_disposition -eq $false -and $cap.manual_management -eq $false
    if($PreviewResidentId -and !$disposition.previewOnly){throw '自动化只接受专用只读部署。'}
    if($source.session_id -cne $report.session_id -or
        (!$disposition.previewOnly -and ($cap.live_disposition -ne $true -or $cap.manual_management -ne $true)) -or $cap.daily_live_disposition -or
        ($source.management_save_id -and $source.management_save_id -cne $report.save_id)){
        throw '需要匹配当前会话的手动活猫处置部署，不能与每日自动丢弃并用。'
    }
    $process=Get-Process -Id ([int]($report.session_id.Split(':')[0])) -ErrorAction Stop
    if("$($process.Id):$($process.StartTime.ToFileTimeUtc())" -cne $report.session_id -or
       $process.Path -ine (Join-Path $game 'Mewgenics.exe') -or
       $Snapshot -ine (Join-Path $game 'mod_logs/autohouse/live-house.json')){
        throw '必须直接打开当前游戏的 live-house.json。'
    }
    $beat=Get-Item -LiteralPath "$logs/live-house-heartbeat.json"
    $hb=Read-StudioData $beat.FullName
    if([Math]::Abs(([DateTime]::UtcNow-$beat.LastWriteTimeUtc).TotalSeconds) -gt 10 -or
        !$hb.house_ready -or $hb.session_id -cne $report.session_id -or $hb.state_version -ne $report.state_version -or
        (Get-FileHash -LiteralPath $Snapshot).Hash -cne (Get-FileHash -LiteralPath $frozen).Hash){
        throw '猫舍状态已变化或游戏未响应，请重新打开实时快照。'
    }
    foreach($path in 'management-request.json','management-processing.json'){
        if(Test-Path -LiteralPath "$logs/$path"){throw '有管理请求尚未完成，请先核对回执。'}
    }
}
function New-ResidentRequest($report,$cat,[bool]$execute){
    if($cat.eligible -isnot [bool] -or !$cat.eligible -or !$cat.native_id64 -or !$cat.cat_id -or
       $cat.room -cnotin $report.managed_rooms -or $cat.room -ceq 'Floor1_Small'){throw '未选中可复核的受管猫。'}
    @{
        schema_version=1;request_id=[guid]::NewGuid().ToString('N');execute=$execute
        session_id=$report.session_id;save_id=$report.save_id;day=$report.day;state_version=$report.state_version
        actions=@(@{kind='DiscardLiveCat';subject_id=$cat.cat_id;native_id64=$cat.native_id64;source_room=$cat.room})
        selection_context=@{schema_version=1;policy=$report.policy;managed_rooms=$report.managed_rooms
            tasks=@{schema_version=1;save_id=$report.save_id;tasks=@()}}
    }
}
function Submit-ResidentRequest([bool]$execute){
    $item=$ui.Residents.SelectedItem
    if($disposition.pending -or $state.job -or !$item){throw '请等待已有操作完成并选择一只猫。'}
    $report=$disposition.report
    $request=New-ResidentRequest $report $item.Data $execute
    if($execute){
        if(!$LiveDisposition -or $disposition.previewOnly){throw '只读预览不能执行。'}
        if($disposition.approved -cne $item.Data.native_id64){throw '请先请求这只猫的游戏预览。'}
        $disposition.approved=$null
        $ui.RemoveResident.IsEnabled=$false
        $prompt="确认永久丢弃这只活猫？游戏将请求保存。"+[Environment]::NewLine+$item.Detail
        if([Windows.MessageBox]::Show($window,$prompt,'不可撤销的单猫处置','YesNo','Warning','No') -ne 'Yes'){return}
    }
    Export-StudioSettings $false
    if((Get-FileHash "$($state.out)/settings.json").Hash -cne $disposition.hash){throw '设置已更改，请重新评估。'}
    Assert-ResidentLive $report
    if($execute -and $disposition.previewOnly){throw '只读预览不能执行。'}
    $logs=Split-Path $Snapshot
    $temp=Join-Path $logs "studio-$($request.request_id).tmp"
    Write-StudioData "$($state.out)/request.json" $request
    [IO.File]::Copy("$($state.out)/request.json",$temp)
    [IO.File]::Move($temp,(Join-Path $logs 'management-request.json'))
    $disposition.pending=@{request=$request;out=$state.out;start=[Environment]::TickCount64}
    $disposition.checked=$false
    $disposition.approved=$null
    $disposition.done=$execute
    $ui.RemoveResident.IsEnabled=$ui.CheckResident.IsEnabled=$false
    $ui.DecisionStatus.Text="等待回执 $($request.request_id)。关闭窗口无法取消已提交操作。"
    $receiptTimer.Start()
}
function Test-ResidentResult($req,$result){
    if($result.request_id -cne $req.request_id){return $false}
    $a=$req.actions[0]
    if($result.success -isnot [bool] -or !$result.success -or $result.actions.Count -ne 1 -or
        $result.preview_only -isnot [bool] -or $result.preview_only -eq $req.execute -or
        $result.game_writes -isnot [bool] -or $result.game_writes -ne $req.execute){throw "请求被拒绝或结果异常。$($result.error)"}
    foreach($key in 'kind','subject_id','native_id64','source_room'){
        if($result.actions[0][$key] -cne $a[$key]){throw '回执目标不匹配。'}
    }
    if($req.execute -and ($result.results.Count -ne 1 -or $result.results[0].verified -isnot [bool] -or !$result.results[0].verified -or
        $result.results[0].action.subject_id -cne $a.subject_id -or $result.persistence.status -cne 'native_guarded_request_returned')){
        throw '未确认原生读回和保存请求，请先检查游戏，禁止重发。'
    }
    return $true
}
function Read-ResidentReceipt {
    $pending=$disposition.pending
    if(!$pending){return}
    $request=$pending.request
    $path=Join-Path (Split-Path $Snapshot) 'management-result.json'
    if([Environment]::TickCount64-$pending.start -gt 60000){
        $ui.DecisionStatus.Text="等待超时，仍在核对 $($request.request_id)，请勿重发。"
    }
    if(!(Test-Path -LiteralPath $path)){return}
    try{$result=Read-StudioData $path}catch{return}
    if($result.request_id -cne $request.request_id){return}
    $receiptTimer.Stop()
    $disposition.pending=$null
    Write-StudioData "$($pending.out)/receipt.json" $result
    if(!(Test-ResidentResult $request $result)){return}
    if($request.execute){
        $ui.DecisionStatus.Text='游戏已核对移除并返回保存请求。尚未独立读盘。请重新打开最新猫舍快照。'
        return
    }
    if($ui.Residents.SelectedItem.Data.native_id64 -cne $request.actions[0].native_id64){
        $ui.DecisionStatus.Text='选择已变化，原预览失效。'
        return
    }
    $disposition.checked=$true
    if($disposition.previewOnly){
        $ui.DecisionStatus.Text='游戏预览已通过。当前为只读部署，无法执行。'
        $ui.CheckResident.IsEnabled=[bool]$LiveDisposition
        return
    }
    $disposition.approved=$request.actions[0].native_id64
    $ui.RemoveResident.IsEnabled=$ui.CheckResident.IsEnabled=[bool]($LiveDisposition -and !$SelfTest)
    $ui.DecisionStatus.Text='游戏预览通过，仍未执行。请核对当前选择，丢弃后无法撤销。'
}
$ui.Assess.Add_Click({try{Start-StudioPreview Disposition}catch{Set-StudioStatus "$_" $true}})
$ui.OnlyEligible.Add_Checked({Update-ResidentList})
$ui.OnlyEligible.Add_Unchecked({Update-ResidentList})
$ui.FindResident.Add_TextChanged({Update-ResidentList})
$ui.Residents.Add_SelectionChanged({
    $item=$ui.Residents.SelectedItem
    $ui.Decision.Text=$item.Detail
    $disposition.approved=$null
    $ui.CheckResident.IsEnabled=[bool]($LiveDisposition -and $item.Data.eligible -and !$disposition.pending -and !$disposition.done)
    $ui.RemoveResident.IsEnabled=$false
})
$ui.CheckResident.Add_Click({try{Submit-ResidentRequest $false}catch{$ui.DecisionStatus.Text="$_"}})
$ui.RemoveResident.Add_Click({try{Submit-ResidentRequest $true}catch{$ui.DecisionStatus.Text="$_"}})
$receiptTimer.Add_Tick({try{Read-ResidentReceipt}catch{$ui.DecisionStatus.Text="$_"}})
