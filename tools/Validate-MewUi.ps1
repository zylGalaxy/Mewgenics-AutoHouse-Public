[CmdletBinding()]
param([Parameter(Mandatory)][string]$GameExecutable)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Initialize-Utf8.ps1')
$root = Split-Path -Parent $PSScriptRoot
# Signature resolution alone does not establish compatibility with a new EXE.
# Use the same fingerprint as Runtime before either deployment tool writes files.
$identity = Get-Content -Raw -LiteralPath (Join-Path $root 'config/runtime-target.json') -Encoding utf8 | ConvertFrom-Json
$expectedHash = $identity.executable_sha256
if ($expectedHash -notmatch '^[0-9a-fA-F]{64}$') { throw '无法读取 Runtime 目标指纹。' }
$actualHash = (Get-FileHash -LiteralPath $GameExecutable -Algorithm SHA256).Hash
if ($actualHash -ine $expectedHash) {
    throw "游戏 EXE 未经兼容性验收，停止部署（实际 SHA256：$actualHash）。不得仅更新版本号或地址后放行。"
}
$python = Join-Path $root '.tools/build-venv/Scripts/python.exe'
if (!(Test-Path -LiteralPath $python -PathType Leaf)) {
    $python = (Get-Command python.exe -CommandType Application -ErrorAction Stop | Select-Object -First 1).Source
}
$generated = Join-Path $root 'build/validation/mewui'
& $python (Join-Path $root 'tools/Prepare-MewUi.py') --output $generated
if ($LASTEXITCODE -ne 0) { throw '目标 MewUI 适配器生成失败。' }
$header = Join-Path $generated 'mew_ui_api.h'
$validator = Join-Path $root 'third_party/mewgenics-ui-api/re_tools/update_mew_ui_api_offsets.py'
$resolved = & $python $validator $GameExecutable $header --signatures (Join-Path $generated 'signatures.json') --dry-run
if ($LASTEXITCODE -ne 0) { throw '目标游戏的 MewUI 签名解析失败，停止部署。' }
$defines = @{}
foreach ($line in (Get-Content -LiteralPath $header -Encoding utf8)) {
    if ($line -match '^#define\s+(MEW_(?:RVA|OFF|SIZE)_\w+)\s+(0x[0-9A-Fa-f]+|\d+)') {
        $defines[$Matches[1]] = if ($Matches[2].StartsWith('0x')) { [Convert]::ToUInt64($Matches[2].Substring(2),16) } else { [UInt64]$Matches[2] }
    }
}
$count = 0
foreach ($line in $resolved) {
    if ($line -match '^(MEW_(?:RVA|OFF|SIZE)_\w+) = (0x[0-9A-Fa-f]+)') {
        $symbol = $Matches[1]
        $value = [Convert]::ToUInt64($Matches[2].Substring(2),16)
        if (-not $defines.ContainsKey($symbol) -or $defines[$symbol] -ne $value) { throw "MewUI 与目标游戏不匹配：$symbol" }
        ++$count
    }
}
if (-not $count -or $count -ne $defines.Count) { throw 'MewUI 签名验证没有覆盖全部地址/偏移。' }
& $python (Join-Path $root 'tools/Audit-Runtime.py') --exe $GameExecutable
if ($LASTEXITCODE -ne 0) { throw 'Runtime 指令/RTTI 核对失败，停止部署。' }
Write-Host "MewUI 目标版本校验通过：$count 项地址与偏移完全匹配。"
