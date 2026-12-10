[CmdletBinding()]
param(
    [string]$Python = 'python',
    [string]$Tag = $env:GITHUB_REF_NAME,
    [string]$SafeTag = ''
)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
$repo = $env:GITHUB_REPOSITORY
if ([string]::IsNullOrWhiteSpace($Tag) -or $Tag -cnotmatch '^v[0-9A-Za-z._-]+$') {
    throw 'A version tag (v*) is required.'
}
if ([string]::IsNullOrWhiteSpace($SafeTag)) {
    $SafeTag = $Tag -replace '[/\\:<>*?"|]', '-'
}
if ($repo -notmatch '^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$') {
    throw 'A GitHub owner/repository is required.'
}

function Read-Release {
    $json = & gh release view $Tag --repo $repo --json isDraft,assets
    if ($LASTEXITCODE) { throw "Cannot inspect release $Tag." }
    return ($json | ConvertFrom-Json)
}

function Assert-ReleaseAssets($Release, [switch]$Complete) {
    foreach ($remote in $Release.assets) {
        if ($assetNames -cnotcontains $remote.name) { throw "Unexpected release asset: $($remote.name)" }
    }
    foreach ($file in $assets) {
        $matches = @($Release.assets | Where-Object { $_.name -ceq $file.Name })
        if ($matches.Count -eq 0) {
            if ($Complete) { throw "Release is missing $($file.Name)." }
            continue
        }
        if ($matches.Count -ne 1 -or $matches[0].digest -ne $digests[$file.Name] -or
                [int64]$matches[0].size -ne $file.Length) {
            throw "An existing release asset has different bytes: $($file.Name)"
        }
    }
}

function Size-Label([int64]$Bytes) {
    if ($Bytes -lt 1MB) { $n = $Bytes / 1KB; $unit = 'KiB' }
    else { $n = $Bytes / 1MB; $unit = 'MiB' }
    return $n.ToString('0.##', [Globalization.CultureInfo]::InvariantCulture) + ' ' + $unit
}

function Build-CommitChangelog([string]$CurrentTag) {
    $parts = @()
    $curatedPath = Join-Path $PSScriptRoot ("../docs/release_notes/$CurrentTag.md")
    if (Test-Path -LiteralPath $curatedPath) {
        $curated = (Get-Content -LiteralPath $curatedPath -Raw -Encoding utf8).Trim()
        if ($curated) { $parts += $curated }
    }
    $allTags = @(& git tag -l 'v*' --sort=version:refname 2>$null | Where-Object { $_ -match '^v[0-9]' })
    $idx = [Array]::IndexOf($allTags, $CurrentTag)
    $prevTag = if ($idx -gt 0) { $allTags[$idx - 1] } elseif ($idx -lt 0 -and $allTags.Count -gt 0) { $allTags[-1] } else { '' }
    $range = if ($prevTag) { "$prevTag..$CurrentTag" } else { $CurrentTag }
    $lines = @(& git log --no-merges --format="* %s (%h)" $range 2>$null | Where-Object { -not [string]::IsNullOrWhiteSpace($_) })
    if ($lines.Count -gt 0) {
        $header = if ($prevTag) { "### 提交记录 / Commits ($prevTag -> $CurrentTag)" } else { "### 提交记录 / Commits ($CurrentTag)" }
        $parts += "$header`n" + ($lines -join "`n")
    }
    if ($parts.Count -eq 0) { return '' }
    return ($parts -join "`n`n") + "`n`n"
}

$directory = Join-Path $env:RUNNER_TEMP ('okap-publish-' + [Guid]::NewGuid())
$null = New-Item -ItemType Directory -Path $directory
$artifacts = Join-Path $directory 'artifacts'
$starterDir = Join-Path $directory 'starter'
$fullDir = Join-Path $directory 'full'

foreach ($item in @(
    @{ Base='ok-ap-tray-windows-x64'; Destination=$starterDir }
    @{ Base='ok-ap-optional-components'; Destination=$artifacts }
    @{ Base='ok-ap-full-windows-x64'; Destination=$fullDir }
)) {
    $suffixed = "$($item.Base)-$SafeTag"
    & gh run download $env:GITHUB_RUN_ID --repo $repo --name $suffixed --dir $item.Destination 2>$null
    if ($LASTEXITCODE) {
        & gh run download $env:GITHUB_RUN_ID --repo $repo --name $item.Base --dir $item.Destination
        if ($LASTEXITCODE) { throw "Cannot download the verified artifact $suffixed." }
    }
}

$starter = Get-Item -LiteralPath (Join-Path $starterDir 'ok-ap-tray.exe')
Copy-Item -LiteralPath $starter.FullName -Destination (Join-Path $artifacts $starter.Name) -ErrorAction Stop
$full = Get-Item -LiteralPath (Join-Path $fullDir "ok-ap-lite-$Tag-full-windows-x64.zip")
$index = Get-Item -LiteralPath (Join-Path $artifacts 'components/components.json')
$notices = Get-Item -LiteralPath (Join-Path $artifacts 'THIRD_PARTY_NOTICES.zip')
$license = Get-Item -LiteralPath (Join-Path $PSScriptRoot '../LICENSE')

