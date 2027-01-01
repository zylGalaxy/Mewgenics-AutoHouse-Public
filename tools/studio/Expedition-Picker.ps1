#requires -Version 7.5
param([Parameter(Mandatory)][string]$Snapshot,[string]$Report,[switch]$Live,[switch]$SelfTest)
$ErrorActionPreference='Stop'
. "$PSScriptRoot/../Initialize-Utf8.ps1"
if($SelfTest -and $Live){throw '离线自测禁止连接实机'}
Add-Type -AssemblyName PresentationFramework
. "$PSScriptRoot/HouseWindow.ps1"
. "$PSScriptRoot/Injury-Changes.ps1"
$Snapshot=(Resolve-Path -LiteralPath $Snapshot).Path
$logs=Split-Path $Snapshot
$picker=New-HouseWindow (@"
<Window xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation" Title="AutoHouse · 出征选择与归来核对" Width="1170" Height="710" MinWidth="940" MinHeight="550" WindowStartupLocation="CenterScreen" FontFamily="Microsoft YaHei UI" FontSize="14" Background="#D2CCC0" Foreground="#211D1C">
 <Window.Resources><ResourceDictionary Source="HouseTheme.xaml"/></Window.Resources>
 <DockPanel Background="{StaticResource Paper}">
  <Border Background="{StaticResource Wood}" Padding="16" DockPanel.Dock="Top"><StackPanel>
   <TextBlock Name="Summary" TextWrapping="Wrap" FontSize="17" Foreground="White"/><TextBlock Name="Boxed" Foreground="{StaticResource Gold}" TextWrapping="Wrap" Margin="0,6,0,0"/>
  </StackPanel></Border>
  <WrapPanel DockPanel.Dock="Top" Margin="10,5">
   <TextBlock VerticalAlignment="Center" Text="筛选  "/><ComboBox Name="Field" Width="104" VerticalAlignment="Center" Padding="5"/>
   <TextBox Name="Search" Width="200" VerticalAlignment="Center" Padding="6" ToolTip="按所选字段查找。年龄可输入 2-10。"/>
   <CheckBox Name="Excluded" Content="含未入选"/><CheckBox Name="Tracked" Content="只看入盒记录"/><CheckBox Name="CheckedOnly" Content="只看已选"/>
   <Button Name="Refresh" Content="刷新"/><Button Name="Clear" Content="清空勾选"/>
  </WrapPanel>
  <StackPanel DockPanel.Dock="Bottom" Margin="10,0">
   <TextBox Name="Impact" IsReadOnly="True" Background="#EDEADE" BorderThickness="0" TextWrapping="Wrap" Padding="10" MaxHeight="88" VerticalScrollBarVisibility="Auto"/>
   <WrapPanel>
    <Button Name="Gather" Content="集合已选" Background="{StaticResource Gold}"/>
    <Button IsEnabled="False" Content="一键入盒" ToolTipService.ShowOnDisabled="True" ToolTip="已检查原生调用路径，尚未通过实机验收。请手动拖入。"/>
    <Button Name="Return" Content="取消并归还"/><Button Name="Book" Content="★ 收藏与留用"/>
    <TextBlock VerticalAlignment="Center" Text="手动拖入或取回。归还仅处理本批次未入盒的屋外猫。"/>
   </WrapPanel>
   <TextBlock Name="Message" Foreground="#805115" TextWrapping="Wrap" MinHeight="24"/>
  </StackPanel>
  <Grid Margin="10,0"><Grid.ColumnDefinitions><ColumnDefinition Width="3*"/><ColumnDefinition Width="2*"/></Grid.ColumnDefinitions>
   <DataGrid Name="Table" AutoGenerateColumns="False" CanUserAddRows="False" IsReadOnly="True" SelectionMode="Single" HeadersVisibility="Column" Background="{StaticResource Paper}" RowHeight="32" GridLinesVisibility="Horizontal" HorizontalGridLinesBrush="#C6BEB1">
    <DataGrid.Columns>
     <DataGridTemplateColumn Header="选" Width="44"><DataGridTemplateColumn.CellTemplate><DataTemplate><CheckBox IsEnabled="{Binding Eligible}" IsChecked="{Binding Picked,Mode=OneWay}" HorizontalAlignment="Center"/></DataTemplate></DataGridTemplateColumn.CellTemplate></DataGridTemplateColumn>
     <DataGridTextColumn Header="ID" Binding="{Binding Id}" Width="62"/><DataGridTextColumn Header="名字" Binding="{Binding Label}" Width="1.2*"/>
     <DataGridTextColumn Header="年龄" Binding="{Binding Age}" Width="52"/><DataGridTextColumn Header="位置" Binding="{Binding Room}" Width="*"/>
     <DataGridTextColumn Header="基础七维" Binding="{Binding Stats}" Width="116"/><DataGridTextColumn Header="状态与保护" Binding="{Binding Guard}" Width="1.3*"/>
    </DataGrid.Columns>
   </DataGrid>
   <TextBox Grid.Column="1" Name="Details" Margin="12,0,0,0" IsReadOnly="True" Padding="12" TextWrapping="Wrap" VerticalScrollBarVisibility="Auto" Background="{StaticResource Paper}" BorderThickness="0"/>
  </Grid>
 </DockPanel>
</Window>
"@)
$w=@{}
foreach($key in 'Summary','Boxed','Field','Search','Excluded','Tracked','CheckedOnly','Refresh','Clear','Impact','Gather','Return','Book','Message','Table','Details'){$w[$key]=$picker.FindName($key)}
$fields=[ordered]@{'全部'='Text';'名字或 ID'='Identity';'年龄'='Age';'七维属性'='Stats';'主动'='active_skill_slots';'被动'='passive_slots';'变异'='physical_parts';'病症'='disorder_slots';'伤势'='Injury';'房间'='Room';'保护'='Guard'}
$w.Field.ItemsSource=@($fields.Keys)
$w.Field.SelectedIndex=0
$ctx=@{}
$phaseLabels=@{planning='计算中';preview='候选预览';staging='集合中';choosing='等待手动入盒';returning='归还中';returned='已归还';stopped='已停止';probe='只读探针';unavailable='等待新预览'}
function Format-PickerFlag($Value){
    if($Value -isnot [bool]){return '待核对'}
    if($Value){return '是'}
    return '否'
}
function Format-BoxObservation($s){
    $probe=$s.expedition_box
    $actual=@(foreach($c in $s.cats){if($c.in_adventure_box -and $c.room_id -ceq 'AdventureBox'){$c.id}})
    if(!$probe){return "盒内 $($actual.Count) 只 · 槽位未核实"}
    $ids=@($probe.slots | Where-Object {$null -ne $_})
    if(!$probe.consistent -or $probe.capacity -ne 4 -or $probe.slots.Count -ne 4 -or
       $probe.free -ne 4-$ids.Count -or $actual.Count -ne $ids.Count -or $probe.members.Count -ne $ids.Count -or
       @($actual.Where({$_ -notin $ids -or $_ -notin $probe.members})).Count){
        return '槽位与猫舍未核对一致，暂不显示容量'
    }
    $text=foreach($slot in $probe.slots){if($null -eq $slot){'空'}else{"#$slot"}}
    "只读槽位  $($text -join '  /  ')    空位 $($probe.free)    尚未开放自动入盒"
}
$groupLabels=@{active_skill_slots='主动';passive_slots='被动';disorder_slots='病症';physical_parts='部位';parts='变异';defects='出生缺陷';life='基本信息';injuries='伤势'}
function Read-PickerFile($file){Get-Content -LiteralPath $file -Raw -Encoding utf8 | ConvertFrom-Json -AsHashtable -Depth 100 -DateKind String}
function Get-PickerImpact($profiles,$chosen){
    foreach($profile in $profiles){
        foreach($trait in $profile.selection_sources.Keys){
            $ids=$profile.selection_sources[$trait]
            $loss=@($ids.Where({$chosen.ContainsKey([string]$_)})).Count
            if($loss){"$($profile.id)  $trait  供体 $($ids.Count) → $($ids.Count-$loss)"}
        }
    }
}
function Update-PickerCounts {
    $chosen=@{}
    foreach($row in $ctx.rows){if($row.Picked -and $row.Eligible){$chosen[$row.Id]=$row}}
    $ctx.chosen=$chosen
    $w.Summary.Text="$($ctx.heading)    候选 $($ctx.report.pool.Count)    已选 $($chosen.Count)    显示 $($w.Table.Items.Count)"
    $impact=@(Get-PickerImpact $ctx.report.profiles $chosen)
    if($chosen.Values.Favorite -contains $true){$impact+='★ 已选收藏猫，出征可能死亡。'}
    if(!$ctx.report.profiles.Count){$impact+='未配置育种目标。'}
    elseif(@($ctx.report.profiles.Where({!$_.Contains('selection_sources')})).Count){$impact+='旧报告缺少供体信息，请重新预览。'}
    $w.Impact.Text=if($impact.Count){"育种提示    "+($impact -join '    ·    ')}else{'当前选择未减少已知目标供体。'}
    $w.Gather.IsEnabled=$ctx.enabled -and $ctx.status.phase -eq 'preview' -and $chosen.Count -gt 0 -and !$ctx.pending
    $w.Return.IsEnabled=$ctx.enabled -and $ctx.status.journal -and $ctx.status.phase -in 'staging','choosing','stopped' -and !$ctx.pending
}
function Select-PickerRows {
    $q=$w.Search.Text.Trim()
    $field=$fields[$w.Field.SelectedItem]
    $w.Table.ItemsSource=@(foreach($r in $ctx.rows){
        if($w.Tracked.IsChecked){if(!$r.Tracked){continue}}elseif(!$w.Excluded.IsChecked -and !$r.Eligible){continue}
        if($w.CheckedOnly.IsChecked -and !$r.Picked){continue}
        if($field -eq 'Age' -and $q -match '^(\d+)-(\d+)$'){
            if($null -ne $r.Age -and $r.Age -ge [int]$Matches[1] -and $r.Age -le [int]$Matches[2]){$r}
        }elseif(([string]$r.$field).Contains($q,[StringComparison]::OrdinalIgnoreCase)){$r}
    })
    Update-PickerCounts
}
function Test-PickerSession($s){
    if(!$Live -or $SelfTest -or $s.save_id -cne 'steamcampaign03.sav'){return $false}
    $proc=Get-Process -Id $s.source.process_id -ErrorAction Stop
    $beat=Get-Item -LiteralPath "$logs/live-house-heartbeat.json"
    $hb=Read-PickerFile $beat.FullName
    return ($proc.Name -ieq 'Mewgenics' -and "$($proc.Id):$($proc.StartTime.ToFileTimeUtc())" -ceq $s.source.session_id -and
        $Snapshot -ieq (Join-Path (Split-Path $proc.Path) 'mod_logs/autohouse/live-house.json') -and
        [math]::Abs(([datetime]::UtcNow-$beat.LastWriteTimeUtc).TotalSeconds) -lt 10 -and
        $hb.house_ready -and $hb.session_id -ceq $s.source.session_id -and $hb.state_version -eq $s.state_version)
}
function Format-PickerDelta($rows){
    foreach($d in $rows){
        $kind=@{added='新增';lost='失去';changed='变化'}[$d.kind]
        if($d.group -in 'injuries','disorder_slots','defects' -and $d.kind -eq 'lost'){$kind='恢复'}
        if($d.group -in 'injuries','disorder_slots' -and $d.kind -eq 'changed'){$kind=if($d.to -gt $d.from){'加重'}else{'减轻'}}
        if($d.group -eq 'passive_slots' -and $d.kind -eq 'changed' -and $d.to -gt $d.from){$kind='升级'}
        "$($groupLabels[$d.group]) $($d.key) $kind  $($d.from ?? '—') → $($d.to ?? '—')"
    }
}
function Read-PickerRows {
    $prior=$ctx.house
    $picks=$ctx.chosen
    $priorPreview=$ctx.status.preview_id
    $ctx.enabled=$false
    $w.Gather.IsEnabled=$w.Return.IsEnabled=$false
    $s=Read-PickerFile $Snapshot
    if(!$s.complete -or !$s.house_scene_ready -or $s.snapshot_kind -cne 'live_house'){throw '猫舍快照不完整'}
    $ctx.status=$null
    if($Live){
        if(!(Test-PickerSession $s)){throw '当前游戏会话未就绪。请在猫舍按 Ctrl+F6 后刷新。'}
        $status=if(!$s.expedition_box -and (Test-Path -LiteralPath "$logs/expedition-pool-status.json")){Read-PickerFile "$logs/expedition-pool-status.json"}
        if(!$status.preview_id -or !$status.preview -or $status.session_id -cne $s.source.session_id -or
           $status.day -ne $s.day -or $status.save_id -cne $s.save_id -or
           (!$status.journal -and $status.state_version -ne $s.state_version)){
            $phase=if($s.expedition_box){'probe'}else{'unavailable'}
            $status=@{phase=$phase;preview_only=$true;preview=@{save_id=$s.save_id;day=$s.day;session_id=$s.source.session_id
                game_build_id=$s.game_build_id;state_version=$s.state_version;pool=@();excluded=@{};profiles=@()}}
            $w.Excluded.IsChecked=$true
        }
        $ctx.status=$status
        $reportData=$status.preview
    }else{$reportData=Read-PickerFile $Report}
    if($reportData.save_id -cne $s.save_id -or $reportData.day -ne $s.day -or $reportData.session_id -cne $s.source.session_id -or
        $reportData.game_build_id -cne $s.game_build_id -or (!$ctx.status.journal -and $reportData.state_version -ne $s.state_version)){throw '候选预览与猫舍快照不一致，请重新预览。'}
    $preserve=$prior -and $prior.source.session_id -ceq $s.source.session_id -and $prior.save_id -ceq $s.save_id -and
        $prior.day -eq $s.day -and $prior.state_version -eq $s.state_version -and $priorPreview -eq $ctx.status.preview_id
    $ctx.report=$reportData
    $ctx.house=$s
    $pool=@{};$records=@{}
    foreach($c in $reportData.pool){$pool[$c.id]=$c}
    foreach($m in (@($s.expedition_selection.members)+@($s.expedition_selection.earlier))){if($m){$records[$m.id]=$m}}
    $hasFormatter=!!(Get-Command Format-StudioProtection -ErrorAction SilentlyContinue)
    $ctx.rows=@(foreach($c in $s.cats){
        $id=[string]$c.id
        $member=$records[$id]
        if($member -and $member.native_id64 -cne $c.native_id64){$member=$null}
        $eligible=$pool.ContainsKey($id) -and $pool[$id].native_id64 -ceq $c.native_id64 -and !$c.in_adventure_box -and !$ctx.status.journal
        $picked=$preserve -and $eligible -and $picks[$id] -and $picks[$id].Native -ceq $c.native_id64
        $star=$c.collection_guard -eq 'collection'
        $why=if($eligible){'可选'}elseif($reportData.excluded[$id] -and $hasFormatter){Format-StudioProtection $reportData.excluded[$id]}elseif($reportData.excluded[$id]){$reportData.excluded[$id] -join '、'}else{'暂不可选'}
        if($star){$why="★ 收藏 · $why"}
        if($c.retention){$why="留用 · $why"}
        $injury=if($member.health_unconfirmed){'伤势待核对'}elseif($c.injured){'受伤 '+(@(foreach($i in $c.injuries){"$($i.metadata.name.'zh-cn' ?? $i.native_index) × $($i.count)"}) -join '、')}elseif($c.injured -is [bool]){'无伤'}else{'未知'}
        if($member.injured -and $member.injuries.Count -and $member.status -in 'home','other_room'){
            $injury='受伤 '+(@(foreach($i in $member.injuries){"$($i.name) × $($i.count)"}) -join '、')
        }
        $r=[ordered]@{Id=$id;Native=$c.native_id64;Label=$c.name;Identity="$id $($c.name)";Age=$c.lifecycle.age_days;Stats=$c.base_stats -join ' '
            Room=($roomNames[$c.room_id ?? ''] ?? $c.room_id ?? '屋外');Guard=$why;Eligible=$eligible;Picked=[bool]$picked;Favorite=$star;Tracked=!!$member;Injury=$injury}
        $lines=@("$id   $($c.name)    $($r.Room)    $($r.Age) 日","$why","职业 $($c.lifecycle.class_id)   等级 $($c.lifecycle.level)   退休 $(Format-PickerFlag $c.retired)","力量 / 敏捷 / 体质 / 智力 / 速度 / 魅力 / 幸运","基础  $($r.Stats)","当前  $($c.effective_stats -join ' ')","$injury    可繁殖 $(Format-PickerFlag $c.breeding_eligible)","出生缺陷  $($c.birth_defects -join '、')","当前持有如下。未核实的遗传资格保持未知。")
        foreach($k in 'active_skill_slots','passive_slots','disorder_slots','physical_parts'){
            $entries=@(for($i=0;$i -lt $c[$k].Count;$i++){
                $raw=$c[$k][$i]
                $meta=if($c.catalog[$k]){$c.catalog[$k][$i]}
                $key=if($raw -is [string]){$raw}elseif($raw.slot){"$($raw.slot) #$($raw.part_id)"}else{$raw.id}
                if(!$key -or $key -ceq 'None'){continue}
                $tier=if($raw.tier){" Lv.$($raw.tier)"}
                "$key$tier  $($meta.name.'zh-cn')  $($meta.description.'zh-cn')"
            })
            $r[$k]=$entries -join [Environment]::NewLine
            if($entries){$lines+="【$($groupLabels[$k])】";$lines+=$entries}
        }
        $genetics=if($reportData.inheritance_inputs){$reportData.inheritance_inputs[$id]}
        $lines+='【遗传候选 · 不保证后代获得】'
        foreach($k in 'active','passive'){
            $type=if($k -eq 'active'){'主动'}else{'被动'}
            $value=if(!$genetics -or !$genetics.Contains($k)){'未知'}elseif(!$genetics[$k].Count){'无'}else{$genetics[$k] -join '、'}
            $lines+="$type  $value"
        }
        $targets=@(foreach($p in $reportData.profiles){foreach($key in $p.selection_sources.Keys){if($id -in $p.selection_sources[$key]){"$($p.id)  $key  在舍供体 $($p.selection_sources[$key].Count)"}}})
        if($targets){$lines+='【育种目标】';$lines+=$targets}
        if($id -in $s.runtime_task_tracking.protected_ids){$lines+='参与当前回交任务，受保护'}
        if($member){
            $lines+="【第 $($member.selected_day ?? $s.expedition_selection.day) 日入盒 · $($member.status)】"
            $lines+=@(Format-RecentInjuryChange $member)
            if($member.Contains('entry_changes')){
                $lines+="首次确认回房于第 $($member.first_housed.day) 日"
                if(!$member.entry_changes.Count -and !$member.since_first_housed.Count){$lines+='可比较字段未观察到变化。'}
                $lines+='集合前 → 首次回房（不推断冒险收益）';$lines+=@(Format-PickerDelta $member.entry_changes)
                $lines+='首次回房 → 当前';$lines+=@(Format-PickerDelta $member.since_first_housed)
            }
        }
        $r.Text=($lines -join [Environment]::NewLine).Replace([string][char]0x200B,'')
        [pscustomobject]$r
    })
    $mode=if($Live){"实时 · $($phaseLabels[$ctx.status.phase] ?? $ctx.status.phase)"}else{'只读回放'}
    $ctx.heading="$($s.save_id)    第 $($s.day) 日    $mode    刷新 $(Get-Date -Format HH:mm:ss)"
    $w.Boxed.Text="实际盒内    "+(@(foreach($c in $s.cats){if($c.in_adventure_box -and $c.room_id -ceq 'AdventureBox'){"$($c.name) ($($c.id))"}}) -join '、')
    $w.Boxed.Text+="    $(Format-BoxObservation $s)"
    if($s.expedition_recovery){
        $manual=foreach($item in $s.expedition_recovery){"$($item.id) → $($roomNames[$item.origin] ?? $item.origin)"}
        $w.Boxed.Text+="    上次集合中断，请手动核对  $($manual -join '、')"
    }
    if($Live -and $ctx.status.journal){
        $w.Boxed.Text+="    本批次屋外 $($ctx.status.observed.outside -join '、')    待核对 $($ctx.status.observed.blocked -join '、')"
    }
    $w.Message.Text=if($Live){"按 Ctrl+F6 生成游戏预览，提交后切回游戏。$($ctx.status.error)"}else{'只读回放。勾选只更新供体提示，不触发游戏动作。'}
    if($ctx.status.phase -eq 'probe'){$w.Message.Text='只读核对。请在每次手动入盒或取回后刷新，核对新位置。'}
    if($ctx.status.pending){$w.Message.Text="等待核对猫 $($ctx.status.pending) 的位置，请勿重发。"}
    if($picks.Count -and !$preserve){$w.Message.Text+='  预览或快照已变化，旧勾选已清空。'}
    $ctx.enabled=$Live -and $ctx.status.preview_only -eq $false
    Select-PickerRows
}
function Send-PickerRequest($op){
    try{
        if(!$ctx.enabled -or $ctx.pending -or !(Test-PickerSession $ctx.house)){throw '请重新刷新当前会话。'}
        if($op -eq 'stage' -and !$w.Gather.IsEnabled){throw '请选择当前候选。'}
        if($op -eq 'return' -and !$w.Return.IsEnabled){throw '没有可归还的批次。'}
        if($op -eq 'stage' -and $ctx.chosen.Values.Favorite -contains $true){
            if([Windows.MessageBox]::Show($picker,'所选收藏猫出征可能死亡，确认集合吗？','收藏猫风险','YesNo','Warning','No') -ne 'Yes'){return}
        }
        $req=@{request_id=[guid]::NewGuid().ToString();op=$op;expires=([Environment]::TickCount64+25000)}
        foreach($field in 'save_id','session_id','day','state_version','preview_id'){$req[$field]=$ctx.status[$field]}
        if($op -eq 'stage'){$req.selected=@(foreach($r in $ctx.chosen.Values){@{id=$r.Id;native_id64=$r.Native}})}
        $temp="$logs/$($req.request_id).tmp"
        try{
            [IO.File]::WriteAllText($temp,($req|ConvertTo-Json -Depth 6))
            [IO.File]::Move($temp,"$logs/expedition-request.json")
        }finally{[IO.File]::Delete($temp)}
        $ctx.pending=$req
        Update-PickerCounts
        $w.Message.Text='请在 25 秒内切回游戏并松开鼠标。请求尚未执行。'
        $watch.Start()
    }catch{$w.Message.Text="$_"}
}
$watch=[Windows.Threading.DispatcherTimer]::new()
$watch.Interval=[timespan]::FromMilliseconds(450)
$watch.Add_Tick({
    try{
        if([Environment]::TickCount64 -gt $ctx.pending.expires+5000){throw '未确认结果。请刷新核对，不自动重发。'}
        if(!(Test-Path -LiteralPath "$logs/expedition-result.json")){return}
        $receipt=Read-PickerFile "$logs/expedition-result.json"
        if($receipt.request_id -cne $ctx.pending.request_id){return}
        if(!$receipt.accepted){throw "请求被拒绝。$($receipt.error)"}
        $progress=Read-PickerFile "$logs/expedition-pool-status.json"
        if($progress.request_id -cne $ctx.pending.request_id){return}
        $w.Message.Text="游戏回执 $($phaseLabels[$progress.phase] ?? $progress.phase)    待核对 $($progress.pending)    $($progress.error)"
        if($progress.phase -in 'stopped','choosing','returned'){
            $watch.Stop();$ctx.pending=$null;$ctx.enabled=$false
            $w.Message.Text+='    请刷新，核对实际位置。'
        }
    }catch{$watch.Stop();$ctx.pending=$null;$ctx.enabled=$false;$w.Message.Text="$_"}
})
$picker.Add_Closed({$watch.Stop()})
$w.Table.Add_SelectionChanged({$w.Details.Text=[string]$w.Table.SelectedItem.Text;$w.Details.ScrollToHome()})
$w.Table.AddHandler([Windows.Controls.Primitives.ButtonBase]::ClickEvent,[Windows.RoutedEventHandler]{
    param($sender,$eventArgs)
    $box=$eventArgs.OriginalSource
    if($box -isnot [Windows.Controls.CheckBox] -or !$box.DataContext.Eligible){return}
    $box.DataContext.Picked=[bool]$box.IsChecked
    $w.Table.SelectedItem=$box.DataContext
    if($w.CheckedOnly.IsChecked){Select-PickerRows}else{Update-PickerCounts}
})
$w.Refresh.Add_Click({try{Read-PickerRows}catch{$w.Message.Text="$_"}})
$w.Clear.Add_Click({foreach($r in $ctx.rows){$r.Picked=$false};Select-PickerRows})
$w.Gather.Add_Click({Send-PickerRequest 'stage'})
$w.Return.Add_Click({Send-PickerRequest 'return'})
$w.Book.Add_Click({try{& "$PSScriptRoot/Collection.ps1" -Snapshot $Snapshot -Live:$Live -FocusId $w.Table.SelectedItem.Id}catch{$w.Message.Text="$_"}})
$w.Search.Add_TextChanged({Select-PickerRows})
$w.Field.Add_SelectionChanged({Select-PickerRows})
foreach($filter in 'Excluded','Tracked','CheckedOnly'){$w[$filter].Add_Click({Select-PickerRows})}
Read-PickerRows
if($SelfTest){
    if($w.Table.Items.Count -ne $ctx.report.pool.Count -or $w.Gather.IsEnabled -or $w.Return.IsEnabled){throw '候选数或只读边界错误'}
    $w.Excluded.IsChecked=$true;Select-PickerRows
    if($w.Table.Items.Count -ne $ctx.house.cats.Count){throw '全屋展示不完整'}
    $w.Table.SelectedIndex=0
    if(!$w.Details.Text.Contains('基础')){throw '详情不完整'}
    $sample=@{cats=@(@{id='7';room_id='AdventureBox';in_adventure_box=$true})
        expedition_box=@{consistent=$true;capacity=4;slots=@($null,'7',$null,$null);members=@('7');free=3}}
    if((Format-BoxObservation $sample) -notmatch '空位 3'){throw '槽位核对失败'}
    $sample.expedition_box.members=@('8')
    if((Format-BoxObservation $sample) -notmatch '暂不显示容量'){throw '冲突时错误显示容量'}
    $ctx.house.state_version=-1
    Read-PickerRows
    if($ctx.chosen.Count){throw '旧勾选跨版本生效'}
    $demo=@(@{id='A';selection_sources=@{'active:Sparks'=@('1','2')}})
    if((Get-PickerImpact $demo @{'1'=1;'2'=1}) -notmatch '2 → 0' -or (Get-PickerImpact $demo @{'2'=1}) -notmatch '2 → 1'){throw '供体变化计算错误'}
    foreach($row in $ctx.rows){if($row.Eligible){$row.Picked=$true}}
    Update-PickerCounts
    if($ctx.chosen.Count -ne $ctx.report.pool.Count -or $w.Gather.IsEnabled){throw '只读筛选错误'}
    Read-PickerRows
    if($ctx.chosen.Count -ne $ctx.report.pool.Count){throw '刷新丢失同一预览勾选'}
    $w.Search.Text='无此候选'
    if($ctx.chosen.Count -ne $ctx.report.pool.Count){throw '过滤丢失勾选'}
    $w.Clear.RaiseEvent([Windows.RoutedEventArgs]::new([Windows.Controls.Button]::ClickEvent))
    if($ctx.chosen.Count){throw '清空失败'}
    $w.Search.Text=''
    $w.Excluded.IsChecked=$false
    Select-PickerRows
    if($w.Table.Items.Count){
        $picker.ShowActivated=$false;$picker.ShowInTaskbar=$false;$picker.WindowStartupLocation='Manual'
        $picker.Left=[Windows.SystemParameters]::VirtualScreenLeft-3000
        $picker.Top=[Windows.SystemParameters]::VirtualScreenTop
        $picker.Show()
        try{
            Assert-HouseLayout $picker $w.Refresh $w.Table
            $w.Table.UpdateLayout()
            $row=$w.Table.ItemContainerGenerator.ContainerFromIndex(0)
            $cell=$w.Table.Columns[0].GetCellContent($row)
            $box=[Windows.Media.VisualTreeHelper]::GetChild($cell,0)
            if($box -isnot [Windows.Controls.CheckBox]){throw '勾选框不存在'}
            $box.IsChecked=$true
            $box.RaiseEvent([Windows.RoutedEventArgs]::new([Windows.Controls.Button]::ClickEvent))
            if($ctx.chosen.Count -ne 1 -or $w.Gather.IsEnabled){throw '勾选事件未更新'}
        }finally{$picker.Close()}
    }
    "出征窗口自测通过 · $($ctx.rows.Count) 只 · $($ctx.report.pool.Count) 候选 · 只读"
    return
}
[void]$picker.ShowDialog()
