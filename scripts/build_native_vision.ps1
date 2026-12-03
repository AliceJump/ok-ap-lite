[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Python,
    [Parameter(Mandatory)][string]$OutputDirectory,
    [string]$Zig,
    [string]$OpenCvSource = $env:OKAP_OPENCV_SOURCE,
    [ValidateRange(1, 32)][int]$Jobs = 2
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$out = [IO.Path]::GetFullPath($OutputDirectory)
$cache = Join-Path $out 'native-vision'
$include = Join-Path $out 'include'
$null = New-Item -ItemType Directory -Path $cache, $include -Force
$pythonExe = (Get-Command $Python -CommandType Application | Select-Object -First 1).Source

function BuildTool([string]$name) {
    $local = Join-Path (Split-Path $pythonExe) $name
    if (Test-Path -LiteralPath $local -PathType Leaf) { return $local }
    $command = Get-Command $name -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($command) { return $command.Source }
    throw "$name is required to build the native vision module. Install requirements-build.txt."
}
$cmake = BuildTool 'cmake.exe'
$ninja = (BuildTool 'ninja.exe').Replace('\', '/')

$commit = '49486f61fb25722cbcf586b7f4320921d46fb38e'
$sha256 = '8F00B42869AB2836BE36090F6631AE4C38BA59171E22A69A8E0F92F8EF1771D4'
if (!$OpenCvSource) {
    $OpenCvSource = Join-Path $cache "opencv-$commit"
    if (!(Test-Path -LiteralPath (Join-Path $OpenCvSource 'modules/core/include/opencv2/core/version.hpp'))) {
        $archive = Join-Path $cache "opencv-$commit.tar.gz"
        if (!(Test-Path -LiteralPath $archive) -or (Get-FileHash -LiteralPath $archive).Hash -ne $sha256) {
            & curl.exe --fail --silent --show-error --location --retry 2 --output $archive "https://codeload.github.com/opencv/opencv/tar.gz/$commit"
            if ($LASTEXITCODE -or (Get-FileHash -LiteralPath $archive).Hash -ne $sha256) {
                throw 'OpenCV source archive verification failed.'
            }
        }
        & tar.exe -xzf $archive -C $cache
        if ($LASTEXITCODE) { throw 'OpenCV source extraction failed.' }
    }
}
$OpenCvSource = (Resolve-Path -LiteralPath $OpenCvSource).Path.Replace('\', '/')
& $pythonExe (Join-Path $PSScriptRoot 'generate_jenga_assets.py') --include $include
if ($LASTEXITCODE) { throw 'Jenga resource generation failed.' }
& $pythonExe (Join-Path $PSScriptRoot 'generate_daily_templates.py') --output (Join-Path $include 'daily_templates.inc')
if ($LASTEXITCODE) { throw 'Daily template generation failed.' }

$compiler = if ($Zig) { 'zig' } else { 'msvc' }
$build = Join-Path $cache $compiler
$options = @('-S', (Join-Path $root 'src/jenga/vision'), '-B', $build, '-G', 'Ninja',
             "-DCMAKE_MAKE_PROGRAM=$ninja", '-DCMAKE_BUILD_TYPE=Release',
             "-DOKAP_OPENCV_SOURCE=$OpenCvSource", "-DOKAP_OUTPUT_DIRECTORY=$($out.Replace('\', '/'))",
             "-DOKAP_GENERATED_INCLUDE=$($include.Replace('\', '/'))")
if ($Zig) {
    $binary = (Get-Command $Zig -CommandType Application | Select-Object -First 1).Source
    $wrappers = Join-Path $cache 'zig-tools'
    $null = New-Item -ItemType Directory -Path $wrappers -Force
    foreach ($entry in @(@('c', 'cc -target x86_64-windows-gnu'), @('cxx', 'c++ -target x86_64-windows-gnu'), @('ar', 'ar'), @('ranlib', 'ranlib'), @('rc', 'rc'))) {
        $wrapper = Join-Path $wrappers ($entry[0] + '.cmd')
        $body = '@"' + $binary + '" ' + $entry[1] + ' %*'
        if (!(Test-Path -LiteralPath $wrapper) -or (Get-Content -LiteralPath $wrapper -Raw).TrimEnd() -ne $body) {
            Set-Content -LiteralPath $wrapper -Value $body -Encoding Ascii
        }
    }
    $wrappers = $wrappers.Replace('\', '/')
    $options += @("-DCMAKE_C_COMPILER=$wrappers/c.cmd", "-DCMAKE_CXX_COMPILER=$wrappers/cxx.cmd",
                  "-DCMAKE_AR=$wrappers/ar.cmd", "-DCMAKE_RANLIB=$wrappers/ranlib.cmd",
                  "-DCMAKE_RC_COMPILER=$wrappers/rc.cmd")
} else {
    $options += @('-DCMAKE_C_COMPILER=cl', '-DCMAKE_CXX_COMPILER=cl')
}
& $cmake @options
if ($LASTEXITCODE) { throw 'Native vision CMake configuration failed.' }
& $cmake --build $build --config Release --target okap_vision --parallel $Jobs
if ($LASTEXITCODE) { throw 'Native vision build failed.' }
$dll = Join-Path $out 'okap-vision.dll'
$hash = (Get-FileHash -LiteralPath $dll -Algorithm SHA256).Hash.ToLowerInvariant()
$identity = Join-Path $include 'vision_build_id.h'
$bytes = (Get-Item -LiteralPath $dll).Length
$define = @('#pragma once', ('#define OKAP_VISION_BUILD_ID L"' + $hash + '"'),
            ('#define OKAP_VISION_SHA256 "' + $hash + '"'), ('#define OKAP_VISION_BYTES ' + $bytes + 'ULL')) -join [Environment]::NewLine
if (!(Test-Path -LiteralPath $identity) -or (Get-Content -LiteralPath $identity -Raw).TrimEnd() -ne $define) {
    Set-Content -LiteralPath $identity -Value $define -Encoding ascii
}
$package = Join-Path $out 'component-input/vision'
$notices = Join-Path $package 'licenses'
$null = New-Item -ItemType Directory -Force -Path $notices
Copy-Item -LiteralPath $dll -Destination (Join-Path $package 'okap-vision.dll') -Force
Copy-Item -LiteralPath (Join-Path $root 'LICENSE') -Destination (Join-Path $package 'LICENSE.txt') -Force
Get-ChildItem -File -LiteralPath (Join-Path $root 'src/jenga/vision/licenses') -Filter '*.txt' |
    Copy-Item -Destination $notices -Force
Copy-Item -LiteralPath (Join-Path $root 'src/map/vision/licenses/OpenCV-map-module-notices.txt') -Destination $notices -Force
Get-ChildItem -File -LiteralPath (Join-Path $root 'third_party/notices') -Filter 'OpenCV-*.txt' |
    Copy-Item -Destination $notices -Force
