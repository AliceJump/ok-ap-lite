[CmdletBinding()]
param(
    [string]$Python,
    [string]$Zig,
    [string]$OcrCache = $env:OKAP_OCR_CACHE,
    [string]$ReleaseTag = '',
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

& $pythonExe (Join-Path $root 'scripts/generate_order_text.py') --output (Join-Path $include 'order_text.inc')
if ($LASTEXITCODE) { throw 'Preparing order text failed.' }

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

$rhythmFiles = @('src/rhythm.cpp', 'src/rhythm_player.cpp', 'src/rhythm_vision.cpp', 'src/rhythm_match.cpp')
$treasureFiles = @('src/treasure.cpp', 'src/treasure_bands.cpp', 'src/treasure_match.cpp')
$jengaFiles = @('src/jenga/hud.cpp','src/jenga/jenga.cpp','src/jenga/vision_module.cpp')
$realtimeFiles = @('src/realtime/wake.cpp','src/realtime/rhythm_guard.cpp')
$windowCapture = @('src/device/backends.cpp','src/device/wgc.cpp','src/realtime/wake.cpp')
$deviceFiles = @(Get-ChildItem -LiteralPath (Join-Path $source 'device') -Filter '*.cpp' -File |
    Sort-Object Name | ForEach-Object { 'src/device/' + $_.Name })
$componentStore = @('src/components/catalog.cpp','src/components/verified_file.cpp','src/components/install.cpp','src/local_files.cpp')
$packageManager = $componentStore + @('src/components/download.cpp','src/components/manager.cpp','src/components/features.cpp','src/native_picker.cpp')
$rulesFiles = @('src/collection/rules.cpp','src/collection/resources.cpp','src/collection/ocr_fix.cpp') + $componentStore
$ocrFiles = $rulesFiles + @('src/collection/ocr.cpp','src/collection/ocr_model.cpp','src/collection/ocr_boxes.cpp')
$dataFiles = @('src/local_files.cpp','src/native_png.cpp')
$dailyCore = @('src/daily/home.cpp','src/daily/navigation.cpp','src/daily/claim.cpp','src/daily/commission.cpp')
$runnerFiles = $dailyCore + @('src/daily/accounts.cpp','src/daily/json.cpp','src/daily/account_login.cpp',
    'src/daily/runner.cpp','src/game_screenshot.cpp')
$diagnosticFiles = @('src/diagnostics/tools.cpp','src/diagnostics/band_overlay.cpp','src/diagnostics/interaction.cpp',
    'src/diagnostics/logs.cpp','src/diagnostics/threads.cpp','src/diagnostics/manual_analysis.cpp')
$templateProject = @('src/diagnostics/templates/project.cpp','src/diagnostics/templates/export.cpp','src/diagnostics/templates/image.cpp')
$templateEditor = $templateProject + @('src/diagnostics/templates/canvas.cpp','src/diagnostics/template_editor.cpp')
$noticeFiles = @('src/notifications/events.cpp','src/notifications/delivery.cpp')
$importFiles = @('src/import/input.cpp','src/import/tasks.cpp','src/import/accounts.cpp','src/import/portraits.cpp',
                 'src/import/transaction.cpp','src/import/upstream.cpp','src/native_picker.cpp')
$scheduleFiles = @('src/schedule/schedule.cpp')
$combatFiles = @('src/combat/combat.cpp','src/combat/hud.cpp','src/combat/marks.cpp','src/combat/fan.cpp',
                 'src/combat/characters.cpp','src/combat/portraits_store.cpp')
$orderView = @('src/orders/observation.cpp','src/orders/image.cpp','src/orders/names.cpp')
$orderPlan = @('src/orders/planner.cpp','src/orders/workflow.cpp')
$orderFiles = $orderView + $orderPlan + @('src/orders/workshop.cpp','src/orders/screen.cpp','src/orders/channel.cpp','src/orders/task.cpp')
$mapFiles = @('src/map/catalog.cpp','src/map/labels.cpp','src/map/observation.cpp','src/map/teleport.cpp')
$routeCoreFiles = @('src/route/store.cpp','src/route/scene_codec.cpp','src/route/kibo_hunt.cpp','src/route/vision_client.cpp','src/route/navigation.cpp','src/route/engine.cpp')
$routeFiles = $routeCoreFiles + @('src/route/runtime_bridge.cpp','src/route/routes_window.cpp')
$runtimeFiles = @('src/tray_panel.cpp', 'src/option_editor.cpp', 'src/menu_surface.cpp', 'src/ui_canvas.cpp', 'src/menu_motion.cpp', 'src/menu_outside.cpp', 'src/menu_tip.cpp', 'src/tray_guide.cpp', 'src/theme_config.cpp',
        'src/capture.cpp', 'src/dialog.cpp', 'src/text_button.cpp', 'src/star_link.cpp', 'src/pickup.cpp', 'src/game_keys.cpp', 'src/game_overlay.cpp', 'src/debug_boxes.cpp',
        'src/templates.cpp', 'src/settings_store.cpp', 'src/gameplay.cpp','src/daily/account_flyout.cpp','src/schedule/flyout.cpp','src/combat/character_flyout.cpp',
        'src/management/bridge.cpp','src/management/provider.cpp','src/maintenance.cpp',
        'src/daily/controller.cpp','src/daily/gesture.cpp','src/daily/session.cpp','src/daily/frame.cpp','src/uid_overlay.cpp','src/uid_patch.cpp',
        'src/command_line.cpp','src/components/cli.cpp','src/i18n/text.cpp') + $rhythmFiles + $treasureFiles + $combatFiles + $ocrFiles + $jengaFiles +
        $runnerFiles + $dataFiles + $diagnosticFiles + $realtimeFiles + $scheduleFiles + $deviceFiles + $packageManager + $importFiles + $noticeFiles + $templateEditor + $orderFiles + $mapFiles + $routeFiles

$productionInputs = @('src/main.cpp','src/base/runtime.cpp') + $runtimeFiles
$productionInputs | Select-Object -Unique | Set-Content -LiteralPath (Join-Path $include 'runtime_sources.txt') -Encoding ascii

& (Join-Path $root 'scripts/build_native_vision.ps1') -Python $pythonExe -Zig $Zig -OutputDirectory $out
& $pythonExe (Join-Path $root 'scripts/prepare_map_assets.py') --build $out
if ($LASTEXITCODE) { throw 'Preparing map data failed.' }
if (!$OcrCache) { $OcrCache = Join-Path $out 'ocr-downloads' }
$engineArgs = @('--build-dir', $out, '--cache', $OcrCache)
if ($Zig) { $engineArgs += @('--zig', $Zig) }
& $pythonExe (Join-Path $root 'scripts/build_text_engines.py') @engineArgs
if ($LASTEXITCODE) { throw 'Building the native OCR and regex engines failed.' }
& $pythonExe (Join-Path $root 'scripts/prepare_ocr.py') --output (Join-Path $out 'ocr') --cache $OcrCache --engines (Join-Path $out 'text-engines')
if ($LASTEXITCODE) { throw 'Preparing the OCR resources failed.' }
& $pythonExe (Join-Path $root 'scripts/build_ui_locales.py') --output (Join-Path $out 'component-input/ui-locales')
if ($LASTEXITCODE) { throw 'Building optional UI languages failed.' }
$hostArgs = @('--build-dir', $out)
if ($Zig) { $hostArgs += @('--zig', $Zig) }
$runtimeInput = Join-Path $out 'component-input/runtime'
$runtimeNotices = Join-Path $runtimeInput 'licenses'
New-Item -ItemType Directory -Path $runtimeNotices -Force | Out-Null
Copy-Item -LiteralPath (Join-Path $root 'LICENSE') -Destination (Join-Path $runtimeNotices 'ok-ap-lite.txt') -Force
Copy-Item -LiteralPath (Join-Path $root 'third_party/notices/OpenCC.txt') -Destination $runtimeNotices -Force
Copy-Item -LiteralPath (Join-Path $root 'third_party/notices/ok-script-3.0.14.txt') -Destination $runtimeNotices -Force
Get-ChildItem -LiteralPath (Join-Path $root 'third_party/notices/toolchains') -File |
    Copy-Item -Destination $runtimeNotices -Force
& $pythonExe (Join-Path $root 'scripts/build_host.py') --variant runtime @hostArgs --output (Join-Path $runtimeInput 'okap-runtime.dll')
if ($LASTEXITCODE) { throw 'Building the optional native task runtime failed.' }
if (!$ReleaseTag -and $env:GITHUB_REF_TYPE -eq 'tag') { $ReleaseTag = $env:GITHUB_REF_NAME }
$packages = Join-Path $out 'components'
$catalog = Join-Path $include 'components.bin'
$packArgs = @('--input',(Join-Path $out 'component-input'),'--output',$packages,'--catalog',$catalog)
if ($ReleaseTag) { $packArgs += @('--tag',$ReleaseTag) }
& $pythonExe (Join-Path $root 'scripts/pack_components.py') @packArgs
if ($LASTEXITCODE) { throw 'Preparing on-demand components failed.' }
$manifestPath = Join-Path $out 'ok-ap.manifest'
$manifestXml = @'
<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0" xmlns:asmv3="urn:schemas-microsoft-com:asm.v3">
  <asmv3:application>
    <asmv3:windowsSettings>
      <dpiAware xmlns="http://schemas.microsoft.com/SMI/2005/WindowsSettings">true/pm</dpiAware>
      <dpiAwareness xmlns="http://schemas.microsoft.com/SMI/2016/WindowsSettings">PerMonitorV2, PerMonitor</dpiAwareness>
    </asmv3:windowsSettings>
  </asmv3:application>
</assembly>
'@
[System.IO.File]::WriteAllText($manifestPath, $manifestXml, [System.Text.UTF8Encoding]::new($false))
@('1 ICON "tray.ico"','1 24 "ok-ap.manifest"','1150 RCDATA "include/components.bin"') |
    Set-Content -LiteralPath $rc -Encoding ascii
$catalogRc = Join-Path $out 'catalog.rc'
'1150 RCDATA "include/components.bin"' | Set-Content -LiteralPath $catalogRc -Encoding ascii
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

function Build-Target([string]$Name, [string[]]$Files, [string[]]$Libraries, [switch]$Window, [switch]$VisionResource, [switch]$RuntimeObjects) {
    $inputs = @($Files | Select-Object -Unique | ForEach-Object {
        if ($RuntimeObjects -and $_.StartsWith('src/')) {
            # Use the optimized object actually linked into okap-runtime.dll.
            Join-Path (Join-Path $out 'obj-runtime') ($_.Substring(4).Replace('/', '_') + '.obj')
        } else {
            Get-TargetObject $_
        }
    })
    $binary = Join-Path $out "$Name.exe"
    $resourceScript = if ($Window) { $rc } else { $catalogRc }
    if ($Zig) {
        $optimization = if ($RuntimeObjects) { '-Oz' } else { '-Os' }
        $flags = @('c++','-target','x86_64-windows-gnu',$optimization,'-s','-static')
        if ($RuntimeObjects) { $flags += '-flto=thin' } # Match the final link of the optional runtime DLL.
        $flags += @($Libraries | ForEach-Object { "-l$_" })
        if ($Window) { $flags += @('-municode','-Wl,--subsystem,windows') }
        if ($resourceScript) { $inputs += $resourceScript }
        & $Zig @flags @inputs -o $binary
    } else {
        $flags = @('/nologo', '/INCREMENTAL:NO', "/OUT:$binary")
        if ($RuntimeObjects) { $flags += '/LTCG' }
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
        if ($Name -eq 'component_store_test') { & $binary $packages (Join-Path $out 'test-components') }
        elseif ($Name -eq 'templates_test') { & $binary (Join-Path $root 'tests/fixtures') }
        elseif ($Name -in @('orders_task_test','orders_vision_test','orders_session_test')) { & $binary (Join-Path $root 'tests/orders/fixtures') }
        elseif ($Name -eq 'home_harvest_test') { & $binary (Join-Path $root 'tests/home/fixtures') }
        elseif ($Name -eq 'map_vision_test') { & $binary (Join-Path $out 'okap-vision.dll') (Join-Path $root 'assets/map') (Join-Path $root 'tests/map/fixtures') }
        elseif ($Name -eq 'map_teleport_test') { & $binary (Join-Path $root 'assets/map') (Join-Path $root 'tests/map/fixtures') }
        elseif ($Name -eq 'route_store_test') { & $binary (Join-Path $root 'assets/map') }
        elseif ($Name -eq 'route_vision_test') { & $binary (Join-Path $out 'okap-vision.dll') (Join-Path $root 'assets/map') (Join-Path $root 'tests/route/fixtures') }
        elseif ($Name -eq 'route_engine_test' -or $Name -eq 'route_integration_test') { & $binary (Join-Path $root 'assets/map') }
        elseif ($Name -eq 'rhythm_test') { & $binary (Join-Path $root 'tests/rhythm/fixtures') }
        elseif ($Name -in @('combat_hud_test','combat_test','character_flyout_test')) { & $binary (Join-Path $root 'tests/combat/fixtures') }
        elseif ($Name -eq 'commission_test') { & $binary (Join-Path $root 'tests/commission/fixtures') }
        elseif ($Name -eq 'collection_test' -or $Name -eq 'manual_analysis_test') { & $binary (Join-Path $root 'tests/collection/fixtures') }
        elseif ($Name -eq 'legacy_menu_test') { & $binary (Join-Path $root 'tests/navigation/fixtures') }
        elseif ($Name -eq 'uid_test') { & $binary (Join-Path $out 'okap-vision.dll') (Join-Path $root 'tests/uid/fixtures') }
        elseif ($Name -eq 'export_test') { & $pythonExe (Join-Path $root 'tests/diagnostics/export_check.py') $binary }
        else { & $binary }
        if ($LASTEXITCODE) { throw ('Test failed: {0} (exit {1}, 0x{1:X8})' -f $Name, [int]$LASTEXITCODE) }
    }
}


Push-Location $out
$originalComponentHome = $env:OKAP_COMPONENT_HOME
try {
    & $pythonExe (Join-Path $root 'scripts/build_host.py') --variant starter @hostArgs --output (Join-Path $out 'ok-ap-tray.exe')
    if ($LASTEXITCODE) { throw 'Building the standalone tray program failed.' }
    if ($Test) {
        & $pythonExe (Join-Path $root 'tests/components/distribution_paths_test.py') (Join-Path $out 'ok-ap-tray.exe') $packages
        if ($LASTEXITCODE) { throw 'Minimal and portable component path checks failed.' }
        & $pythonExe -m unittest discover -s (Join-Path $root 'tests/tools') -p 'test_extract_maps.py'
        if ($LASTEXITCODE) { throw 'Map asset exporter regression failed.' }
        $env:OKAP_COMPONENT_HOME = Join-Path $out 'test-components'
        Build-Target 'compact_actions_test' ($packageManager + @('src/settings_store.cpp','tests/components/compact_actions_test.cpp')) @('user32')
        Build-Target 'component_store_test' ($componentStore+'tests/components/store_test.cpp') @('user32')
        $importTestFiles = $importFiles + $dataFiles + @('src/settings_store.cpp','src/daily/json.cpp','src/daily/accounts.cpp')
        Build-Target 'upstream_import_test' ($importTestFiles + 'tests/import/import_test.cpp') @('user32','gdi32')
        Build-Target 'upstream_picker_test' ($importTestFiles + 'tests/import/picker_test.cpp') @('user32','gdi32')
        Build-Target 'settings_feedback_test' (@('tests/settings_feedback_test.cpp') + $runtimeFiles) @('user32','gdi32','imm32')
        Build-Target 'foreground_mount_test' (@('tests/foreground_mount_test.cpp') + $runtimeFiles) @('user32','gdi32','imm32')
        Build-Target 'game_overlay_test' (@('src/game_overlay.cpp','src/tray_panel.cpp','src/menu_motion.cpp','src/menu_outside.cpp',
            'src/components/features.cpp','src/menu_surface.cpp','src/ui_canvas.cpp','src/theme_config.cpp','src/native_png.cpp',
            'src/settings_store.cpp', 'src/option_editor.cpp', 'src/menu_tip.cpp','tests/game_overlay_test.cpp') + $rulesFiles) @('user32','gdi32')
        Build-Target 'menu_frame_test' @('src/menu_surface.cpp', 'src/ui_canvas.cpp', 'src/theme_config.cpp', 'src/local_files.cpp', 'src/native_png.cpp', 'tests/menu_frame_test.cpp') @('user32','gdi32')
        Build-Target 'menu_tip_test' @('src/menu_surface.cpp', 'src/ui_canvas.cpp', 'src/theme_config.cpp', 'src/local_files.cpp', 'src/native_png.cpp', 'tests/menu_tip_test.cpp') @('user32','gdi32')
        Build-Target 'menu_focus_test' (@('src/tray_panel.cpp', 'src/menu_motion.cpp', 'src/menu_surface.cpp', 'src/ui_canvas.cpp', 'src/theme_config.cpp', 'src/native_png.cpp',
            'src/menu_outside.cpp', 'src/menu_tip.cpp', 'src/settings_store.cpp', 'src/option_editor.cpp', 'tests/menu_focus_test.cpp') + $rulesFiles + $packageManager) @('user32','gdi32')
        Build-Target 'templates_test' (@('src/templates.cpp','src/pickup.cpp','tests/templates_test.cpp') + $rulesFiles) @('gdi32','gdiplus')
        Build-Target 'game_keys_test' (@('src/game_keys.cpp','tests/game_keys_test.cpp') + $realtimeFiles) @('user32')
        Build-Target 'dialog_test' @('src/dialog.cpp','src/text_button.cpp','tests/dialog_test.cpp') @()
        Build-Target 'star_link_test' @('src/star_link.cpp','tests/star_link_test.cpp') @()
        Build-Target 'rhythm_test' ($rhythmFiles + 'tests/rhythm_test.cpp') @('gdiplus','gdi32','user32')
        Build-Target 'treasure_test' ($treasureFiles + 'tests/treasure_test.cpp') @()
        Build-Target 'combat_hud_test' (@('src/combat/hud.cpp','src/combat/marks.cpp','src/combat/fan.cpp','tests/combat/hud_test.cpp')) @('gdiplus','gdi32','user32')
        Build-Target 'combat_test' ($combatFiles + $dataFiles + $windowCapture + @('src/capture.cpp','src/combat/characters_window.cpp','tests/combat/combat_test.cpp')) @('gdiplus','gdi32','user32')
        Build-Target 'character_flyout_test' ($combatFiles + $dataFiles + $windowCapture + @('src/capture.cpp','src/device/launcher.cpp',
            'src/combat/character_flyout.cpp','tests/combat/character_flyout_test.cpp')) @('gdiplus','gdi32','user32')
        Build-Target 'jenga_test' ($jengaFiles + $componentStore + 'tests/jenga/host_test.cpp') @('user32')
        & $pythonExe (Join-Path $root 'tests/jenga/test_jenga.py') (Join-Path $out 'okap-vision.dll')
        if ($LASTEXITCODE) { throw 'Jenga fixture replay failed.' }
        Build-Target 'collection_test' ($ocrFiles + @('src/pickup.cpp','src/templates.cpp','tests/collection_test.cpp')) @('gdi32','gdiplus','user32')
        Build-Target 'collection_cancel_test' ($ocrFiles + 'tests/collection_cancel_test.cpp') @('user32') -RuntimeObjects
        $dailyTests = $dailyCore + $rulesFiles + @('src/combat/hud.cpp','src/text_button.cpp')
        $frameTests = $ocrFiles + $dataFiles + @('src/daily/frame.cpp','src/device/login_image.cpp','src/jenga/vision_module.cpp')
        $mapDataTests = $rulesFiles + @('src/daily/json.cpp','src/diagnostics/templates/project.cpp','src/diagnostics/templates/image.cpp')
        Build-Target 'map_gesture_test' @('src/daily/gesture.cpp','tests/map/gesture_test.cpp') @()
        Build-Target 'map_vision_test' ($mapDataTests + @('src/map/catalog.cpp','tests/map/vision_test.cpp')) @('user32','gdi32')
        Build-Target 'map_teleport_test' ($mapFiles + $dailyTests + $mapDataTests + @('src/orders/names.cpp','src/jenga/vision_module.cpp','tests/map/teleport_test.cpp')) @('user32','gdi32','gdiplus')
        Build-Target 'route_store_test' ($mapDataTests + @('src/route/store.cpp','src/route/scene_codec.cpp','src/map/catalog.cpp','tests/route/store_test.cpp')) @('user32','gdi32')
        Build-Target 'route_vision_test' ($routeCoreFiles + $mapDataTests + @('src/map/catalog.cpp','src/combat/hud.cpp','src/jenga/vision_module.cpp','tests/route/vision_test.cpp')) @('user32','gdi32','gdiplus')
        Build-Target 'route_engine_test' ($routeCoreFiles + $mapDataTests + @('src/map/catalog.cpp','src/combat/hud.cpp','src/jenga/vision_module.cpp','tests/route/engine_test.cpp')) @('user32','gdi32')
        Build-Target 'route_integration_test' ($runtimeFiles + 'tests/route/integration_test.cpp') @('user32','gdi32','imm32','shell32') -RuntimeObjects
        Build-Target 'home_harvest_test' ($dailyTests + $frameTests + $runnerFiles + 'tests/home/harvest_test.cpp') @('user32','gdi32','gdiplus')
        Build-Target 'orders_planner_test' @('src/orders/planner.cpp','tests/orders/planner_test.cpp') @()
        Build-Target 'orders_workflow_test' ($orderPlan + 'tests/orders/workflow_test.cpp') @()
        Build-Target 'orders_vision_test' ($orderView + $frameTests + 'tests/orders/vision_test.cpp') @('user32','gdi32')
        Build-Target 'orders_session_test' ($runtimeFiles + 'tests/orders/session_test.cpp') @('user32','gdi32','imm32') -RuntimeObjects
        Build-Target 'orders_task_test' ($orderFiles + $dailyTests + $frameTests + 'tests/orders/task_test.cpp') @('user32','gdi32','gdiplus')
        Build-Target 'commission_test' ($dailyTests + 'tests/commission/commission_test.cpp') @('gdi32','gdiplus','user32')
        Build-Target 'claim_test' ($dailyTests + 'tests/claim/claim_test.cpp') @('gdi32','user32')
        Build-Target 'runner_test' ($runnerFiles + $dataFiles + $rulesFiles + @('src/daily/accounts_window.cpp','src/text_button.cpp','src/combat/hud.cpp','tests/runner/runner_test.cpp')) @('gdiplus','gdi32','user32')
        Build-Target 'diagnostics_test' ($dailyTests + $dataFiles + $windowCapture +
            @('src/diagnostics/tools.cpp','src/diagnostics/band_overlay.cpp','src/diagnostics/interaction.cpp','src/device/tool_window.cpp',
              'src/treasure_bands.cpp','src/capture.cpp','src/game_screenshot.cpp','src/daily/json.cpp','tests/diagnostics/tools_test.cpp')) @('gdiplus','gdi32','user32')
        Build-Target 'uid_test' ($dataFiles+@('src/uid_patch.cpp','src/game_screenshot.cpp','src/daily/json.cpp','tests/uid/uid_test.cpp')) @('gdi32','user32')
        Build-Target 'realtime_guard_test' ($realtimeFiles+'tests/realtime/guard_test.cpp') @('user32')
        Build-Target 'physical_capture_test' ($windowCapture + 'tests/realtime/physical_capture_test.cpp') @('gdi32','user32')
        Build-Target 'option_editor_test' ($rulesFiles+@('src/option_editor.cpp','src/ui_canvas.cpp','tests/option_editor_test.cpp')) @('gdi32','user32')
        Build-Target 'cli_test' @('src/command_line.cpp','tests/cli_test.cpp') @('user32')
        Build-Target 'schedule_flyout_test' ($scheduleFiles+@('src/schedule/flyout.cpp','src/local_files.cpp','tests/schedule/flyout_test.cpp')) @('user32','gdi32')
        Build-Target 'account_flyout_test' ($packageManager+@('src/settings_store.cpp','src/daily/json.cpp','src/daily/accounts.cpp',
            'src/daily/account_flyout.cpp','tests/runner/account_flyout_test.cpp')) @('user32','gdi32')
        Build-Target 'account_popup_test' ($rulesFiles + $packageManager + @('src/tray_panel.cpp','src/menu_motion.cpp','src/menu_surface.cpp',
            'src/ui_canvas.cpp','src/theme_config.cpp','src/native_png.cpp','src/menu_outside.cpp','src/menu_tip.cpp','src/settings_store.cpp','src/option_editor.cpp',
            'src/daily/json.cpp','src/daily/accounts.cpp','src/daily/account_flyout.cpp','tests/runner/account_popup_test.cpp')) @('user32','gdi32')
        Build-Target 'schedule_test' ($scheduleFiles+@('src/schedule/window.cpp','src/local_files.cpp','tests/schedule/schedule_test.cpp')) @('user32','gdi32')
        Build-Target 'notifications_test' ($noticeFiles + 'tests/notifications/notifications_test.cpp') @('user32')
        Build-Target 'runtime_settings_test' @('src/device/runtime_settings.cpp','src/device/game_audio.cpp',
            'src/device/launcher.cpp','tests/device/runtime_settings_test.cpp') @('user32')
        Build-Target 'launcher_test' @('src/device/launcher.cpp','tests/device/launcher_test.cpp') @('user32','gdi32')
        Build-Target 'window_capture_test' ($windowCapture+@('src/device/login_image.cpp','tests/device/window_capture_test.cpp')) @('gdi32','user32')
        Build-Target 'login_markers_test' @('src/device/login_image.cpp','src/native_png.cpp','tests/device/login_markers_test.cpp') @('gdi32','user32')
        Build-Target 'verified_file_test' @('src/components/verified_file.cpp','tests/device/verified_file_test.cpp') @()
        Build-Target 'tool_window_test' ($windowCapture+@('src/diagnostics/interaction.cpp','src/device/tool_window.cpp','src/device/launcher.cpp','src/device/login_image.cpp',
            'src/capture.cpp','tests/device/tool_window_test.cpp')) @('gdi32','user32')
        Build-Target 'manual_shot_test' ($componentStore + $dataFiles + @('src/device/login_image.cpp','src/jenga/vision_module.cpp','src/realtime/wake.cpp',
            'src/game_screenshot.cpp','src/daily/json.cpp','tests/device/manual_shot_test.cpp')) @('user32','gdi32')
        Build-Target 'template_project_test' ($templateProject + $dataFiles + @('src/daily/json.cpp',
            'tests/diagnostics/template_project_test.cpp')) @('user32','gdi32')
        Build-Target 'template_window_test' ($templateEditor + $dataFiles + @('src/daily/json.cpp',
            'tests/diagnostics/template_window_test.cpp')) @('user32','gdi32')
        Build-Target 'manual_analysis_test' ($dataFiles + $ocrFiles + $windowCapture + @('src/capture.cpp','src/device/launcher.cpp',
            'src/device/selected_capture.cpp','src/device/login_image.cpp','src/diagnostics/manual_analysis.cpp','src/game_screenshot.cpp',
            'src/daily/json.cpp','tests/diagnostics/manual_analysis_test.cpp')) @('user32','gdi32')
        Build-Target 'main_recovery_test' ($dailyTests+@('src/combat/marks.cpp','src/combat/fan.cpp','tests/device/main_recovery_test.cpp')) @('user32','gdi32')
        Build-Target 'legacy_menu_test' ($dailyTests+$ocrFiles+$dataFiles+$componentStore+@('src/daily/frame.cpp','src/device/login_image.cpp',
            'src/jenga/vision_module.cpp','tests/navigation/legacy_menu_test.cpp')) @('user32','gdi32')
        Build-Target 'export_test' ($dataFiles+@('src/diagnostics/logs.cpp','src/game_screenshot.cpp','src/daily/json.cpp','tests/diagnostics/export_test.cpp')) @('user32','gdi32')
        Build-Target 'thread_test' @('src/diagnostics/threads.cpp','src/local_files.cpp','tests/diagnostics/thread_test.cpp') @('user32')
        Build-Target 'standalone_test' @('tests/standalone_test.cpp') @('user32','psapi')
        Build-Target 'runtime_handoff_test' @('tests/components/runtime_handoff_test.cpp') @('user32','gdi32')
    }
} finally {
    $env:OKAP_COMPONENT_HOME = $originalComponentHome
    Pop-Location
}
$distributionArgs = @('--build-dir', $out)
if ($ReleaseTag) { $distributionArgs += @('--tag', $ReleaseTag) }
& $pythonExe (Join-Path $root 'scripts/build_distributions.py') @distributionArgs
if ($LASTEXITCODE) { throw 'Building or verifying the offline full edition failed.' }
Write-Output (Join-Path $out 'ok-ap-tray.exe')
