[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$tag = $env:GITHUB_REF_NAME
$repo = $env:GITHUB_REPOSITORY
if ($env:GITHUB_REF_TYPE -ne 'tag' -or $tag -notmatch '^v[0-9A-Za-z._-]+$') { throw 'A version tag is required.' }
$dir = Join-Path $env:RUNNER_TEMP ('okap-publish-' + [Guid]::NewGuid())
New-Item -ItemType Directory -Path $dir | Out-Null
& gh run download $env:GITHUB_RUN_ID --repo $repo --name ok-ap-tray-windows-x64 --dir $dir
if ($LASTEXITCODE) { throw 'Cannot download the verified starter.' }
& gh run download $env:GITHUB_RUN_ID --repo $repo --name ok-ap-optional-components --dir $dir
if ($LASTEXITCODE) { throw 'Cannot download the verified component artifacts.' }
$index = Get-Item -LiteralPath (Join-Path $dir 'components/components.json')
$manifest = Get-Content -LiteralPath $index.FullName -Raw -Encoding utf8 | ConvertFrom-Json
if ($manifest.release -ne $tag) { throw 'The starter catalog is for another release.' }
$assets = @((Get-Item -LiteralPath (Join-Path $dir 'ok-ap-tray.exe')), $index,
            (Get-Item -LiteralPath (Join-Path $dir 'THIRD_PARTY_NOTICES.zip')),
            (Get-Item -LiteralPath (Join-Path $PSScriptRoot '../LICENSE')))
foreach ($pack in $manifest.packages) {
    if ($pack.file -notmatch '^ok-ap-[a-z-]+-[0-9a-f]{16}\.okpkg$') { throw 'Invalid component asset name.' }
    $item = Get-Item -LiteralPath (Join-Path $index.DirectoryName $pack.file)
    if ($item.Length -ne $pack.download_bytes -or (Get-FileHash -LiteralPath $item.FullName).Hash -ne $pack.sha256) {
        throw "Component does not match the built manifest: $($pack.id)"
    }
    $assets += $item
}
$notes = Join-Path $dir 'notes.md'
@'
下载 `ok-ap-tray.exe` 即可使用基础托盘助手。启用高级任务时选择所需组件，或在「管理 → 功能组件」中安装、修复及移除。

离线使用时可下载对应的 `.okpkg` 文件并选择「本地安装」。组件的下载大小和校验值见 `components.json`，第三方软件声明见 `THIRD_PARTY_NOTICES.zip`。
'@ | Set-Content -Encoding utf8 -LiteralPath $notes
$json = & gh release view $tag --repo $repo --json isDraft,assets 2>$null
if ($LASTEXITCODE -ne 0) {
    & gh release create $tag --verify-tag --draft --repo $repo --title "ok-ap-lite $tag" --notes-file $notes
    if ($LASTEXITCODE) { throw 'Cannot create the draft for this version.' }
    $json = & gh release view $tag --repo $repo --json isDraft,assets
    if ($LASTEXITCODE) { throw 'Cannot inspect the draft.' }
}
$release = $json | ConvertFrom-Json
foreach ($item in $assets) {
    $remote = @($release.assets | Where-Object { $_.name -ceq $item.Name })
    $expected = 'sha256:' + (Get-FileHash -LiteralPath $item.FullName).Hash.ToLowerInvariant()
    if ($remote.Count) {
        if ($remote.Count -ne 1 -or $remote[0].digest -ne $expected) { throw "An existing release asset has different bytes: $($item.Name)" }
    } else {
        & gh release upload $tag $item.FullName --repo $repo
        if ($LASTEXITCODE) { throw "Cannot upload $($item.Name)" }
    }
}
if ($release.isDraft) {
    $flags = if ($tag.Contains('-')) { @('--prerelease', '--latest=false') } else { @('--latest') }
    & gh release edit $tag --repo $repo --draft=false @flags
    if ($LASTEXITCODE) { throw 'Cannot publish the complete release.' }
}
