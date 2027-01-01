function Assert-AutoHousePreview {
    param($Request, $Snapshot, [ValidateSet('Manual','RoomPlan','Disposition','Furniture')][string]$Mode)
    if ($Request.execute -isnot [bool] -or $Request.execute -or $Request.actions -isnot [array] -or
        $Request.schema_version -ne 1) { throw '执行需要原始预览请求。' }
    if ($Request.session_id -cne $Snapshot.source.session_id -or $Request.save_id -cne $Snapshot.save_id -or
        $Request.day -ne $Snapshot.day -or $Request.state_version -ne $Snapshot.state_version) {
        throw '预览会话、存档、日期或状态已过期，请重新预览。'
    }
    if ($Request.Contains('furniture_context') -ne ($Mode -eq 'Furniture') -or
        ($Mode -eq 'Furniture' -and ($Request.actions.Count -ne 1 -or $Request.furniture_context -isnot [Collections.IDictionary])) -or
        $Request.Contains('planner_context') -ne ($Mode -eq 'RoomPlan') -or
        $Request.Contains('selection_context') -ne ($Mode -eq 'Disposition') -or
        ($Mode -eq 'RoomPlan' -and $Request.planner_context -isnot [Collections.IDictionary]) -or
        ($Mode -eq 'Disposition' -and $Request.selection_context -isnot [Collections.IDictionary])) {
        throw '预览类型与执行脚本不匹配，请使用生成该预览的脚本。'
    }
    if ($Request.save_house -and ($Mode -ne 'Manual' -or $Request.actions.Count)) {
        throw '单独保存请求不能混入其他动作。'
    }
    $allowed = switch ($Mode) {
        'Manual' { 'TrashDeadCat','CleanPoop','MoveCat','AcceptStray' }
        'Furniture' { 'StoreFurniture','PlaceFurniture' }
        'RoomPlan' { 'MoveCat' }
        'Disposition' { 'DiscardLiveCat' }
    }
    foreach ($action in $Request.actions) {
        if ($action.kind -cnotin $allowed) { throw "预览中含有不属于此脚本的动作 $($action.kind)" }
    }
}

function Write-AutoHousePreview {
    param([string]$Path, $Request)
    $absolute = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Path)
    $bytes = [Text.Encoding]::UTF8.GetBytes(($Request | ConvertTo-Json -Depth 100))
    $file = [IO.File]::Open($absolute, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::None)
    try { $file.Write($bytes) } finally { $file.Dispose() }
}
