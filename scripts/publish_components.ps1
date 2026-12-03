[CmdletBinding()]
param([string]$Python = 'python')

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
$tag = $env:GITHUB_REF_NAME
$repo = $env:GITHUB_REPOSITORY
if ($env:GITHUB_REF_TYPE -ne 'tag' -or $tag -cnotmatch '^v[0-9A-Za-z._-]+$') { throw 'A version tag is required.' }
if ($repo -notmatch '^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$') { throw 'A GitHub owner/repository is required.' }

function Read-Release {
    $json = & gh release view $tag --repo $repo --json isDraft,assets
    if ($LASTEXITCODE) { throw "Cannot inspect release $tag." }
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

$directory = Join-Path $env:RUNNER_TEMP ('okap-publish-' + [Guid]::NewGuid())
$null = New-Item -ItemType Directory -Path $directory
$artifacts = Join-Path $directory 'artifacts'
$starterDir = Join-Path $directory 'starter'
$fullDir = Join-Path $directory 'full'
# Download only the independently verified artifacts from this workflow run.
foreach ($item in @(
    @{ Name='ok-ap-tray-windows-x64'; Destination=$starterDir }
    @{ Name='ok-ap-optional-components'; Destination=$artifacts }
    @{ Name='ok-ap-full-windows-x64'; Destination=$fullDir }
)) {
    & gh run download $env:GITHUB_RUN_ID --repo $repo --name $item.Name --dir $item.Destination
    if ($LASTEXITCODE) { throw "Cannot download the verified artifact $($item.Name)." }
}
$starter = Get-Item -LiteralPath (Join-Path $starterDir 'ok-ap-tray.exe')
Copy-Item -LiteralPath $starter.FullName -Destination (Join-Path $artifacts $starter.Name) -ErrorAction Stop
$full = Get-Item -LiteralPath (Join-Path $fullDir "ok-ap-lite-$tag-full-windows-x64.zip")
$index = Get-Item -LiteralPath (Join-Path $artifacts 'components/components.json')
$notices = Get-Item -LiteralPath (Join-Path $artifacts 'THIRD_PARTY_NOTICES.zip')
$license = Get-Item -LiteralPath (Join-Path $PSScriptRoot '../LICENSE')
$showcaseSource = Join-Path $PSScriptRoot '../docs/showcase.mp4'
$showcase = $null
if (Test-Path -LiteralPath $showcaseSource) {
    $showcaseCopy = Join-Path $directory "ok-ap-lite-$tag-showcase.mp4"
    Copy-Item -LiteralPath $showcaseSource -Destination $showcaseCopy -ErrorAction Stop
    $showcase = Get-Item -LiteralPath $showcaseCopy
}
# Verification here reads the starter's resource as data. Nothing downloaded from the build is executed.
& $Python (Join-Path $PSScriptRoot 'build_distributions.py') --build-dir $artifacts --license $license.FullName --tag $tag --verify-only $full.FullName
if ($LASTEXITCODE) { throw 'The full ZIP, raw starter or component assets failed release verification.' }
$manifest = Get-Content -LiteralPath $index.FullName -Raw -Encoding utf8 | ConvertFrom-Json
$assets = @($starter, $full, $index, $notices, $license)
if ($showcase) { $assets += $showcase }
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
$base = "https://github.com/$repo/releases/download/$tag"
$showcaseNote = if ($showcase) {
    "`n`n**[实机界面演示视频（1080p60）]({0}/{1})**（{2}）。原生渲染展示圆环转盘分类顶栏、180px 紧凑左省略与 `!` 悬停提示、96dp 多行正则校验卡片、五态零圆点联动胶囊及暗夜 / 珍珠浅色纯配置热切换。" -f $base,$showcase.Name,(Size-Label $showcase.Length)
} else { '' }
@'
**[下载最简版 EXE]({0}/ok-ap-tray.exe)**（{1}）。双击后静默进入托盘，点图标开启跳剧情、辅助星结、按图标拾取或连续冲刺。其他功能可按需安装，组件默认存入 `%LOCALAPPDATA%\ok-ap-lite\components`。

**[下载完整版 ZIP]({0}/{2})**（{3}，解压后约 {4}）。八个组件已预装，完整解压后双击 `ok-ap-tray.exe`，即可离线使用自动战斗、家园订单、地图定位和多语种 OCR。功能按需加载，请保留同级 `components` 目录。{7}

[独立源码](https://github.com/{5}/tree/{6}) · [组件清单及 SHA-256]({0}/components.json) · [第三方声明]({0}/THIRD_PARTY_NOTICES.zip) · [原版 ok-ap](https://github.com/longer-sausage/ok-ap)
'@ -f $base,(Size-Label $starter.Length),$full.Name,(Size-Label $full.Length),(Size-Label $expandedBytes),$repo,$tag,$showcaseNote |
    Set-Content -Encoding utf8 -LiteralPath $notes

$json = & gh release view $tag --repo $repo --json isDraft,assets 2>$null
if ($LASTEXITCODE -eq 0) { $release = $json | ConvertFrom-Json }
else {
    # A failed lookup may be an API or authentication error. Confirm absence with
    # a successful independent read before creating anything.
    $tags = @(& gh api --paginate "repos/$repo/releases?per_page=100" --jq '.[].tag_name')
    if ($LASTEXITCODE -or $tags -ccontains $tag) { throw "Cannot establish the state of release $tag." }
    & gh release create $tag --verify-tag --draft --repo $repo --title "ok-ap-lite $tag" --notes-file $notes
    if ($LASTEXITCODE) { throw 'Cannot create the draft release.' }
    $release = Read-Release
}
if (-not $release.isDraft) {
    Assert-ReleaseAssets $release -Complete
    Write-Output "Verified existing published release $tag."
    return
}

# Validate every existing file before uploading a missing one. A failed upload
# leaves a draft that can be resumed without replacing an already uploaded asset.
Assert-ReleaseAssets $release
foreach ($file in $assets) {
    if ($release.assets.name -ccontains $file.Name) { continue }
    & gh release upload $tag $file.FullName --repo $repo
    if ($LASTEXITCODE) { throw "Cannot upload $($file.Name)." }
}
$release = Read-Release
Assert-ReleaseAssets $release -Complete
if ($release.isDraft) {
    [string[]]$flags = if ($tag.Contains('-')) { '--prerelease', '--latest=false' } else { '--latest' }
    & gh release edit $tag --repo $repo --title "ok-ap-lite $tag" --notes-file $notes --draft=false @flags
    if ($LASTEXITCODE) { throw 'Cannot publish the verified draft.' }
    $release = Read-Release
    if ($release.isDraft) { throw 'The verified release is still a draft.' }
    Assert-ReleaseAssets $release -Complete
}
Write-Output "Published and verified $tag with $($assets.Count) assets."
