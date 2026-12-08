<h1 align="center">ok-ap-lite</h1>

<p align="center">
  Standalone Windows x64 Native Tray Assistant for <i>Azur Promilia</i> (Zero Python · C++/Zig + AVX2 SIMD OCR)<br />
  <i>Interacts solely via standard window capture and OS input APIs — no memory reading/writing or game file modification. Free & open-source for educational use only; use at your own risk.</i>
</p>

<div align="center">

![Platform](https://img.shields.io/badge/platform-Windows%20x64-0078D4)
[![GitHub release](https://img.shields.io/github/v/release/AliceJump/ok-ap-lite)](https://github.com/AliceJump/ok-ap-lite/releases)
[![Downloads](https://img.shields.io/github/downloads/AliceJump/ok-ap-lite/total)](https://github.com/AliceJump/ok-ap-lite/releases)
[![Build](https://github.com/AliceJump/ok-ap-lite/actions/workflows/build.yml/badge.svg)](https://github.com/AliceJump/ok-ap-lite/actions/workflows/build.yml)
[![License: AGPL v3](https://img.shields.io/badge/License-AGPLv3-blue.svg)](LICENSE)

</div>

### English Readme | [中文说明](README.md)

## Downloads & Statistics

| Edition | Description |
| --- | --- |
| [Minimal · Single `ok-ap-tray.exe`](https://github.com/AliceJump/ok-ap-lite/releases/latest/download/ok-ap-tray.exe) (`826 KiB`) | Run directly for Skip Dialog, Star Link, Icon Pickup & Auto Sprint; hot-install optional SHA-256 `.okpkg` packs in `Manage → Components` |
| [Full · Offline ZIP (Releases)](https://github.com/AliceJump/ok-ap-lite/releases/latest) (`17.0 MiB`) | Extract to a writable folder and run `ok-ap-tray.exe`; bundles all 8 `.okpkg` packs (Routes, Combat, Daily, Maps, 6-Locale OCR) |

![downloads](./.github/stats/downloads.svg)

## Features & Hotkeys at a Glance

- **Supported Clients**: `AzurPromilia.exe` / `AzurPromiliaJP.exe` (16:9 foreground client area for standard recognition; match Administrator elevation if the game runs elevated).

| Resident Trigger | Function | One-Time / Management | Function |
| --- | --- | --- | --- |
| Skip Dialog | Auto-clicks skip, confirm popups & tutorials | One-Click Daily (`-t 1`) | Runs Home, Commission & Claim sequentially (multi-account + reports) |
| Star Link Assist | Green/Yellow/Red ring detection & reticle click | Home Daily (`-t 2`) | Collects Home buildings & ranch rewards |
| Auto Gather | Pickup/Mine/Chop + F-row regex blacklists | Commission Daily (`-t 3`) | 20 stages across 3 tiers, slash-recovery OCR & auto `1x–3x` claim |
| Auto Sprint | Hold `Shift` 0.5s continuous sprint & `1–3` slot swap | Daily Claim (`-t 4`) | Mail, free box, daily/weekly activity & battle pass rewards |
| Auto Minigames | Rhythm (`A`/`D`), Treasure Lockpick & Jenga | Home Orders (`-t 5`) | Stock audit + recursive recipe parallel crafting & submission |
| Auto Combat | Portrait binding, cooldown rotation & break priority | Run Route / Manager (`-t 6`) | Dual-column recorder, V3 route queue/loop & Shiny Kibo auto-pause |

| Control / Shortcut | Action | On-Demand `.okpkg` Pack | Unlocked Scope |
| --- | --- | --- | --- |
| `Ctrl + Alt + F10` | Unlock, drag, or edit in-game overlay (`Game Overlay →`) | Built into `ok-ap-tray.exe` | Skip Dialog, Star Link, Icon Pickup, Auto Sprint |
| `Ctrl + Alt + F11` | Global pause / resume (or `F9–F12` start/stop key) | `runtime` + `vision` | Auto Combat, Minigames, Daily UI recognition |
| Hold `F9–F12` (≥180 ms) | Summon 6-sector Astral Radial Wheel | `ocr-core` + `ocr-main`/`ko` + `ocr-regex` | Home Orders, Commission stamina, Multi-Account, Regex filters |
| Re-launch `ok-ap-tray.exe` | 3-ring ripple wakeup & pop open tray flyout | `maps` + `ui-locales` | Route Manager/Navigation, 4-map 44-waypoint teleport, UI locales |

## Version Updates & Live Showcase ([Bilingual Full Changelog](CHANGELOG.md))

### [v0.5.0](https://github.com/AliceJump/ok-ap-lite/releases/tag/v0.5.0) — Native Dual-Column Route Manager & Shiny Kibo Guard

![v0.5.0 Route Manager & Shiny Kibo Auto-Pause](docs/gifs/v050-route-kibo.gif)

- Native Win32 dual-column `Route Manager` (record/append/redo/preview segments, `Single Walk` & `Shiny Hunt` modes, multi-route queue/loop, and `route_plans.json` scheme save/load).
- Script-free upstream V3 route directory compatibility (no external Python `meta.py`), multi-threaded minimap tracking, SIFT camera alignment, aerial takeoff/landing, and Shiny Kibo gold-ring auto-pause alert.

### [v0.4.5](https://github.com/AliceJump/ok-ap-lite/releases/tag/v0.4.5) — Auto `1x–3x` Commission Multiplier & Recognition Hardening

![v0.4.5 Commission Stamina & Auto 1x-3x Multiplier](docs/gifs/v045-commission-multiplier.gif)

- Missing-slash stamina OCR recovery (`69240 → 69/240`) with automatic highest-affordable `1x–3x` chest settlement, plus exact prefix/suffix stock checks for merged Home Order counts.
- 6-locale Skip Dialog popup verification & gathering blacklists, OpenCC `t2s` map normalization + 3-origin DCT hash pan retries, loading-paused countdowns, and combat HP gradient filter + all-default party guard.

### [v0.4.4](https://github.com/AliceJump/ok-ap-lite/releases/tag/v0.4.4) — 6-Sector Astral Radial Wheel & Mixed-OR Chameleon HUD

![v0.4.4 Astral Radial Wheel & Mixed-OR Chameleon HUD](docs/gifs/v044-radial-mixed-hud.gif)

- Hold `F9–F12` per-pixel SDF 6-sector radial wheel + AR reticle lock pulse; single-tier 30dp Breathing Crown and 4s decoupled idle-fade preserving the live-sampled Chameleon border marquee.
- Mixed-OR HUD for non-16:9 or partial-prerequisite states: runnable tasks continue while blocked items highlight in red with a 2s-cooldown reason toast.

### [v0.4.3](https://github.com/AliceJump/ok-ap-lite/releases/tag/v0.4.3) — Comet Tray Launch Guidance & Ripple Wakeup

![v0.4.3 Tray Launch Comet Guide & Ripple Wakeup](docs/gifs/v043-tray-guide.gif)

- Cold-launch Bezier comet arc + sparkles into the notification tray (with frosted `^` overflow callout card), repeat-launch 3-ring ripple menu wakeup, and default-on `AutoRecordGamePath`.

### [v0.4.2](https://github.com/AliceJump/ok-ap-lite/releases/tag/v0.4.2) — Live Zero-Restart Theme Switching

![v0.4.2 Live Zero-Restart Theme Switching & Split Overlay Control](docs/gifs/v042-live-themes.gif)

- Instant theme switching (`Default Dark`, `Sakura`, `Neon`, `Pearl Light`) across tray and in-game overlay, split `Game Overlay` toggle/submenu row, 220px compact menu cap, and spring stroke checkmarks.

### [v0.4.1](https://github.com/AliceJump/ok-ap-lite/releases/tag/v0.4.1) — Foreground Mount Watchdog & Borderless-Fullscreen Z-Order

- *Low-level window event & watchdog hardening*: Added `EVENT_SYSTEM_MINIMIZEEND` / `DESKTOPSWITCH` hooks, `10 × 75 ms` settle retries, a `1000 ms` unmounted self-heal watchdog, and automatic `HWND_TOPMOST` lift over borderless-fullscreen Unity windows.

### [v0.4.0](https://github.com/AliceJump/ok-ap-lite/releases/tag/v0.4.0) — Custom AVX2 SIMD Native OCR Engine (`-67%` Bundle Size)

- *Inference engine rewrite & binary shrink*: Replaced external OCR runtime with native C++/Zig `okap-ocr.dll` (AVX2 SIMD operators), cutting Offline Full ZIP size by **67%** (`45.86 MiB → 15.18 MiB`, unpacked `71.09 MiB → 22.85 MiB`), plus live DWM `BlurBehind` capsule backdrop.

### [v0.3.0](https://github.com/AliceJump/ok-ap-lite/releases/tag/v0.3.0) — Coaxial Rotary Header, Inline Regex Validator & 5-State Capsule

![v0.3.0 Coaxial Rotary Header, Inline Regex Validator & 5-State Capsule](docs/gifs/v030-rotary-capsule-regex.gif)

- Coaxial `Triggers / Daily / Manage` rotary ring header, `96dp` inline multi-line regex card with live red-border syntax validation, 5-state zero-dot ambient HUD scenes, and `theme.ini` support.

### [v0.2.0](https://github.com/AliceJump/ok-ap-lite/releases/tag/v0.2.0) — On-Demand `.okpkg` Architecture & Full Daily/Combat Suite

![v0.2.0 On-Demand .okpkg Components & Full Daily Automation](docs/gifs/v020-components-daily.gif)

- Dual-edition release (Single EXE + 8 SHA-256 `.okpkg` packs / Offline Full ZIP); full native C++ port of Auto Combat, Character Portrait Manager, 3 minigames, One-Click Daily (20-stage Commission & Multi-Account), recursive Home Orders, 44-waypoint Teleport, Windows Task Scheduler, UID Blur/Inpaint, COCO Editor, and headless CLI.

### [v0.1.0](https://github.com/AliceJump/ok-ap-lite/releases/tag/v0.1.0) — 322.5 KiB Single-EXE Native Initial Release

![v0.1.0 Single-EXE Native Win32 Core Triggers](docs/gifs/v010-core-triggers.gif)

- `322.5 KiB` zero-dependency Win32 x64 executable with 4 built-in triggers (Skip Dialog, Green/Yellow/Red Star Link, F-row Icon Pickup, Hold-Shift Auto Sprint) and translucent left HUD capsule.

## CLI & Local Data

```powershell
.\ok-ap-tray.exe -t 1 -e -h                                       # Headless One-Click Daily and exit on completion
.\ok-ap-tray.exe -t 6 --timeout-hours 2 -e                        # Run queued routes with a 2-hour timeout
.\ok-ap-tray.exe --install-component vision --package-dir .\components
.\ok-ap-tray.exe --debug                                          # Enable diagnostic tasks 7-11 & COCO Template Editor
```

- **Task IDs (`-t`)**: `1` One-Click Daily · `2` Home Daily · `3` Commission Daily · `4` Daily Claim · `5` Home Orders · `6` Run Route · `7–11` Diagnostics (Screenshot / Input / Lockpick Bars / UI Nav / Teleport). Exit codes: `0` success, `1` failed/timeout, `2` invalid args, `3` busy/cancelled, `5` missing component.
- **Data Directory (`%LOCALAPPDATA%\ok-ap-lite`)**: `settings.ini` / `menu.ini` / `overlay.ini`, `theme.ini` & `themes\*`, `char\` (portrait bindings), `configs\account_scoped_overrides.json`, `reports\`, `logs\` & `screenshots\` (redraw boxes via [`scripts/restore_log_screenshots.py`](scripts/restore_log_screenshots.py)), and `components\` (portable ZIP uses adjacent `.ok-ap-portable` `components\`).

## Build from Source & License

```powershell
py -3.12 -m venv .venv
.\.venv\Scripts\python.exe -m pip install -r requirements-build.txt
.\build.ps1 -Test   # Or .\build.ps1 -Zig zig -Test; see docs/map-assets.md for map asset generation
```

- **Credits**: Native Win32 port of [`longer-sausage/ok-ap`](https://github.com/longer-sausage/ok-ap/tree/350cfa7) (baseline `10da24a..350cfa7`), with framework patterns inspired by [`ok-script`](https://github.com/ok-oldking/ok-script) and tray UX from [`codex-muti`](https://github.com/AliceJump/codex-muti).
- **License**: [GNU Affero General Public License v3 (AGPL-3.0)](LICENSE); third-party notices in [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md), [`src/jenga/vision/licenses`](src/jenga/vision/licenses), and [`scripts/prepare_ocr.py`](scripts/prepare_ocr.py).
