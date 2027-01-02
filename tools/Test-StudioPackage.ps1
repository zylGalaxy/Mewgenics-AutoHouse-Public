#requires -Version 7.5
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Package,[string]$GameDirectory,
      [Parameter(Mandatory)][string]$Snapshot,[Parameter(Mandatory)][string]$OutputDirectory,
      [string]$OfflineCatalog,[string]$BuildDirectory)
$ErrorActionPreference='Stop'
. "$PSScriptRoot/Initialize-Utf8.ps1"
$base=$ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDirectory)
$Snapshot=(Resolve-Path -LiteralPath $Snapshot).Path
if(Test-Path -LiteralPath $base){throw 'Use a fresh test output directory.'}
if([bool]$OfflineCatalog -eq [bool]$GameDirectory){throw 'Choose either -OfflineCatalog or -GameDirectory.'}
if($OfflineCatalog){
    $catalog=(Resolve-Path -LiteralPath $OfflineCatalog).Path
    if(!$base.StartsWith((Split-Path $PSScriptRoot)+'\build\',[StringComparison]::OrdinalIgnoreCase)){
        throw 'Choose a fresh directory under build/ for offline tests.'
    }
}else{
    $game=(Resolve-Path -LiteralPath $GameDirectory).Path
    if($base.StartsWith($game.TrimEnd('\')+'\',[StringComparison]::OrdinalIgnoreCase)){throw 'Test directory cannot be inside the game.'}
}
[IO.Compression.ZipFile]::ExtractToDirectory((Resolve-Path -LiteralPath $Package).Path,$base)
$directories=@(Get-ChildItem -LiteralPath $base -Directory)
if($directories.Count -ne 1 -or $directories[0].Name -notin 'AutoHouse','AutoHouse-user','AutoHouse-developer'){throw 'Invalid archive root'}
$bundle=$directories[0].FullName
$manifest=Get-Content "$bundle/package.json" -Raw|ConvertFrom-Json
$files=@(Get-ChildItem -LiteralPath $bundle -Recurse -File)
if($files.Count -ne $manifest.files.Count+1){throw 'File list mismatch'}
foreach($entry in $manifest.files){
    if($entry.path -match '(^|/)(local|references|\.\.)/|\.(sav|gpak)$' -or
        (Get-FileHash -LiteralPath "$bundle/$($entry.path)").Hash -cne $entry.sha256){throw "Unexpected package file $($entry.path)"}
}
foreach($dep in $manifest.dependencies){
    foreach($license in $dep.license_files){
        if(!(Test-Path -LiteralPath "$bundle/$($dep.path)/$license" -PathType Leaf)){throw 'Missing license'}
    }
}
if($manifest.edition){
    $actual=& "$bundle/build/autohouse/Release/AutoHouseReview.exe" | ConvertFrom-Json
    if($LASTEXITCODE -or $actual.edition -cne $manifest.edition -or $manifest.revision.Length -ne 40){throw 'Edition mismatch'}
    if($manifest.package_revision -and $manifest.package_revision -cnotmatch '^[0-9a-f]{40}$'){throw 'Invalid package revision'}
    if($BuildDirectory){
        $header=Get-Content -LiteralPath "$BuildDirectory/generated/autohouse/version.h" -Raw
        if($header -notmatch 'AUTOHOUSE_REVISION "([a-f0-9]{7,40})"' -or !$manifest.revision.StartsWith($Matches[1])){
            throw 'Package source revision differs from runtime build'
        }
        foreach($entry in $manifest.files.Where({$_.path.StartsWith('build/autohouse/Release/')})){
            $binary=Join-Path "$BuildDirectory/Release" (Split-Path $entry.path -Leaf)
            if((Get-FileHash -LiteralPath $binary).Hash -cne $entry.sha256){throw 'Wrong build payload'}
        }
    }
    if($manifest.edition -eq 'user'){
        if(!$OfflineCatalog){throw 'User package self-test requires an offline catalog'}
        if($manifest.files.path -match 'Deploy-|Probe|Benchmark|Replay|studio/|m6-.*example|\.sav$'){throw 'Development payload in player bundle'}
        if($actual.features.test_food_refill.level -ne 'off' -or $actual.features.box_transfer.level -ne 'off'){throw 'Experimental capability exposed'}
        $output=& pwsh -NoProfile -File "$bundle/tools/Start-Player.ps1" -Action report -Snapshot $Snapshot
        if($LASTEXITCODE -or ($output|ConvertFrom-Json).planning_runs -ne 0){throw 'Portable roster failed'}
        & python -B -X utf8 "$PSScriptRoot/tests/test_player_package.py" $bundle
        if($LASTEXITCODE){throw 'Installation self-test failed'}
        Write-Output "Verified user package: $($manifest.files.Count) files"
        return
    }
}
if($manifest.edition -eq 'developer'){
    foreach($name in 'entry','rail','column','menu','narrow'){
        if(!(Test-Path -LiteralPath "$bundle/tools/gui-concepts/skin/$name.png")){throw 'Missing candidate strip art'}
    }
}
if($OfflineCatalog){
    Write-Output 'Offline catalog mode. Skipping game resource extraction, deployment and rollback.'
}else{
    & "$bundle/tools/New-LocalCatalog.ps1" -GameDirectory $game -OutputDirectory "$base/本机目录"
    $catalog="$base/本机目录/catalog.json"
    $test=[IO.Directory]::CreateDirectory("$base/隔离安装").FullName
    Copy-Item -LiteralPath "$game/Mewgenics.exe" -Destination $test
    & "$bundle/tools/Deploy-DevMod.ps1" -GameDirectory $test -CatalogPath $catalog
    $record=@(Get-ChildItem -LiteralPath "$bundle/local/deployments" -Filter manifest.json -Recurse -File)
    if($record.Count -ne 1 -or !(Test-Path -LiteralPath "$test/version.dll")){throw 'No isolated deployment'}
    & "$bundle/tools/Restore-DevDeployment.ps1" -ManifestPath $record[0].FullName
    if(@(Get-ChildItem -LiteralPath $test -Recurse -File).Count -ne 1 -or !(Test-Path -LiteralPath "$test/Mewgenics.exe")){throw 'Isolated rollback failed'}
}
& pwsh -NoProfile -STA -File "$bundle/tools/studio/Collection.ps1" -Snapshot $Snapshot -SelfTest
if($LASTEXITCODE -ne 0){throw 'Packaged collection test failed'}
& pwsh -NoProfile -STA -File "$bundle/tools/studio/Start-AutoHouse.ps1" -Catalog $catalog -Snapshot $Snapshot -SelfTest
if($LASTEXITCODE -ne 0){throw 'Packaged Studio test failed'}
$reports=@(Get-ChildItem -LiteralPath "$bundle/local/studio" -Filter result.json -Recurse -File |
    Where-Object {Select-String -LiteralPath $_.FullName -Pattern '"attribute_comparison"' -Quiet})
if($reports.Count -ne 1){throw 'Expected one furniture report'}
$folder=$reports[0].DirectoryName
& python -X utf8 "$bundle/tools/Verify-Furniture.py" (Join-Path (Split-Path $folder) 'snapshot.json') "$folder/planner.json" $reports[0].FullName
if($LASTEXITCODE){throw 'Furniture report validation failed'}
$preview=@(Get-ChildItem -LiteralPath "$bundle/local/studio" -Recurse -Filter 'offline-preview.json' -File)
if($preview.Count){
    if($preview.Count -ne 1){throw 'Ambiguous single-cat preview'}
    if(!$BuildDirectory){$BuildDirectory=Join-Path (Split-Path $PSScriptRoot) 'build/autohouse'}
    $replay=Join-Path $BuildDirectory 'Release/disposition_tests.exe'
    & $replay (Join-Path $preview[0].DirectoryName 'snapshot.json') $preview[0].FullName
    if($LASTEXITCODE -ne 0){throw 'Single-cat archive review failed'}
}else{Write-Host 'No eligible resident in this archive. Single-cat replay not exercised.'}
$settings=@(Get-ChildItem -LiteralPath "$bundle/local/studio" -Filter settings.json -Recurse -File |
    Where-Object { $_.Directory.Name -eq 'steamcampaign03.sav' })
if($settings.Count -ne 1){throw 'Expected an isolated third-slot settings profile'}
$compiler="$bundle/build/autohouse/Release/AutoHouseStudio.exe"
$rules="$bundle/config/rules-27561992.json"
foreach($case in 'save','catalog','manual','exemption','duplicate'){
    $config=Get-Content -LiteralPath $settings[0].FullName -Raw | ConvertFrom-Json -AsHashtable
    switch($case){
        save {$config.save_id='steamcampaign01.sav'}
        catalog {$config.catalog_version='different resource revision'}
        manual {($config.planner.rooms.Where({$_.id -ceq 'Floor1_Small'}))[0].role='breeding'}
        exemption {$config.planner.rooms[0].exemption='exempt';$config.planner.rooms[0].evidence='manual'}
        duplicate {$config.policy.profiles+=@($config.policy.profiles[0])}
    }
    $inputFile="$base/$case.json"
    $resultFile="$base/$case-result.json"
    $config | ConvertTo-Json -Depth 50 | Set-Content -LiteralPath $inputFile -Encoding utf8
    $message=& $compiler $Snapshot $catalog $rules $resultFile $inputFile 2>&1
    if($LASTEXITCODE -eq 0 -or (Test-Path -LiteralPath $resultFile)){throw "Accepted invalid configuration $case"}
    Write-Output "Rejected $case · $message"
}
Write-Output "Verified $($manifest.files.Count) files and $($manifest.dependencies.Count) dependencies"
