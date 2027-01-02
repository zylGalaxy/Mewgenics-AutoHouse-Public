#requires -Version 7.5
[CmdletBinding()]
param([Parameter(Mandatory)][string]$OutputDirectory,
    [ValidateSet('user')][string]$Edition='user',
    [string]$BuildDirectory, [string]$PythonArchive)
$ErrorActionPreference='Stop'
. "$PSScriptRoot/Initialize-Utf8.ps1"
$root=Split-Path $PSScriptRoot
$out=$ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDirectory)
if(Test-Path -LiteralPath $out){throw '请选择新的输出目录，避免夹带旧文件。'}
$target=Get-Content "$root/config/runtime-target.json" -Raw | ConvertFrom-Json -AsHashtable
$lock=Get-Content "$root/dependencies.lock.json" -Raw | ConvertFrom-Json -AsHashtable
$dependencies=@($lock.repositories.Where({$_.role -ceq 'dependency'}))
if(!$BuildDirectory){$BuildDirectory="$root/build/autohouse"}
$build=(Resolve-Path -LiteralPath $BuildDirectory).Path
if(Select-String -LiteralPath "$build/CMakeCache.txt" -Pattern '^AUTOHOUSE_QA_RUNTIME:BOOL=ON$' -Quiet){throw '禁止打包验收专用构建。'}
$capabilities=& "$build/Release/AutoHouseReview.exe" | ConvertFrom-Json -AsHashtable
if($LASTEXITCODE -or $capabilities.edition -cne $Edition){throw '构建版本与选定包不匹配。'}
$versionHeader=Get-Content -LiteralPath "$build/generated/autohouse/version.h" -Raw
if($versionHeader -notmatch 'AUTOHOUSE_REVISION "([a-f0-9]{7,40})"'){throw '缺少编译版本。'}
$sourceRevision=git -C $root rev-parse --verify "$($Matches[1])^{commit}"
if($LASTEXITCODE -or $sourceRevision.Length -ne 40){throw '不能核实编译时源码版本。'}
if($versionHeader -notmatch 'AUTOHOUSE_VERSION "([0-9.]+)"'){throw '缺少发行版本。'}
$runtimeVersion=$Matches[1]
$binaries=@('AutoHouse.dll','version.dll','AutoHouseReview.exe','AutoHousePlan.exe','AutoHouseFurniture.exe','AutoHousePopulation.exe','AutoHouseExpedition.exe')
$entries=@('tools/Launcher.py','tools/Start-Player.ps1','tools/Player.py','tools/house/install.py','tools/Initialize-Utf8.ps1',
        'tools/Install-SetDisplay.ps1','tools/Build-SetDisplay.py','tools/Build-Catalog.py','tools/Extract-Catalog.py',
        'config/rules-27561992.json','docs/PLAYER.md')
$entries+=@('tools/Desk.py','tools/Start-Desk.ps1','tools/desk/index.html','tools/desk/desk.js',
    'tools/desk/desk.css','tools/desk/furniture.json','docs/DESK.md')
$entries+=@('THIRD_PARTY_NOTICES.md','tools/House.py','tools/house/__init__.py','tools/house/daily.py',
    'tools/house/storage.py','tools/house/player_actions.py','tools/house/targets.py','tools/house/batches.py','tools/house/reconciliation.py','docs/OFFLINE_REPORTS.md')
foreach($dep in $dependencies){
    $revision=git -C "$root/$($dep.path)" rev-parse HEAD
    if($LASTEXITCODE -ne 0 -or $revision -cne $dep.commit){throw "依赖版本不符 $($dep.path)"}
    foreach($license in $dep.license_files){$entries+="$($dep.path)/$license"}
}
foreach($binary in $binaries){
    $entries+="build/autohouse/Release/$binary"
}
$name="AutoHouse-$Edition"
$bundle=Join-Path $out $name
foreach($rel in $entries){
    if($rel -notmatch '^[A-Za-z0-9_./-]+$' -or $rel.Contains('..') -or $rel.StartsWith('/')){throw "无效打包路径 $rel"}
    $dest=Join-Path $bundle $rel
    [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($dest))
    $source=if($rel.StartsWith('build/autohouse/Release/')){Join-Path "$build/Release" (Split-Path $rel -Leaf)}else{Join-Path $root $rel}
    [IO.File]::Copy($source,$dest)
}
if($Edition -eq 'user'){
    if(!$PythonArchive){
        $PythonArchive=Join-Path $out 'python-3.13.12-embed-amd64.zip'
        Invoke-WebRequest 'https://www.python.org/ftp/python/3.13.12/python-3.13.12-embed-amd64.zip' -OutFile $PythonArchive
    }
    if((Get-FileHash -LiteralPath $PythonArchive).Hash -ne '76F238F606250C87C6BEAC75DCCD35EE99070A13490555936ABB6CB64ECCE3D0'){throw '嵌入运行环境校验失败'}
    Expand-Archive -LiteralPath $PythonArchive -DestinationPath "$bundle/runtime"
    @('python313.zip','.','../tools') | Set-Content -LiteralPath "$bundle/runtime/python313._pth" -Encoding ascii
    foreach($file in (Get-ChildItem "$bundle/runtime" -File)){$entries+="runtime/$($file.Name)"}
    Copy-Item -LiteralPath "$build/Release/AutoHouseLauncher.exe" -Destination "$bundle/AutoHouse.exe"
    $entries+='AutoHouse.exe'
    Copy-Item -LiteralPath "$root/docs/PLAYER.md" -Destination "$bundle/START-HERE.txt"
    $entries+='START-HERE.txt'
}
$packageRevision=git -C $root rev-parse --verify HEAD
if($LASTEXITCODE -or $packageRevision.Length -ne 40){throw '无法核对随包脚本版本。'}
$manifest=[ordered]@{schema_version=1;package_revision=$packageRevision;edition=$Edition;config_schema=1;ledger_schema=1;revision=$sourceRevision
    version=$runtimeVersion;capabilities=$capabilities;configuration='Release';game_build_id=$target.game_build_id;executable_sha256=$target.executable_sha256
    dependencies=$dependencies;files=@(foreach($rel in $entries){@{path=$rel;sha256=(Get-FileHash -LiteralPath "$bundle/$rel").Hash}})}
$manifest | ConvertTo-Json -Depth 12 | Set-Content -LiteralPath "$bundle/package.json" -Encoding utf8
$archive=Join-Path $out "$name.zip"
[IO.Compression.ZipFile]::CreateFromDirectory($bundle,$archive,[IO.Compression.CompressionLevel]::Optimal,$true)
Write-Output $archive
