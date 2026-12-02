[CmdletBinding()]
param(
    [string]$Python,
    [string]$Zig,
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
'1 ICON "tray.ico"' | Set-Content -LiteralPath $rc -Encoding ascii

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

function Build-Target([string]$Name, [string[]]$Files, [string[]]$Libraries, [switch]$Window) {
    $inputs = @($Files | ForEach-Object { Join-Path $root $_ })
    $binary = Join-Path $out "$Name.exe"
    if ($Zig) {
        $flags = @('c++', '-target', 'x86_64-windows-gnu', '-std=c++17', '-Os', '-s', '-static',
                   '-DUNICODE', '-D_UNICODE', "-I$source", "-I$include")
        $flags += @($Libraries | ForEach-Object { "-l$_" })
        if ($Window) {
            $inputs += $rc
            $flags += @('-municode', '-Wl,--subsystem,windows')
        }
        & $Zig @flags @inputs -o $binary
    } else {
        $flags = @('/nologo', '/std:c++17', '/O2', '/MT', '/EHsc', '/utf-8',
                   '/DUNICODE', '/D_UNICODE', "/I$source", "/I$include", "/Fe:$binary")
        $link = @('/link', '/INCREMENTAL:NO')
        $link += @($Libraries | ForEach-Object { "$_.lib" })
        if ($Window) {
            $resource = Join-Path $out 'tray.res'
            & rc.exe /nologo /fo $resource $rc
            if ($LASTEXITCODE) { throw 'Failed to compile the tray icon resource.' }
            $link += @('/SUBSYSTEM:WINDOWS', $resource)
        }
        & cl.exe @flags @inputs @link
    }
    if ($LASTEXITCODE) { throw "Build failed: $Name" }
    if (!$Window) {
        if ($Name -eq 'templates_test') { & $binary (Join-Path $root 'tests/fixtures') }
        elseif ($Name -eq 'rhythm_test') { & $binary (Join-Path $root 'tests/rhythm/fixtures') }
        elseif ($Name -eq 'combat_hud_test' -or $Name -eq 'combat_test') { & $binary (Join-Path $root 'tests/combat/fixtures') }
        else { & $binary }
        if ($LASTEXITCODE) { throw "Test failed: $Name" }
    }
}

$rhythmFiles = @('src/rhythm.cpp', 'src/rhythm_player.cpp', 'src/rhythm_vision.cpp', 'src/rhythm_match.cpp')
$treasureFiles = @('src/treasure.cpp', 'src/treasure_bands.cpp', 'src/treasure_match.cpp')
$combatFiles = @('src/combat/combat.cpp','src/combat/hud.cpp','src/combat/marks.cpp','src/combat/fan.cpp',
                 'src/combat/characters.cpp','src/combat/portraits_store.cpp','src/combat/characters_window.cpp')
$runtimeFiles = @('src/tray_panel.cpp', 'src/option_editor.cpp', 'src/menu_surface.cpp', 'src/ui_canvas.cpp', 'src/menu_motion.cpp', 'src/menu_outside.cpp', 'src/menu_tip.cpp',
        'src/capture.cpp', 'src/dialog.cpp', 'src/text_button.cpp', 'src/star_link.cpp', 'src/pickup.cpp', 'src/game_keys.cpp', 'src/game_overlay.cpp', 'src/debug_boxes.cpp',
        'src/templates.cpp', 'src/settings_store.cpp', 'src/gameplay.cpp') + $rhythmFiles + $treasureFiles + $combatFiles

Push-Location $out
try {
    Build-Target 'ok-ap-tray' (@('src/main.cpp') + $runtimeFiles) @('user32','gdi32','imm32') -Window
    if ($Test) {
        Build-Target 'settings_feedback_test' (@('tests/settings_feedback_test.cpp') + $runtimeFiles) @('user32','gdi32','imm32')
        Build-Target 'game_overlay_test' @('src/game_overlay.cpp', 'src/menu_surface.cpp', 'src/ui_canvas.cpp',
            'src/settings_store.cpp', 'src/option_editor.cpp', 'tests/game_overlay_test.cpp') @('user32','gdi32')
        Build-Target 'menu_frame_test' @('src/menu_surface.cpp', 'src/ui_canvas.cpp', 'tests/menu_frame_test.cpp') @('user32','gdi32')
        Build-Target 'menu_tip_test' @('src/menu_surface.cpp', 'src/ui_canvas.cpp', 'tests/menu_tip_test.cpp') @('user32','gdi32')
        Build-Target 'menu_focus_test' @('src/tray_panel.cpp', 'src/menu_motion.cpp', 'src/menu_surface.cpp', 'src/ui_canvas.cpp',
            'src/menu_outside.cpp', 'src/menu_tip.cpp', 'src/settings_store.cpp', 'src/option_editor.cpp', 'tests/menu_focus_test.cpp') @('user32','gdi32')
        Build-Target 'templates_test' @('src/templates.cpp','src/pickup.cpp','tests/templates_test.cpp') @('gdi32','gdiplus')
        Build-Target 'game_keys_test' @('src/game_keys.cpp','tests/game_keys_test.cpp') @('user32')
        Build-Target 'dialog_test' @('src/dialog.cpp','src/text_button.cpp','tests/dialog_test.cpp') @()
        Build-Target 'star_link_test' @('src/star_link.cpp','tests/star_link_test.cpp') @()
        Build-Target 'rhythm_test' ($rhythmFiles + 'tests/rhythm_test.cpp') @('gdiplus','gdi32','user32')
        Build-Target 'treasure_test' ($treasureFiles + 'tests/treasure_test.cpp') @()
        Build-Target 'combat_hud_test' (@('src/combat/hud.cpp','src/combat/marks.cpp','src/combat/fan.cpp','tests/combat/hud_test.cpp')) @('gdiplus','gdi32','user32')
        Build-Target 'combat_test' ($combatFiles + @('src/capture.cpp','tests/combat/combat_test.cpp')) @('gdiplus','gdi32','user32')
    }
} finally {
    Pop-Location
}
Write-Output (Join-Path $out 'ok-ap-tray.exe')
