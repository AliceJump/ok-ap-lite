[CmdletBinding()]
param(
    [string]$Python,
    [string]$Zig,
    [string]$OcrCache = $env:OKAP_OCR_CACHE,
    [switch]$Test
)

$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$source = Join-Path $root 'src'
$out = Join-Path $root 'build'
$include = Join-Path $out 'include'
New-Item -ItemType Directory -Force $include | Out-Null

if (!$Python) {
    $local = Join-Path $root '.venv/Scripts/python.exe'
    $Python = if (Test-Path -LiteralPath $local) { $local } else { 'python' }
}
$pythonExe = Get-Command $Python -CommandType Application -ErrorAction Stop | Select-Object -First 1 -ExpandProperty Source
& $pythonExe (Join-Path $root 'scripts/generate_templates.py') --output (Join-Path $include 'templates.inc')
if ($LASTEXITCODE) { throw 'Template generation failed. Install requirements-build.txt in the build environment.' }

Copy-Item -LiteralPath (Join-Path $root 'assets/tray.ico') -Destination (Join-Path $out 'tray.ico')
$rc = Join-Path $out 'tray.rc'

if (!$Zig -and !(Get-Command cl.exe -ErrorAction SilentlyContinue)) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
    if (Test-Path -LiteralPath $vswhere) {
        $install = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        if ($install) {
            & "$install/Common7/Tools/Launch-VsDevShell.ps1" -Arch amd64 -HostArch amd64 -SkipAutomaticLocation
        }
    }
    if (!(Get-Command cl.exe -ErrorAction SilentlyContinue)) { $Zig = 'zig' }
}
if ($Zig) {
    $Zig = Get-Command $Zig -CommandType Application -ErrorAction Stop | Select-Object -First 1 -ExpandProperty Source
}

& (Join-Path $root 'scripts/build_native_vision.ps1') -Python $pythonExe -Zig $Zig -OutputDirectory $out
if (!$OcrCache) { $OcrCache = Join-Path $out 'ocr-downloads' }
& $pythonExe (Join-Path $root 'scripts/prepare_ocr.py') --output (Join-Path $out 'ocr') --cache $OcrCache
if ($LASTEXITCODE) { throw 'Preparing the OCR resources failed.' }
@('1 ICON "tray.ico"', '1100 RCDATA "okap-vision.dll"', '#include "ocr-packed.rc"') |
    Set-Content -LiteralPath $rc -Encoding ascii
$visionRc = Join-Path $out 'vision.rc'
'1100 RCDATA "okap-vision.dll"' | Set-Content -LiteralPath $visionRc -Encoding ascii
$objects = @{}
$objectDir = Join-Path $out 'obj'
New-Item -ItemType Directory -Path $objectDir -Force | Out-Null

