[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$GameDirectory,
    [string]$ReportPath,
    [string]$PolicyPath,
    [string]$PlannerPath,
    [string]$TasksPath,
    [Parameter(Mandatory)][string]$PreviewPath,
    [switch]$Execute,
    [ValidateRange(1,60)][int]$TimeoutSeconds = 20
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Initialize-Utf8.ps1')
. (Join-Path $PSScriptRoot 'Assert-ManagementPreview.ps1')
function Read-BoundedJson([string]$Path) {
    if ((Get-Item -LiteralPath $Path).Length -gt 64MB) { throw 'JSON 输入超过 64 MiB。' }
    Get-Content -Raw -LiteralPath $Path -Encoding utf8 | ConvertFrom-Json -AsHashtable
}
$logs = Join-Path (Resolve-Path -LiteralPath $GameDirectory).Path 'mod_logs/autohouse'
$pending = Join-Path $logs 'management-request.json'
$processing = Join-Path $logs 'management-processing.json'
if ((Test-Path -LiteralPath $pending) -or (Test-Path -LiteralPath $processing)) { throw '上一管理请求尚未完成，不自动重发。' }
$snapshot = Read-BoundedJson (Join-Path $logs 'live-house.json')
if ($snapshot.management_ready -cne $true) { throw '完整实时猫舍管理未就绪。' }
$requestId = [guid]::NewGuid().ToString('N')
if ($Execute) {
    $request = Read-BoundedJson $PreviewPath
    Assert-AutoHousePreview $request $snapshot RoomPlan
    if ($ReportPath -or $PolicyPath -or $PlannerPath -or $TasksPath) { throw '执行阶段不能替换已预览的报告、策略或任务。' }
    $request.execute = $true
    $request.request_id = $requestId
} else {
    if (-not $ReportPath -or -not $PolicyPath -or -not $PlannerPath) { throw '预览需要 ReportPath、PolicyPath 和 PlannerPath。' }
    if (Test-Path -LiteralPath $PreviewPath) { throw '请使用新的 PreviewPath，保留已有预览/输入文件。' }
    $report = Read-BoundedJson $ReportPath
    if ($report.schema_version -ne 1 -or $report.report_kind -cne 'offline_m3_room_plan' -or $report.status -cne 'offline_feasible') { throw '需要可行的 AutoHousePlan 离线报告。' }
    if ($report.source_session_id -cne $snapshot.source.session_id -or $report.save_id -cne $snapshot.save_id -or
        $report.day -ne $snapshot.day -or [string]$report.state_version -cne [string]$snapshot.state_version -or
        $report.game_build_id -cne $snapshot.game_build_id -or $report.executable_sha256 -cne $snapshot.source.executable_sha256) {
        throw '报告与当前会话/存档/日期/版本/EXE 不一致，请刷新快照和预览。'
    }
    $preview = $report.action_preview
    if ($preview.sequence_feasible -cne $true -or $preview.blocked_moves.Count -ne 0) { throw '移动序列含阻塞动作，需要重新规划。' }
    $context = @{schema_version=1;sequence_feasible=$true;blocked_moves=@();
        policy=(Read-BoundedJson $PolicyPath);settings=(Read-BoundedJson $PlannerPath)}
    if ($TasksPath) { $context.tasks = Read-BoundedJson $TasksPath }
    $request = @{schema_version=1;request_id=$requestId;execute=$false;
        session_id=$snapshot.source.session_id;save_id=$snapshot.save_id;day=$snapshot.day;
        state_version=$snapshot.state_version;actions=@($preview.actions);planner_context=$context}
    Write-AutoHousePreview $PreviewPath $request
}
$temporary = Join-Path $logs ('request-' + $requestId + '.tmp')
$request | ConvertTo-Json -Depth 100 | Set-Content -LiteralPath $temporary -Encoding utf8NoBOM
Move-Item -LiteralPath $temporary -Destination $pending
$deadline = (Get-Date).AddSeconds($TimeoutSeconds)
$resultPath = Join-Path $logs 'management-result.json'
do {
    if (Test-Path -LiteralPath $resultPath) {
        try { $result = Read-BoundedJson $resultPath } catch { $result = $null }
        if ($result -and $result.request_id -ceq $requestId) {
            $result | ConvertTo-Json -Depth 100
            if (-not $result.success) { throw "规划动作请求失败：$($result.error)" }
            if (-not $Execute) { Write-Host "规划预览：$PreviewPath" }
            return
        }
    }
    Start-Sleep -Milliseconds 200
} while ((Get-Date) -lt $deadline)
throw '未收到运行时结果；不自动重发。请检查管理请求和 processing 文件。'
