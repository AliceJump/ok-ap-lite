# ok-ap-lite

[![Build](https://github.com/AliceJump/ok-ap-lite/actions/workflows/build.yml/badge.svg)](https://github.com/AliceJump/ok-ap-lite/actions/workflows/build.yml)
[![Release](https://img.shields.io/github/v/release/AliceJump/ok-ap-lite?label=release)](https://github.com/AliceJump/ok-ap-lite/releases/latest)
[![Platform](https://img.shields.io/badge/platform-Windows%2010%2F11%20x64-0078D6)](#downloads--quick-start)
[![License: AGPL v3](https://img.shields.io/badge/License-AGPL%20v3-blue.svg)](LICENSE)

[简体中文](README.md) | **English** · [Releases & Changelog](https://github.com/AliceJump/ok-ap-lite/releases)

A lightweight, pure-native **C++17 / Win32** system-tray assistant for *Azur Promilia* (《蓝色星原：旅谣》). Zero Python runtime dependencies—driven purely by window-region computer vision and standard `SendInput` events, with **no process injection, no memory reading/writing, and no game file modification**.

> [!CAUTION]
> Third-party automation tools may violate the game's Terms of Service. Use strictly at your own risk for educational and research purposes.

## Downloads & Quick Start

Grab the latest build from [GitHub Releases](https://github.com/AliceJump/ok-ap-lite/releases/latest):

| Edition | Size | Best For |
| :--- | :--- | :--- |
| **`ok-ap-tray.exe` (Minimal EXE)** | `~770 KiB` | Single-file executable with Skip Dialog, Star Link, basic Auto Gather, and Auto Sprint built in; install optional packs on demand *(defaults to Simplified Chinese UI until `ui-locales` is installed)* |
| **`ok-ap-lite-*-full-windows-x64.zip` (Offline Full ZIP)** | `~17 MiB` | Portable bundle with all 8 SHA-256 verified `.okpkg` packs pre-installed (`runtime`, `vision`, `ocr-core`, `ocr-main`, `ocr-ko`, `ocr-regex`, `ui-locales`, `maps`; OCR uses 2 recognition models: CJK+Latin and Korean) |

1. **Setup**: Run the game in a **`16:9` windowed or borderless resolution** (`1920×1080` recommended, `1280×720` minimum). Run `ok-ap-tray.exe` as **Administrator** if the game runs elevated.
2. **In-Game HUD**: Press `Ctrl + Alt + F9` to toggle unlocking or re-locking the frosted HUD capsule (drag to reposition or edit tasks directly over gameplay).
3. **Pause & Radial Wheel**: Press `Ctrl + Alt + F11` (or tap `F9–F12`, configurable in General Settings) to pause/resume; **hold `F9–F12` for `≥ 180 ms`** while the game is in the foreground to summon the 6-sector Quick Radial Wheel at your cursor.

## Live In-Game & UI Effects

### 1. Adaptive Frosted HUD Capsule, Star-Link AR Reticle & 6-Sector Radial Wheel

The HUD capsule blurs live gameplay behind it and tints its marquee border from ambient scene colors. Star-Link hits trigger a transient AR lock-on reticle, holding the hotkey pops up the 6-sector radial wheel, and non-`16:9` windows automatically pause with a clear aspect-ratio warning.

![In-Game Frosted HUD Capsule, Star-Link AR Reticle, and 6-Sector Radial Wheel](docs/gifs/hud-radial-reticle.gif)

### 2. Coaxial 3-Page Rotary Header, Live Theme Hot-Swap & Inline Regex Validation

Spin the coaxial rotary header across **Resident / Daily / Manage**, hot-swap **Default / Sakura Dusk / Midnight Neon / Daylight Pearl** palettes without restarting, and validate PCRE2 exclusion rules live inside the inline multiline editor with instant red fault highlights.

![Coaxial Rotary Header, Live Theme Hot-Swap, and Inline Regex Validation](docs/gifs/rotary-themes-regex.gif)

### 3. First-Launch Comet Tray Guide & Triple-Ring Wakeup

On first launch, a glowing comet trails sparkles into the tray chevron with a frosted callout card; re-launching `ok-ap-tray.exe` while already resident locates the tray icon with three concentric halo rings and opens the flyout automatically.

![Bezier Comet Tray Guide and Triple-Ring Wakeup](docs/gifs/tray-comet-wakeup.gif)

### 4. Modular `.okpkg` Component Store & Theme-Synced Compact Route Manager

Install, inspect, or remove all 8 SHA-256 verified `.okpkg` packs in **Manage → Components**, and manage V3 waypoint-anchored routes, multi-map queues, and saved route plans inside the compact, custom-drawn **Route Manager** synced live with all four UI themes.

![Modular Component Store and Theme-Synced Compact Route Manager](docs/gifs/components-routes-daily.gif)

## Core Features

| Category | Feature | Highlights |
| :--- | :--- | :--- |
| **Resident Triggers** | **Skip Dialog & Star Link** | Detects dialog skip prompts (with optional system Confirm popup handling) and red/yellow/green Star-Link rings with sub-frame arc fitting (built into Minimal EXE) |
| **Resident Triggers** | **Auto Gather & Auto Sprint** | Matches `F` mining/logging/pickup icons with optional SIMD OCR + PCRE2 regex blacklists; cycles 1–3 team members while sprinting |
| **Resident Triggers** | **Auto Minigames & Combat** | Covers Zuzanka's Ladder, Rhythm Game (input lead compensation), and Chest Lockpick; executes skill/combo rotations per captured character portrait |
| **One-Time Jobs** | **Daily & Homeland (`CLI 1–5`)** | `1` All-in-One Daily (multi-account rotation & 5-state summary), `2` Homeland (harvest & hatched Kibo claim), `3` Commissions, `4` Claim Rewards, `5` Homeland Orders |
| **One-Time Jobs** | **World Routes & Shiny Hunt (`CLI 6`)** | SIFT/ORB minimap localization across 4 world maps & 44 waypoints (see [`docs/map-assets.md`](docs/map-assets.md)) with a native 55×55 CNN Shiny Kibo encounter detector |

## CLI & Building from Source

> [!NOTE]
> For upstream compatibility, **`-h` always means `--headless`**. Pass `--help` to view CLI documentation.

```powershell
# Run a one-time job and exit upon completion (1=daily, 2=home, 3=commission, 4=claim, 5=home-orders, 6=route)
.\ok-ap-tray.exe -t 1 -e

# Run a single resident trigger in headless console mode (combat / dialog / star-link / sprint / pickup / minigame; Ctrl+C to stop)
.\ok-ap-tray.exe -h -t combat

# Inspect or install optional components, or start the tray paused
.\ok-ap-tray.exe --list-components
.\ok-ap-tray.exe --install-component all --package-dir <PACKAGE_DIR>
.\ok-ap-tray.exe --paused

# Build starter EXE, all 8 .okpkg packs, offline ZIP, and run C++ unit tests (requires Python 3.11+ and requirements-build.txt)
.\build.ps1 -Test
```

## Credits & License

* Automation workflows, vision thresholds, and map waypoint datasets adapted from [longer-sausage/ok-ap](https://github.com/longer-sausage/ok-ap/tree/908d044) and [ok-oldking/ok-script](https://github.com/ok-oldking/ok-script).
* Multi-agent engineering workflow inspired by [AliceJump/codex-muti](https://github.com/AliceJump/codex-muti).
* Licensed under **[GNU AGPL v3.0](LICENSE)**; see **[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)** for third-party library and model attributions.