# Verification reads the starter's resource as data without executing downloaded binaries.
& $Python (Join-Path $PSScriptRoot 'build_distributions.py') --build-dir $artifacts --license $license.FullName --tag $Tag --verify-only $full.FullName
if ($LASTEXITCODE) { throw 'The full ZIP, raw starter or component assets failed release verification.' }

$manifest = Get-Content -LiteralPath $index.FullName -Raw -Encoding utf8 | ConvertFrom-Json
$assets = @($starter, $full, $index, $notices, $license)
$expandedBytes = [int64]$starter.Length + $notices.Length + $license.Length
foreach ($pack in $manifest.packages) {
    $assets += Get-Item -LiteralPath (Join-Path $index.DirectoryName $pack.file)
    $expandedBytes += [int64]$pack.installed_bytes + 64 # SHA-256 store marker
}
$assetNames = @($assets | ForEach-Object Name)
$digests = @{}
foreach ($file in $assets) {
    $digests[$file.Name] = 'sha256:' + (Get-FileHash -LiteralPath $file.FullName).Hash.ToLowerInvariant()
}

$notes = Join-Path $directory 'notes.md'
$base = "https://github.com/$repo/releases/download/$Tag"
$changelogBlock = Build-CommitChangelog $Tag

@'
{7}### 下载说明 / Downloads

* **[最简版 · Minimal EXE (`ok-ap-tray.exe`)]({0}/ok-ap-tray.exe)**（{1}）
  * **中文**：单文件即点即用，内置跳剧情、辅助星结、基础自动收集与自动冲刺；其余高级模块可在「管理 → 功能组件」按需安装至 `%LOCALAPPDATA%\ok-ap-lite\components`。
  * **EN**: Standalone single-file executable with Skip Dialog, Star Link, basic Auto Gather, and Auto Sprint built in (defaults to Simplified Chinese UI until `ui-locales` is installed). Additional modules can be installed on demand via `Manage -> Components`.
* **[完整版 · Offline Full ZIP (`{2}`)]({0}/{2})**（{3}，解压约 / unpacked ~{4}）
  * **中文**：预置全部 8 个离线组件（高级任务、路线与刷闪、视觉与地图定位、原生 SIMD OCR（中英日拉丁 / 韩文双模型）、正则匹配与多语言包），完整解压到可写目录后双击 `ok-ap-tray.exe` 即可运行。
  * **EN**: All 8 verified `.okpkg` components pre-bundled for offline use (Advanced Runtime, Route & Shiny Kibo Hunt, Vision & Map Navigation, Native SIMD OCR with CJK+Latin and Korean models, Regex, and UI Locales). Extract to a writable folder and run `ok-ap-tray.exe`.

[历史版本 / Releases](https://github.com/{5}/releases) · [源码快照 / Source Tree](https://github.com/{5}/tree/{6}) · [组件清单 / Manifest (`components.json`)]({0}/components.json) · [第三方声明 / Notices]({0}/THIRD_PARTY_NOTICES.zip)
'@ -f $base,(Size-Label $starter.Length),$full.Name,(Size-Label $full.Length),(Size-Label $expandedBytes),$repo,$Tag,$changelogBlock |
    Set-Content -Encoding utf8 -LiteralPath $notes

$json = & gh release view $Tag --repo $repo --json isDraft,assets 2>$null
if ($LASTEXITCODE -eq 0) { $release = $json | ConvertFrom-Json }
else {
    $tags = @(& gh api --paginate "repos/$repo/releases?per_page=100" --jq '.[].tag_name')
    if ($LASTEXITCODE -or $tags -ccontains $Tag) { throw "Cannot establish the state of release $Tag." }
    & gh release create $Tag --verify-tag --draft --repo $repo --title "ok-ap-lite $Tag" --notes-file $notes
    if ($LASTEXITCODE) { throw 'Cannot create the draft release.' }
    $release = Read-Release
}
if (-not $release.isDraft) {
    Assert-ReleaseAssets $release -Complete
    Write-Output "Verified existing published release $Tag."
    return
}

Assert-ReleaseAssets $release
foreach ($file in $assets) {
    if ($release.assets.name -ccontains $file.Name) { continue }
    & gh release upload $Tag $file.FullName --repo $repo
    if ($LASTEXITCODE) { throw "Cannot upload $($file.Name)." }
}
$release = Read-Release
Assert-ReleaseAssets $release -Complete
if ($release.isDraft) {
    [string[]]$flags = if ($Tag.Contains('-')) { '--prerelease', '--latest=false' } else { '--latest' }
    & gh release edit $Tag --repo $repo --title "ok-ap-lite $Tag" --notes-file $notes --draft=false @flags
    if ($LASTEXITCODE) { throw 'Cannot publish the verified draft.' }
    $release = Read-Release
    if ($release.isDraft) { throw 'The verified release is still a draft.' }
    Assert-ReleaseAssets $release -Complete
}
Write-Output "Published and verified $Tag with $($assets.Count) assets."