function Get-TargetObject([string]$Relative) {
    if ($objects.ContainsKey($Relative)) { return $objects[$Relative] }
    $file = Join-Path $root $Relative
    $obj = Join-Path $objectDir ($Relative.Replace('/','_').Replace('\','_') + '.obj')
    if ($Zig) {
        & $Zig c++ -target x86_64-windows-gnu -std=c++17 -Os -DUNICODE -D_UNICODE "-I$source" "-I$include" -c $file -o $obj | Out-Host
    } else {
        & cl.exe /nologo /std:c++17 /O2 /MT /EHsc /utf-8 /DUNICODE /D_UNICODE "/I$source" "/I$include" /c $file "/Fo$obj" | Out-Host
    }
    if ($LASTEXITCODE) { throw "Compilation failed: $Relative" }
    $objects[$Relative] = $obj
    return $obj
}

function Build-Target([string]$Name, [string[]]$Files, [string[]]$Libraries, [switch]$Window, [switch]$VisionResource) {
    $inputs = @($Files | Select-Object -Unique | ForEach-Object { Get-TargetObject $_ })
    $binary = Join-Path $out "$Name.exe"
    $resourceScript = if ($Window) { $rc } elseif ($VisionResource) { $visionRc }
    if ($Zig) {
        $flags = @('c++','-target','x86_64-windows-gnu','-Os','-s','-static')
        $flags += @($Libraries | ForEach-Object { "-l$_" })
        if ($Window) { $flags += @('-municode','-Wl,--subsystem,windows') }
        if ($resourceScript) { $inputs += $resourceScript }
        & $Zig @flags @inputs -o $binary
    } else {
        $flags = @('/nologo', '/INCREMENTAL:NO', "/OUT:$binary")
        $flags += @($Libraries | ForEach-Object { "$_.lib" })
        if ($Window) { $flags += '/SUBSYSTEM:WINDOWS' }
        if ($resourceScript) {
            $resource = Join-Path $out "$Name.res"
            & rc.exe /nologo /fo $resource $resourceScript
            if ($LASTEXITCODE) { throw "Resource compilation failed: $Name" }
            $inputs += $resource
        }
        & link.exe @flags @inputs
    }
    if ($LASTEXITCODE) { throw "Build failed: $Name" }
    if (!$Window) {
        if ($Name -eq 'templates_test') { & $binary (Join-Path $root 'tests/fixtures') }
        elseif ($Name -eq 'rhythm_test') { & $binary (Join-Path $root 'tests/rhythm/fixtures') }
        elseif ($Name -eq 'combat_hud_test' -or $Name -eq 'combat_test') { & $binary (Join-Path $root 'tests/combat/fixtures') }
        elseif ($Name -eq 'commission_test') { & $binary (Join-Path $root 'tests/commission/fixtures') }
        elseif ($Name -eq 'collection_test') { & $binary (Join-Path $root 'tests/collection/fixtures') }
        elseif ($Name -eq 'uid_test') { & $binary (Join-Path $out 'okap-vision.dll') (Join-Path $root 'tests/uid/fixtures') }
        elseif ($Name -eq 'export_test') { & $pythonExe (Join-Path $root 'tests/diagnostics/export_check.py') $binary }
        else { & $binary }
        if ($LASTEXITCODE) { throw "Test failed: $Name" }
    }
}

$rhythmFiles = @('src/rhythm.cpp', 'src/rhythm_player.cpp', 'src/rhythm_vision.cpp', 'src/rhythm_match.cpp')
$treasureFiles = @('src/treasure.cpp', 'src/treasure_bands.cpp', 'src/treasure_match.cpp')
$jengaFiles = @('src/jenga/hud.cpp','src/jenga/jenga.cpp','src/jenga/vision_module.cpp')
$realtimeFiles = @('src/realtime/wake.cpp','src/realtime/rhythm_guard.cpp')
$windowCapture = @('src/device/backends.cpp','src/device/wgc.cpp','src/realtime/wake.cpp')
$deviceFiles = @(Get-ChildItem -LiteralPath (Join-Path $source 'device') -Filter '*.cpp' -File |
    Sort-Object Name | ForEach-Object { 'src/device/' + $_.Name })
$rulesFiles = @('src/collection/rules.cpp','src/collection/resources.cpp','src/collection/ocr_fix.cpp')
$ocrFiles = $rulesFiles + @('src/collection/ocr.cpp','src/collection/ocr_model.cpp','src/collection/ocr_boxes.cpp')
$dataFiles = @('src/local_files.cpp','src/native_png.cpp')
$dailyCore = @('src/daily/home.cpp','src/daily/navigation.cpp','src/daily/claim.cpp','src/daily/commission.cpp')
$runnerFiles = $dailyCore + @('src/daily/accounts.cpp','src/daily/json.cpp','src/daily/account_login.cpp',
    'src/daily/runner.cpp','src/game_screenshot.cpp')
$diagnosticFiles = @('src/diagnostics/tools.cpp','src/diagnostics/band_overlay.cpp','src/diagnostics/logs.cpp','src/diagnostics/threads.cpp')
$scheduleFiles = @('src/schedule/schedule.cpp','src/schedule/window.cpp')
$combatFiles = @('src/combat/combat.cpp','src/combat/hud.cpp','src/combat/marks.cpp','src/combat/fan.cpp',
                 'src/combat/characters.cpp','src/combat/portraits_store.cpp','src/combat/characters_window.cpp')
$runtimeFiles = @('src/tray_panel.cpp', 'src/option_editor.cpp', 'src/menu_surface.cpp', 'src/ui_canvas.cpp', 'src/menu_motion.cpp', 'src/menu_outside.cpp', 'src/menu_tip.cpp',
        'src/capture.cpp', 'src/dialog.cpp', 'src/text_button.cpp', 'src/star_link.cpp', 'src/pickup.cpp', 'src/game_keys.cpp', 'src/game_overlay.cpp', 'src/debug_boxes.cpp',
        'src/templates.cpp', 'src/settings_store.cpp', 'src/gameplay.cpp','src/daily/accounts_window.cpp',
        'src/daily/controller.cpp','src/daily/session.cpp','src/daily/frame.cpp','src/uid_overlay.cpp','src/uid_patch.cpp',
        'src/command_line.cpp') + $rhythmFiles + $treasureFiles + $combatFiles + $ocrFiles + $jengaFiles +
        $runnerFiles + $dataFiles + $diagnosticFiles + $realtimeFiles + $scheduleFiles + $deviceFiles

Push-Location $out
try {
    Build-Target 'ok-ap-tray' (@('src/main.cpp') + $runtimeFiles) @('user32','gdi32','imm32') -Window
    if ($Test) {
        Build-Target 'settings_feedback_test' (@('tests/settings_feedback_test.cpp') + $runtimeFiles) @('user32','gdi32','imm32')
        Build-Target 'game_overlay_test' (@('src/game_overlay.cpp', 'src/menu_surface.cpp', 'src/ui_canvas.cpp',
            'src/settings_store.cpp', 'src/option_editor.cpp', 'src/menu_tip.cpp','tests/game_overlay_test.cpp') + $rulesFiles) @('user32','gdi32')
        Build-Target 'menu_frame_test' @('src/menu_surface.cpp', 'src/ui_canvas.cpp', 'tests/menu_frame_test.cpp') @('user32','gdi32')
        Build-Target 'menu_tip_test' @('src/menu_surface.cpp', 'src/ui_canvas.cpp', 'tests/menu_tip_test.cpp') @('user32','gdi32')
        Build-Target 'menu_focus_test' (@('src/tray_panel.cpp', 'src/menu_motion.cpp', 'src/menu_surface.cpp', 'src/ui_canvas.cpp',
            'src/menu_outside.cpp', 'src/menu_tip.cpp', 'src/settings_store.cpp', 'src/option_editor.cpp', 'tests/menu_focus_test.cpp') + $rulesFiles) @('user32','gdi32')
        Build-Target 'templates_test' (@('src/templates.cpp','src/pickup.cpp','tests/templates_test.cpp') + $rulesFiles) @('gdi32','gdiplus')
        Build-Target 'game_keys_test' (@('src/game_keys.cpp','tests/game_keys_test.cpp') + $realtimeFiles) @('user32')
        Build-Target 'dialog_test' @('src/dialog.cpp','src/text_button.cpp','tests/dialog_test.cpp') @()
        Build-Target 'star_link_test' @('src/star_link.cpp','tests/star_link_test.cpp') @()
        Build-Target 'rhythm_test' ($rhythmFiles + 'tests/rhythm_test.cpp') @('gdiplus','gdi32','user32')
        Build-Target 'treasure_test' ($treasureFiles + 'tests/treasure_test.cpp') @()
        Build-Target 'combat_hud_test' (@('src/combat/hud.cpp','src/combat/marks.cpp','src/combat/fan.cpp','tests/combat/hud_test.cpp')) @('gdiplus','gdi32','user32')
        Build-Target 'combat_test' ($combatFiles + $dataFiles + $windowCapture + @('src/capture.cpp','tests/combat/combat_test.cpp')) @('gdiplus','gdi32','user32')
        Build-Target 'jenga_test' ($jengaFiles + 'tests/jenga/host_test.cpp') @('user32') -VisionResource
        & $pythonExe (Join-Path $root 'tests/jenga/test_jenga.py') (Join-Path $out 'okap-vision.dll')
        if ($LASTEXITCODE) { throw 'Jenga fixture replay failed.' }
        Build-Target 'collection_test' ($ocrFiles + @('src/pickup.cpp','src/templates.cpp','tests/collection_test.cpp')) @('gdi32','gdiplus','user32')
        $dailyTests = $dailyCore + $rulesFiles + @('src/combat/hud.cpp','src/text_button.cpp')
        Build-Target 'commission_test' ($dailyTests + 'tests/commission/commission_test.cpp') @('gdi32','gdiplus','user32')
        Build-Target 'claim_test' ($dailyTests + 'tests/claim/claim_test.cpp') @('gdi32','user32')
        Build-Target 'runner_test' ($runnerFiles + $dataFiles + $rulesFiles + @('src/daily/accounts_window.cpp','src/text_button.cpp','src/combat/hud.cpp','tests/runner/runner_test.cpp')) @('gdiplus','gdi32','user32')
        Build-Target 'diagnostics_test' ($diagnosticFiles + $dailyTests + $dataFiles + $windowCapture +
            @('src/treasure_bands.cpp','src/capture.cpp','src/game_screenshot.cpp','src/daily/json.cpp','tests/diagnostics/tools_test.cpp')) @('gdiplus','gdi32','user32')
        Build-Target 'uid_test' ($dataFiles+@('src/uid_patch.cpp','src/game_screenshot.cpp','src/daily/json.cpp','tests/uid/uid_test.cpp')) @('gdi32','user32')
        Build-Target 'realtime_guard_test' ($realtimeFiles+'tests/realtime/guard_test.cpp') @('user32')
        Build-Target 'physical_capture_test' ($windowCapture + 'tests/realtime/physical_capture_test.cpp') @('gdi32','user32')
        Build-Target 'option_editor_test' ($rulesFiles+@('src/option_editor.cpp','tests/option_editor_test.cpp')) @('gdi32','user32')
        Build-Target 'cli_test' @('src/command_line.cpp','tests/cli_test.cpp') @('user32')
        Build-Target 'schedule_test' ($scheduleFiles+@('src/local_files.cpp','tests/schedule/schedule_test.cpp')) @('user32','gdi32')
        Build-Target 'launcher_test' @('src/device/launcher.cpp','tests/device/launcher_test.cpp') @('user32','gdi32')
        Build-Target 'window_capture_test' @('src/device/backends.cpp','src/device/wgc.cpp','src/realtime/wake.cpp','tests/device/window_capture_test.cpp') @('gdi32','user32')
        Build-Target 'manual_shot_test' ($dataFiles + @('src/device/login_image.cpp','src/jenga/vision_module.cpp','src/realtime/wake.cpp',
            'src/game_screenshot.cpp','src/daily/json.cpp','tests/device/manual_shot_test.cpp')) @('user32','gdi32') -VisionResource
        Build-Target 'main_recovery_test' ($dailyTests+@('src/combat/marks.cpp','src/combat/fan.cpp','tests/device/main_recovery_test.cpp')) @('user32','gdi32')
        Build-Target 'export_test' ($dataFiles+@('src/diagnostics/logs.cpp','src/game_screenshot.cpp','src/daily/json.cpp','tests/diagnostics/export_test.cpp')) @('user32','gdi32')
        Build-Target 'thread_test' @('src/diagnostics/threads.cpp','src/local_files.cpp','tests/diagnostics/thread_test.cpp') @('user32')
        Build-Target 'standalone_test' @('tests/standalone_test.cpp') @('user32','psapi')
    }
} finally {
    Pop-Location
}
Write-Output (Join-Path $out 'ok-ap-tray.exe')
