[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$GameDirectory,
    [ValidateSet('Cleanup','MoveCat','AcceptStray','SaveHouse','StoreFurniture','PlaceFurniture')][string]$Action = 'Cleanup',
    [string]$CatId,
    [string]$FurnitureId,
    [int[]]$XY,
    [string]$TargetRoom,
    [switch]$DeadOnly,
    [string[]]$ManagedRooms,
    [switch]$WholeHouse,
    [switch]$IsolatedQA,
    [switch]$Execute,
    [string]$PreviewPath,
    [int]$TimeoutSeconds = 15
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Initialize-Utf8.ps1')
. (Join-Path $PSScriptRoot 'Assert-ManagementPreview.ps1')
$logFolder=if($IsolatedQA){'mod_logs/autohouse-qa'}else{'mod_logs/autohouse'}
$logs = Join-Path (Resolve-Path -LiteralPath $GameDirectory).Path $logFolder
$pending = Join-Path $logs 'management-request.json'
$processing = Join-Path $logs 'management-processing.json'
if ((Test-Path -LiteralPath $pending) -or (Test-Path -LiteralPath $processing)) { throw '上一请求尚未完成；检查 management-result.json 和 processing 文件。' }
$snapshot = Get-Content -Raw -LiteralPath (Join-Path $logs 'live-house.json') -Encoding utf8 | ConvertFrom-Json
if ($IsolatedQA) {
    $start=Get-Content -Raw -LiteralPath "$logs/startup.json" | ConvertFrom-Json
    if($snapshot.save_id -cne 'autohouseqa03.sav' -or $start.management_save_id -cne $snapshot.save_id -or
        !$snapshot.house_record.ready -or $start.session_id -cne $snapshot.source.session_id){throw '隔离测试会话不匹配。'}
}
if (-not $snapshot.management_ready) { throw '猫舍管理未就绪。需要完整实时快照，并使用 -EnableManagement 部署。' }
$requestId = [guid]::NewGuid().ToString('N')
if ($Execute) {
    if (-not $PreviewPath) { throw '执行需要 -PreviewPath，指向先前生成并检查过的预览文件。' }
    $request = Get-Content -Raw -LiteralPath $PreviewPath -Encoding utf8 | ConvertFrom-Json -AsHashtable
    if ($request.Contains('furniture_context')) {
        Assert-AutoHousePreview $request $snapshot Furniture
        $request.furniture_context.preview_id = $request.request_id
    } else {
        Assert-AutoHousePreview $request $snapshot Manual
    }
    if ($CatId -or $TargetRoom -or $DeadOnly -or $FurnitureId -or $XY -or $ManagedRooms -or $WholeHouse) { throw '执行时请使用原预览，不要重新指定目标或清理范围。' }
    if ($PSBoundParameters.ContainsKey('Action')) {
        $kinds = if ($Action -eq 'Cleanup') { 'TrashDeadCat','CleanPoop' } else { $Action }
        if ([bool]$request.save_house -ne ($Action -eq 'SaveHouse') -or
            @($request.actions | Where-Object { $_.kind -cnotin $kinds }).Count) {
            throw '指定动作与原预览不一致。'
        }
    }
    $request.execute = $true
    $request.request_id = $requestId
} else {
    $actions = @()
    if ($Action -in 'StoreFurniture','PlaceFurniture') {
        if (-not $FurnitureId -or $CatId -or $DeadOnly) { throw '家具操作需要单独指定 -FurnitureId。' }
        $items = @($snapshot.furniture | Where-Object { $_.instance_id -ceq $FurnitureId })
        if ($items.Count -ne 1 -or $items[0].locked -cne $false) { throw '家具已锁定或实例不唯一。' }
        if ($Action -eq 'StoreFurniture') {
            if ($TargetRoom -or $XY -or -not $items[0].room_id) { throw '仅能收起已摆放家具，房间和坐标从实时快照读取。' }
            $TargetRoom = $items[0].room_id
            $XY = $items[0].live_position_xy
        } elseif ($items[0].room_id -or -not $TargetRoom -or $XY.Count -ne 2) {
            throw '摆放需要库存家具、-TargetRoom 和 -XY 两个网格坐标。'
        }
        $actions = @(@{kind=$Action;subject_id=$FurnitureId;room_id=$TargetRoom;xy=$XY})
    } elseif ($FurnitureId -or $XY) { throw '请明确指定家具动作。' }
    elseif ($Action -eq 'Cleanup') {
        if ([bool]$ManagedRooms -eq [bool]$WholeHouse) { throw '请选择受管房间，或显式指定 -WholeHouse。' }
        if ($ManagedRooms -and @($ManagedRooms | Where-Object { $_ -cnotin $snapshot.rooms.id }).Count) { throw '未知房间。' }
        $tracking=$snapshot.runtime_task_tracking
        foreach ($cat in $snapshot.cats) {
            if (!$WholeHouse -and $cat.room_id -cnotin $ManagedRooms) { continue }
            if ($tracking.in_scope -and (!$tracking.ready -or $cat.id -cin $tracking.protected_ids)) { continue }
            if ($cat.stray -ne $false -or $cat.in_adventure_box -ne $false -or $cat.location_kind -ne 'room' -or !$cat.native_id64) { continue }
            if ($cat.alive -ceq $false -and $cat.user_protected -ceq $false -and !$cat.disposal_blocked) {
                $actions += @{kind='TrashDeadCat';subject_id=$cat.id}
            }
        }
        if (-not $DeadOnly) { foreach ($item in $snapshot.furniture) {
            if (!$WholeHouse -and $item.room_id -cnotin $ManagedRooms) { continue }
            if ($item.type_id -ceq 'poop' -and $item.room_id -and $item.locked -ceq $false) {
                $actions += @{kind='CleanPoop';subject_id=$item.instance_id}
            }
        } }
    } elseif ($Action -ne 'SaveHouse') {
        if (-not $CatId -or -not $TargetRoom) { throw '移动/接收需要 -CatId 和 -TargetRoom。' }
        $actions = @(@{kind=$Action;subject_id=$CatId;target_room=$TargetRoom})
    }
    $request = [ordered]@{schema_version=1;request_id=$requestId;execute=$false;
        session_id=$snapshot.source.session_id;save_id=$snapshot.save_id;day=$snapshot.day;
        state_version=$snapshot.state_version;actions=@($actions)}
    if ($Action -in 'StoreFurniture','PlaceFurniture') { $request.furniture_context = @{} }
    if ($Action -eq 'SaveHouse') { $request.save_house = $true }
    if (-not $PreviewPath) { $PreviewPath = Join-Path $logs "management-preview-$requestId.json" }
    Write-AutoHousePreview $PreviewPath $request
}
$temporary = Join-Path $logs ('request-' + $requestId + '.tmp')
$request | ConvertTo-Json -Depth 12 | Set-Content -LiteralPath $temporary -Encoding utf8
Move-Item -LiteralPath $temporary -Destination $pending
$deadline = (Get-Date).AddSeconds($TimeoutSeconds)
$resultPath = Join-Path $logs 'management-result.json'
do {
    if (Test-Path -LiteralPath $resultPath) {
        try { $result = Get-Content -Raw -LiteralPath $resultPath -Encoding utf8 | ConvertFrom-Json } catch { $result = $null }
        if ($result -and $result.request_id -eq $requestId) {
            $result | ConvertTo-Json -Depth 12
            if (-not $result.success) { throw "管理请求失败：$($result.error)" }
            if (-not $Execute) { Write-Host "预览文件：$PreviewPath" }
            return
        }
    }
    Start-Sleep -Milliseconds 200
} while ((Get-Date) -lt $deadline)
throw '未收到运行时结果；请求不会自动重发。请确认游戏正在稳定猫舍场景。'
