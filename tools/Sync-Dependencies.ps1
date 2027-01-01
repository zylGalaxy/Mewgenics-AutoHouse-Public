[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Initialize-Utf8.ps1')
$projectRoot = Split-Path -Parent $PSScriptRoot
$manifest = Get-Content -Raw -Encoding UTF8 (Join-Path $projectRoot 'dependencies.lock.json') | ConvertFrom-Json
foreach ($repo in $manifest.repositories) {
    $destination = Join-Path $projectRoot $repo.path
    $fresh = -not (Test-Path -LiteralPath $destination)
    if ($fresh) {
        & git clone --no-checkout $repo.url $destination
        if ($LASTEXITCODE -ne 0) { throw "Clone failed: $($repo.path)" }
    }
    # Never let git -C walk up to the project when a download left an empty directory.
    if (-not (Test-Path -LiteralPath (Join-Path $destination '.git'))) {
        throw "Not a dependency repository: $destination"
    }
    $remote = & git -C $destination remote get-url origin
    if ($LASTEXITCODE -ne 0 -or $remote -ne $repo.url) { throw "Unexpected repository: $destination" }
    # A new --no-checkout clone has an empty index, reported as staged deletions.
    if (-not $fresh) {
        $changes = & git -C $destination status --porcelain --ignore-submodules=all
        if ($LASTEXITCODE -ne 0 -or $changes) { throw "Repository has local changes: $destination" }
    }
    & git -C $destination cat-file -e "$($repo.commit)^{commit}" 2>$null
    if ($LASTEXITCODE -ne 0) {
        & git -C $destination fetch origin $repo.commit
        if ($LASTEXITCODE -ne 0) { throw "Locked commit unavailable: $($repo.path)" }
    }
    & git -C $destination checkout --detach $repo.commit
    if ($LASTEXITCODE -ne 0) { throw "Checkout failed: $($repo.path)" }
    Write-Host "Ready: $($repo.path) @ $($repo.commit)"
}
