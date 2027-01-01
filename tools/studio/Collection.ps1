#requires -Version 7.5
param([Parameter(Mandatory)][string]$Snapshot,[switch]$Live,[switch]$SelfTest,[string]$FocusId)
$ErrorActionPreference='Stop'
. "$PSScriptRoot/../Initialize-Utf8.ps1"
if($SelfTest -and $Live){throw '自测禁止连接实机'}
Add-Type -AssemblyName PresentationFramework
. "$PSScriptRoot/HouseWindow.ps1"
$Snapshot=(Resolve-Path -LiteralPath $Snapshot).Path
$logs=Split-Path $Snapshot
$view=New-HouseWindow (@"
<Window xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation" Title="AutoHouse · 全屋、永久收藏与留用" Width="950" Height="670" MinWidth="790" MinHeight="490" WindowStartupLocation="CenterScreen" FontFamily="Microsoft YaHei UI" FontSize="14" Background="#D2CCC0" Foreground="#211D1C">
 <Window.Resources><ResourceDictionary Source="HouseTheme.xaml"/></Window.Resources>
 <DockPanel Background="{StaticResource Paper}">
  <Border DockPanel.Dock="Top" Background="{StaticResource Wood}" Padding="16"><TextBlock Name="Heading" Foreground="White" FontSize="16"/></Border>
  <WrapPanel DockPanel.Dock="Top" Margin="10,5">
   <TextBlock VerticalAlignment="Center" Text="查找名字、ID、备注或状态  "/><TextBox Name="Query" Width="168" Padding="5" VerticalAlignment="Center"/>
   <CheckBox Name="Stars" Content="只看收藏"/><CheckBox Name="News" Content="只看未读"/><CheckBox Name="Held" Content="只看留用"/><Button Name="Reload" Content="刷新"/>
  </WrapPanel>
  <StackPanel DockPanel.Dock="Bottom" Margin="10,0">
   <TextBlock Name="Detail" Margin="0,8,0,6" TextWrapping="Wrap"/>
   <WrapPanel><TextBlock Text="备注  " VerticalAlignment="Center"/><TextBox Name="Memo" Width="430" Padding="5" MaxLength="500"/><CheckBox Name="LockMove" Content="禁止自动移动"/></WrapPanel>
   <WrapPanel><Button Name="Keep" Content="☆ 收藏" Background="{StaticResource Gold}"/><Button Name="Remove" Content="取消收藏"/><Button Name="Ack" Content="知道了"/></WrapPanel>
   <WrapPanel>
    <CheckBox Name="Defend" Content="本次守家"/><CheckBox Name="Breed" Content="长期育种"/>
    <TextBlock Text="战后 " VerticalAlignment="Center"/><ComboBox Name="After" Width="118" VerticalAlignment="Center" Padding="5"/>
    <Button Name="Retain" Content="保存留用"/><Button Name="Resume" Content="恢复自动管理"/><Button Name="EndDefense" Content="本次保卫战已结束"/>
   </WrapPanel>
   <TextBlock Name="Message" TextWrapping="Wrap" Foreground="#805115" MinHeight="24"/>
  </StackPanel>
  <DataGrid Name="List" Margin="10,0" AutoGenerateColumns="False" IsReadOnly="True" SelectionMode="Single" CanUserAddRows="False" HeadersVisibility="Column" RowHeight="32" GridLinesVisibility="Horizontal" HorizontalGridLinesBrush="#C6BEB1" Background="{StaticResource Paper}">
   <DataGrid.Columns>
    <DataGridTextColumn Header="ID" Binding="{Binding Id}" Width="70"/><DataGridTextColumn Header="名字" Binding="{Binding Label}" Width="1.4*"/>
    <DataGridTextColumn Header="收藏" Binding="{Binding Star}" Width="92"/><DataGridTextColumn Header="状态" Binding="{Binding State}" Width="1.6*"/>
    <DataGridTextColumn Header="位置" Binding="{Binding Room}" Width="1.2*"/><DataGridTextColumn Header="备注" Binding="{Binding Note}" Width="2*"/>
   </DataGrid.Columns>
  </DataGrid>
 </DockPanel>
</Window>
"@)
$controls=@{}
foreach($key in 'Defend','Breed','After','Retain','Resume','EndDefense','Heading','Query','Stars','News','Held','Reload','Detail','Memo','LockMove','Keep','Remove','Ack','Message','List'){$controls[$key]=$view.FindName($key)}
$context=@{}
$afterKeys=@('decide','release','breed')
$controls.After.ItemsSource=@('届时再决定','恢复管理','转长期育种')
function Read-CollectionFile($path){Get-Content -LiteralPath $path -Raw -Encoding utf8 | ConvertFrom-Json -AsHashtable -DateKind String}
function Test-CollectionSession($s){
    if(!$Live -or !$s.collection.ready){return $false}
    $process=Get-Process -Id $s.source.process_id -ErrorAction Stop
    $beat=Get-Item -LiteralPath "$logs/live-house-heartbeat.json"
    $hb=Read-CollectionFile $beat.FullName
    return ($process.Name -ieq 'Mewgenics' -and "$($process.Id):$($process.StartTime.ToFileTimeUtc())" -ceq $s.source.session_id -and
        $Snapshot -ieq (Join-Path (Split-Path $process.Path) 'mod_logs/autohouse/live-house.json') -and
        [math]::Abs(([datetime]::UtcNow-$beat.LastWriteTimeUtc).TotalSeconds) -lt 10 -and
        $hb.house_ready -and $hb.session_id -ceq $s.source.session_id -and $hb.state_version -eq $s.state_version)
}
function Show-CollectionDetail {
    $r=$controls.List.SelectedItem
    $controls.Keep.IsEnabled=$controls.Remove.IsEnabled=$controls.Ack.IsEnabled=$false
    $controls.Retain.IsEnabled=$controls.Resume.IsEnabled=$false
    $controls.EndDefense.IsEnabled=$context.enabled -and !$context.pending -and $context.defenders.Count -gt 0
    $controls.Defend.IsChecked=[bool]$r.Hold.batch
    $controls.Breed.IsChecked=[bool]$r.Hold.breeding
    $controls.After.SelectedIndex=[math]::Max(0,[array]::IndexOf($afterKeys,[string]$r.Hold.after))
    $controls.Memo.IsReadOnly=$true
    $controls.LockMove.IsEnabled=$controls.Defend.IsEnabled=$controls.Breed.IsEnabled=$controls.After.IsEnabled=$false
    $controls.Keep.Content='☆ 收藏'
    $controls.Detail.Text='选择一只猫查看详情'
    $controls.Memo.Text=[string]$r.Note
    $controls.LockMove.IsChecked=[bool]$r.Locked
    if(!$r){return}
    $controls.Detail.Text="$($r.Label)（ID $($r.Id)）  $($r.Star)  $($r.State)  $($r.Room)  $($r.Info)"
    if($r.Star -and $r.State -like "*存活*"){$controls.Detail.Text+="    出征可能死亡，请谨慎选择。"}
    $controls.Keep.Content=if($r.Star){'★ 保存修改'}else{'☆ 收藏'}
    if($context.enabled -and !$context.pending){
        $controls.Memo.IsReadOnly=!$r.Editable
        $controls.LockMove.IsEnabled=$r.Editable
        $controls.Defend.IsEnabled=$controls.Breed.IsEnabled=$controls.After.IsEnabled=$r.CanRetain
        $controls.Keep.IsEnabled=$r.Editable
        $controls.Remove.IsEnabled=$r.Editable -and !!$r.Star
        $controls.Ack.IsEnabled=$r.Unread
        $controls.Retain.IsEnabled=$r.CanRetain
        $controls.Resume.IsEnabled=$r.CanRetain -and !!$r.Hold
    }
}
function Select-CollectionRows {
    $controls.List.ItemsSource=@(foreach($r in $context.rows){
        if($controls.Stars.IsChecked -and !$r.Star){continue}
        if($controls.Held.IsChecked -and !$r.Hold){continue}
        if($controls.News.IsChecked -and !$r.Unread){continue}
        if("$($r.Id) $($r.Label) $($r.Note) $($r.State)".Contains($controls.Query.Text.Trim(),[StringComparison]::OrdinalIgnoreCase)){$r}
    })
    Show-CollectionDetail
}
function Update-CollectionView {
    $keepId=$controls.List.SelectedItem.Id ?? $FocusId
    $context.enabled=$false
    Show-CollectionDetail
    $s=Read-CollectionFile $Snapshot
    if(!$s.complete -or $s.snapshot_kind -cne 'live_house' -or !$s.house_scene_ready){throw '请等待完整的猫舍快照。'}
    $context.house=$s
    $book=$s.collection
    $context.enabled=Test-CollectionSession $s
    $mode=if($context.enabled){'实时'}else{'只读'}
    $total=if($book.ready){"收藏 $($book.members.Count)    未读 $([int]$book.unread_count)"}else{'收藏状态未知'}
    if($book.ready){$total+="    留用 $([int]$book.holds.Count)"}
    $controls.Heading.Text="$($s.save_id)    第 $($s.day) 日    $mode    $total"
    $controls.Message.Text=if(!$book){'旧快照未记录收藏。'}elseif(!$book.ready){"台账不可用，已暂停处置。$($book.error)"}elseif(!$context.enabled){'只读查看，不修改收藏记录。'}else{'收藏会阻止活体淘汰和死亡清理。'}
    $index=@{}
    foreach($cat in $s.cats){$index[[string]$cat.id]=$cat}
    if($book.ready){foreach($id in $book.members.Keys){if(!$index.ContainsKey($id)){$index[$id]=$null}}}
    $context.defenders=@{}
    foreach($id in $book.holds.Keys){
        $hold=$book.holds[$id]
        if($hold.batch){$context.defenders[$id]=$hold.native_id64}
        if(!$index.ContainsKey($id)){$index[$id]=$null}
    }
    $context.rows=@(foreach($id in ($index.Keys | Sort-Object {[long]$_})){
        $cat=$index[$id]
        $m=if($book.ready){$book.members[$id]}
        $hold=if($book.holds){$book.holds[$id]}
        $conflict=($m -and $book.status[$id] -eq 'conflict') -or ($hold -and $cat -and $cat.native_id64 -cne $hold.native_id64)
        $state=if($conflict){'身份待核对'}elseif(!$cat -and $null -ne $m.death_day){'已死亡 · 遗体未定位'}elseif(!$cat){'待核对'}elseif($cat.alive -isnot [bool]){'未知'}elseif(!$cat.alive){'已死亡'}elseif($cat.retired){'存活 · 退休'}else{'存活'}
        if($hold.batch){$state+=' · 守家'}
        if($hold.pending){$state+=' · 战后待决定'}
        if($hold.breeding){$state+=' · 长期育种'}
        if($m.unread){$state="未读 · $state"}
        $info=if($null -ne $m.death_day){"首次确认死亡于第 $($m.death_day) 日。仍保留收藏，Mod 不会自动清理。"}
        [pscustomobject]@{Id=$id;Label=if($m){$m.name}else{$cat.name ?? $hold.name};Hold=$hold;CanRetain=(!$conflict -and $cat.alive -eq $true -and $cat.stray -eq $false);Native=if($m){$m.native_id64}else{$cat.native_id64}
            Star=if($m){'★ 已收藏'}else{''};State=$state;Room=if(!$cat -or $conflict){'待核对'}elseif($cat.in_adventure_box){'出征盒'}elseif($cat.stray){'屋外'}else{$roomNames[$cat.room_id ?? ''] ?? $cat.room_id ?? '待核对'}
            Note=$m.note;Locked=[bool]$m.move_lock;Unread=[bool]$m.unread;Info=$info;Editable=(!$conflict -and $cat.alive -is [bool] -and !!$cat.native_id64)}
    })
    Select-CollectionRows
    if($keepId){$controls.List.SelectedItem=$context.rows.Where({$_.Id -ceq $keepId},'First')[0];if($controls.List.SelectedItem){$controls.List.ScrollIntoView($controls.List.SelectedItem)}}
}
$watch=[Windows.Threading.DispatcherTimer]::new()
$watch.Interval=[timespan]::FromMilliseconds(350)
function Send-CollectionEdit($op){
    try{
        $s=$context.house
        $r=$controls.List.SelectedItem
        if((!$r -and $op -ne 'end_defense') -or $context.pending -or !(Test-CollectionSession $s)){throw '会话或猫舍已变化，请刷新。'}
        if($op -eq 'remove' -and [Windows.MessageBox]::Show($view,"取消 $($r.Label)（$($r.Id)）的收藏后，可能进入自动清理。仍要取消吗？",'确认解除收藏','YesNo','Warning','No') -ne 'Yes'){return}
        $req=@{request_id=[guid]::NewGuid().ToString();session_id=$s.source.session_id;save_id=$s.save_id;day=$s.day;revision=$s.collection.revision
            id=$r.Id;native_id64=$r.Native;op=$op;confirmed=($op -eq 'remove');expires=([Environment]::TickCount64+12000);note=$controls.Memo.Text;move_lock=$controls.LockMove.IsChecked}
        if($op -eq 'retain'){
            $req.breeding=$controls.Breed.IsChecked
            $req.defend=$controls.Defend.IsChecked
            if(!$req.breeding -and !$req.defend){throw '请选择留用方式，或使用恢复自动管理。'}
            $req.after=$afterKeys[$controls.After.SelectedIndex]
        }
        if($op -eq 'resume'){
            if([Windows.MessageBox]::Show($view,"解除 $($r.Label)（$($r.Id)）的守家和长期育种留用？保留收藏及其他保护，不立即处置。",'恢复管理','YesNo','Warning','No') -ne 'Yes'){return}
            $req.confirmed=$true
        }
        if($op -eq 'end_defense'){
            $req.affected=$context.defenders
            $lines=foreach($id in $req.affected.Keys){
                $h=$s.collection.holds[$id]
                $req.batch=$h.batch
                $effect=if($h.after -eq 'decide'){'待决定，继续保护'}elseif($h.after -eq 'breed' -or $h.breeding){'长期育种'}else{'恢复管理'}
                "$($h.name)（$id） → $effect"
            }
            if(!$lines){throw '没有守家名单。'}
            $confirm=[Windows.Window]@{Title='确认本次保卫战已结束';Width=490;Height=430;Owner=$view;WindowStartupLocation='CenterOwner'}
            $confirm.Resources.MergedDictionaries.Add($view.Resources)
            $confirm.Background=$view.Background
            $confirm.FontFamily=$view.FontFamily
            $confirm.FontSize=$view.FontSize
            $panel=[Windows.Controls.DockPanel]@{Margin=12}
            $ok=[Windows.Controls.Button]@{Content='确认结束本批次，仅变更留用策略';Padding=12}
            $ok.Add_Click({$confirm.DialogResult=$true})
            [Windows.Controls.DockPanel]::SetDock($ok,'Bottom')
            [void]$panel.Children.Add($ok)
            [void]$panel.Children.Add([Windows.Controls.TextBox]@{Text=($lines -join [Environment]::NewLine);IsReadOnly=$true;VerticalScrollBarVisibility='Auto';TextWrapping='Wrap';Padding=12})
            $confirm.Content=$panel
            if($confirm.ShowDialog() -ne $true){return}
            $req.confirmed=$true
        }
        $req.expires=[Environment]::TickCount64+12000
        $temp="$logs/$($req.request_id).tmp"
        try{
            [IO.File]::WriteAllText($temp,($req|ConvertTo-Json))
            [IO.File]::Move($temp,"$logs/collection-request.json")
        }finally{[IO.File]::Delete($temp)}
        $context.pending=$req
        $controls.Message.Text='等待 Runtime 回执…'
        Show-CollectionDetail
        $watch.Start()
    }catch{$controls.Message.Text="$_"}
}
$watch.Add_Tick({
    try{
        if([Environment]::TickCount64 -gt $context.pending.expires+3000){throw '未确认结果，请刷新核对。请勿自动重发。'}
        if(!(Test-Path -LiteralPath "$logs/collection-result.json")){return}
        $res=Read-CollectionFile "$logs/collection-result.json"
        if($res.request_id -cne $context.pending.request_id){return}
        if(!$res.success){
            if($res.recovered){throw '上次操作中断，无法确认已保存。请刷新并核对名单。'}
            throw "请求未生效。$($res.error)"
        }
        $req=$context.pending
        $fresh=Read-CollectionFile $Snapshot
        if($fresh.source.session_id -cne $req.session_id -or $fresh.save_id -cne $req.save_id){throw '会话变化，请重新核对。'}
        if(!$fresh.collection.ready -or $fresh.collection.revision -lt $req.revision){return}
        if($res.revision -and $fresh.collection.revision -lt $res.revision){return}
        if($fresh.collection.last_edit -and $fresh.collection.last_edit.id -cne $req.request_id){
            throw '台账又有更新，请刷新并核对最终状态。'
        }
        $m=if($req.id){$fresh.collection.members[$req.id]}
        if($req.op -eq 'end_defense'){
            foreach($id in $req.affected.Keys){if($fresh.collection.holds[$id].batch -ceq $req.batch){return}}
        }
        if($req.op -eq 'resume' -and $fresh.collection.holds[$req.id]){return}
        if($req.op -eq 'save' -and (!$m -or $m.native_id64 -cne $req.native_id64 -or $m.note -cne $req.note -or $m.move_lock -ne $req.move_lock)){return}
        if(($req.op -eq 'read' -and (!$m -or $m.unread)) -or ($req.op -eq 'remove' -and $m)){return}
        if($req.op -eq 'retain'){
            $hold=$fresh.collection.holds[$req.id]
            if(!$hold -or $hold.native_id64 -cne $req.native_id64 -or $hold.breeding -ne $req.breeding -or [bool]$hold.batch -ne $req.defend -or $hold.after -ne $req.after){return}
        }
        if($req.op -in 'resume','end_defense' -and $fresh.collection.revision -eq $req.revision){return}
        $watch.Stop()
        $context.pending=$null
        Update-CollectionView
        $controls.Message.Text=if($req.op -eq 'save' -and $null -ne $m.death_day){'已死亡，已加入收藏并禁止自动清理。'}else{'已核对收藏记录。'}
    }catch{$watch.Stop();$context.pending=$null;$context.enabled=$false;Show-CollectionDetail;$controls.Message.Text="$_"}
})
$view.Add_Closed({$watch.Stop()})
$controls.List.Add_SelectionChanged({Show-CollectionDetail})
$controls.Query.Add_TextChanged({Select-CollectionRows})
$controls.Stars.Add_Click({Select-CollectionRows})
$controls.News.Add_Click({Select-CollectionRows})
$controls.Held.Add_Click({Select-CollectionRows})
$controls.Reload.Add_Click({try{Update-CollectionView}catch{$controls.Message.Text="$_"}})
$controls.Retain.Add_Click({Send-CollectionEdit 'retain'})
$controls.Resume.Add_Click({Send-CollectionEdit 'resume'})
$controls.EndDefense.Add_Click({Send-CollectionEdit 'end_defense'})
$controls.Keep.Add_Click({Send-CollectionEdit 'save'})
$controls.Remove.Add_Click({Send-CollectionEdit 'remove'})
$controls.Ack.Add_Click({Send-CollectionEdit 'read'})
Update-CollectionView
if($SelfTest){
    $view.ShowInTaskbar=$false
    $view.ShowActivated=$false
    $view.WindowStartupLocation='Manual'
    $view.Left=-24000
    $view.Show()
    try { Assert-HouseLayout $view $controls.Reload $controls.List } finally { $view.Close() }
    $controls.Held.IsChecked=$true
    Select-CollectionRows
    if($controls.List.Items.Count -ne [int]$context.house.collection.holds.Count){throw '留用人数不符'}
    $controls.Held.IsChecked=$false
    Select-CollectionRows
    foreach($id in $context.defenders.Keys){
        $controls.List.SelectedItem=$context.rows.Where({$_.Id -ceq $id},'First')[0]
        if(!$controls.Defend.IsChecked -or $controls.EndDefense.IsEnabled -or $controls.Retain.IsEnabled -or $controls.Resume.IsEnabled){throw '守家只读回放错误'}
    }
    $controls.List.SelectedIndex=0
    if(!$controls.List.Items.Count -or $controls.Keep.IsEnabled -or $controls.Remove.IsEnabled -or $controls.Ack.IsEnabled){throw '收藏只读检查失败'}
    $controls.Query.Text=$controls.List.SelectedItem.Id
    if(!$controls.List.Items.Count){throw '查找失败'}
    $controls.Query.Text=''
    if($context.house.collection.ready){
        $controls.Stars.IsChecked=$true
        Select-CollectionRows
        if($controls.List.Items.Count -ne $context.house.collection.members.Count){throw '收藏人数不符'}
        $controls.News.IsChecked=$true
        Select-CollectionRows
        if($controls.List.Items.Count -ne $context.house.collection.unread_count){throw '死亡通知数不符'}
        if($controls.List.Items.Count){
            $controls.List.SelectedIndex=0
            if($controls.Detail.Text -notmatch '首次确认死亡' -or $controls.Ack.IsEnabled){throw '死亡提醒只读详情错误'}
        }
    }
    "收藏窗口通过 · $($context.rows.Count) 只 · $($controls.Heading.Text)"
    return
}
[void]$view.ShowDialog()
