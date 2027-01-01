[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$GameDirectory,
    [string]$PolicyPath,
    [string]$TasksPath,
    [string[]]$CatIds,
    [Parameter(Mandatory)][string]$PreviewPath,
    [switch]$Execute,
    [ValidateRange(1,120)][int]$TimeoutSeconds = 60
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Initialize-Utf8.ps1')
. (Join-Path $PSScriptRoot 'Assert-ManagementPreview.ps1')
function Read-TaskJson([string]$Path) {
    if ((Get-Item -LiteralPath $Path).Length -gt 64MB) { throw 'JSON 输入超过 64 MiB。' }
    Get-Content -Raw -LiteralPath $Path -Encoding utf8 | ConvertFrom-Json -AsHashtable
}
$logs = Join-Path (Resolve-Path -LiteralPath $GameDirectory).Path 'mod_logs/autohouse'
$pending = Join-Path $logs 'management-request.json'
$processing = Join-Path $logs 'management-processing.json'
if ((Test-Path -LiteralPath $pending) -or (Test-Path -LiteralPath $processing)) { throw '上一管理请求尚未完成；禁止自动重发。' }
$snapshot = Read-TaskJson (Join-Path $logs 'live-house.json')
if ($snapshot.management_ready -cne $true) { throw '完整猫舍管理未就绪。' }
if ($Execute) {
    $request = Read-TaskJson $PreviewPath
    Assert-AutoHousePreview $request $snapshot Disposition
    if ($PolicyPath -or $TasksPath -or $CatIds.Count) { throw '执行阶段不能替换已预览的策略、任务或目标。' }
    $request.execute = $true
} else {
    if (-not $PolicyPath -or -not $CatIds.Count) { throw '预览需要明确 -PolicyPath 和 -CatIds。' }
    if (Test-Path -LiteralPath $PreviewPath) { throw '请使用新的 PreviewPath，保留已有文件。' }
    $ids = @($CatIds | Select-Object -Unique)
    if ($ids.Count -ne $CatIds.Count -or $ids.Count -gt 512 -or @($ids | Where-Object { -not $_ }).Count) { throw '目标 ID 为空、重复或超过预算。' }
    $tasks = if ($TasksPath) { Read-TaskJson $TasksPath } else { @{schema_version=1;save_id=$snapshot.save_id;tasks=@()} }
    $request = [ordered]@{schema_version=1;request_id=[guid]::NewGuid().ToString('N');execute=$false;
        session_id=$snapshot.source.session_id;save_id=$snapshot.save_id;day=$snapshot.day;state_version=$snapshot.state_version;
        actions=@($ids | ForEach-Object { @{kind='DiscardLiveCat';subject_id=$_} });
        selection_context=@{schema_version=1;policy=(Read-TaskJson $PolicyPath);tasks=$tasks}}
    Write-AutoHousePreview $PreviewPath $request
}
$request.request_id = [guid]::NewGuid().ToString('N')
$temporary = Join-Path $logs ('disposition-' + $request.request_id + '.tmp')
$request | ConvertTo-Json -Depth 100 | Set-Content -LiteralPath $temporary -Encoding utf8NoBOM
Move-Item -LiteralPath $temporary -Destination $pending
$deadline = (Get-Date).AddSeconds($TimeoutSeconds)
do {
    $resultPath = Join-Path $logs 'management-result.json'
    if (Test-Path -LiteralPath $resultPath) {
        try { $result = Read-TaskJson $resultPath } catch { $result = $null }
        if ($result -and $result.request_id -ceq $request.request_id) {
            $result | ConvertTo-Json -Depth 100
            if ($result.success -cne $true) { throw "处置请求未成功：$($result.error)" }
            return
        }
    }
    Start-Sleep -Milliseconds 200
} while ((Get-Date) -lt $deadline)
throw '尚未收到最终回执；不要重发请求，先检查 processing 文件和同一 request_id 的结果。'
