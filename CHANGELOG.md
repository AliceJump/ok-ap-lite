# Changelog / 版本更新日志

All notable changes across `v0.1.0` – `v0.5.0` (中文 / English).

## [v0.5.0](https://github.com/AliceJump/ok-ap-lite/releases/tag/v0.5.0) — 2026-12-07

`ok-ap-tray.exe` 826 KiB · `Full ZIP` 17.0 MiB

![v0.5.0 Route Manager & Shiny Kibo Auto-Pause](docs/gifs/v050-route-kibo.gif)

**中文**
- **原生双栏路线管理器**：新增 `路线管理` 窗口，左栏支持新建、录制、追加、重录、预览路段与切换模式（`单次导航` / `刷闪`），右栏支持多路线排队、循环运行与 `route_plans.json` 方案保存/加载。
- **V3 路线零脚本兼容**：直接兼容上游 V3 路线目录结构，纯原生解析运行，不执行外部 Python `meta.py`。
- **视觉导航与闪光奇波保护**：多线程小地图定位与 SIFT 视角对齐、高空起降控制；识别到闪光奇波金环自动暂停并弹窗提醒。

**English**
- **Native Dual-Column Route Manager**: Added Win32 `Route Manager` for recording, appending, redoing, and previewing segments (`Single Walk` / `Shiny Hunt`) alongside multi-route queueing, loop execution, and `route_plans.json` scheme save/load.
- **Script-Free V3 Route Compatibility**: Loads upstream V3 route directories directly in native C++ without executing external Python `meta.py`.
- **Vision Alignment & Shiny Kibo Guard**: Multi-threaded minimap tracking, SIFT camera alignment, aerial takeoff/landing, and automatic pause + HUD alert upon Shiny Kibo gold-ring detection.

## [v0.4.5](https://github.com/AliceJump/ok-ap-lite/releases/tag/v0.4.5) — 2026-12-07

`ok-ap-tray.exe` 821 KiB · `Full ZIP` 15.3 MiB

![v0.4.5 Commission Stamina & Auto 1x-3x Multiplier](docs/gifs/v045-commission-multiplier.gif)

**中文**
- **委托体力容错与自动多倍开箱**：修复体力斜杠漏识（`69240` → `69/240`），结算开箱按当前体力自动选择最高可领倍数（`1x–3x`）。
- **订单、剧情与采集加固**：家园订单精确前后缀校验修复连字库存识别；跳剧情放宽勾选框并补齐 6 语种弹窗核验；扩充 6 语种自动收集黑名单；自动冲刺新增 `AfterSwitchDelayMs`。
- **地图、收菜与战斗稳定性**：地图标签 OpenCC `t2s` 归一化、3 起点拖动 + DCT 感知哈希复核与屏幕外回正按钮检测（Map ABI v3）；收菜加载期间暂停倒计时并单次 `Esc` 退店；战斗新增血条渐变过滤、单排首领血条边缘覆盖、隐藏 HUD 暂停爆发计时与全默认 3 人队伍防误触中止。

**English**
- **Commission Stamina Recovery & Auto `1x–3x` Claim**: Recovers missing-slash stamina OCR (`69240` → `69/240`) and selects the highest affordable `1x–3x` chest multiplier.
- **Orders, Dialog & Gathering Hardening**: Exact prefix/suffix stock checks for merged Home Order counts, widened Skip Dialog checkbox bounds with 6-locale popup verification, expanded 6-locale gathering blacklists, and `AfterSwitchDelayMs` for Auto Sprint.
- **Map, Claim & Combat Reliability**: OpenCC `t2s` map label normalization, 3-origin pan retries with DCT perceptual hash, and offscreen recenter detection (Map ABI v3); loading-paused `ensureMain` countdowns; combat HP gradient filtering, single-row boss bar edge coverage, hidden-HUD timer pause, and all-default 3-slot party abort guard.

## [v0.4.4](https://github.com/AliceJump/ok-ap-lite/releases/tag/v0.4.4) — 2026-12-07

`ok-ap-tray.exe` 818 KiB · `Full ZIP` 15.28 MiB

![v0.4.4 Astral Radial Wheel & Mixed-OR Chameleon HUD](docs/gifs/v044-radial-mixed-hud.gif)

**中文**
- **六扇区星环轮盘与 AR 准心**：长按启停热键 `F9–F12`（≥180 ms）呼出逐像素 SDF 六扇区轮盘快速切任务；星结锁定与名称过滤命中呈现 AR 准心脉冲反馈。
- **单层 30dp 呼吸皇冠与解耦渐隐胶囊**：统合单层呼吸皇冠与同轴三分类转盘顶栏；无变化 4 秒后底板与文字渐隐，保留 100% 变色龙实时取色流光边框与 29% 祥云粒子。
- **混合「或」运行态 HUD**：非 16:9 窗口或局部前置受阻时，可运行任务照常执行，仅受阻项标红并以 2 秒冷却微弹窗提示原因（兼容系统减弱动画）。

**English**
- **6-Sector Astral Radial Wheel & AR Reticle**: Hold `F9–F12` (≥180 ms) to summon a per-pixel SDF radial task wheel, paired with AR reticle lock pulses for Star Link and name-filter hits.
- **30dp Breathing Crown & Decoupled Chameleon Fade**: Unified single-tier breathing crown + coaxial rotary header; after 4s idle, capsule backdrop/text dim while keeping 100% live-sampled Chameleon border marquee and 29% cloud particles.
- **Mixed-OR HUD Status**: Non-16:9 or partial-prerequisite blocks let runnable tasks continue while highlighting only blocked items in red with a 2s-cooldown reason toast (Reduced Motion safe).

## [v0.4.3](https://github.com/AliceJump/ok-ap-lite/releases/tag/v0.4.3) — 2026-12-06

`ok-ap-tray.exe` 767 KiB · `Full ZIP` 15.22 MiB

![v0.4.3 Tray Launch Comet Guide & Ripple Wakeup](docs/gifs/v043-tray-guide.gif)

**中文**
- **首次启动彗星入托引导**：冷启动时自光标划出贝塞尔彗星轨迹与星尘粒子飞向通知区，收纳于 `^` 折叠区时浮出毛玻璃就绪提示卡。
- **重复双击三环波纹唤醒**：已有实例运行时再次双击 `ok-ap-tray.exe`，绽放三环波纹并直接弹出托盘主菜单。
- **自动记录游戏路径**：默认开启 `AutoRecordGamePath`，检测到运行中的 `AzurPromilia.exe` / `AzurPromiliaJP.exe` 自动补全路径。

**English**
- **Cold-Launch Comet Tray Guidance**: Launches a Bezier comet arc with sparkle particles toward the Windows notification tray, showing a frosted callout card when tucked inside the `^` overflow area.
- **Repeat-Launch Ripple Wakeup**: Double-clicking `ok-ap-tray.exe` while already running triggers a 3-ring ripple and opens the tray flyout menu directly.
- **Auto-Record Game Path**: Enabled `AutoRecordGamePath` by default to capture running `AzurPromilia.exe` / `AzurPromiliaJP.exe` paths automatically.

## [v0.4.2](https://github.com/AliceJump/ok-ap-lite/releases/tag/v0.4.2) — 2026-12-05

`ok-ap-tray.exe` 747 KiB · `Full ZIP` 15.2 MiB

![v0.4.2 Live Zero-Restart Theme Switching & Split Overlay Control](docs/gifs/v042-live-themes.gif)

**中文**
- **免重启实时换肤**：`管理 → 通用设置 → 界面主题` 即时切换 `默认暗夜`、`樱落暮色 (Sakura)`、`极夜霓虹 (Neon)`、`珍珠浅色 (Pearl)`，托盘与游戏内浮层同步刷新。
- **分体式「游戏浮层」控制行**：底栏左半直接开关胶囊显示，右侧箭头展开 `解锁/锁定浮层` 与 `重置位置` 子菜单。
- **紧凑 220px 排版与弹簧笔触**：默认菜单宽上限收敛至 220 px，采用两段式弹簧勾选与单选笔触动画。

**English**
- **Live Zero-Restart Theme Switching**: Switch instantly across `Default Dark`, `Sakura`, `Neon`, and `Pearl Light` in `Manage → General → UI Theme` across both tray and in-game overlay surfaces.
- **Split `Game Overlay` Footer Row**: Left click toggles HUD visibility directly; right arrow opens `Unlock/Lock Overlay` and `Reset Position`.
- **220px Compact Layout & Spring Strokes**: Refined 220px default menu width cap with two-stage spring checkmark and radio stroke animations.

## [v0.4.1](https://github.com/AliceJump/ok-ap-lite/releases/tag/v0.4.1) — 2026-12-04

`ok-ap-tray.exe` 736.5 KiB · `Full ZIP` 15.19 MiB

**中文**
- **前台窗口挂载自愈加固**：新增 `EVENT_SYSTEM_MINIMIZEEND` 与 `EVENT_SYSTEM_DESKTOPSWITCH` 系统事件钩子、`10 × 75 ms` 多步稳定重试与 `1000 ms` 未挂载看门狗巡检（覆盖 `LayerMode::off` 空前台交接）。
- **无边框全屏置顶保持**：Unity 无边框全屏切回时自动抬升胶囊 `HWND_TOPMOST` Z 序，防止状态条被游戏窗口遮挡。

**English**
- **Foreground Mount Watchdog & WinEvent Recovery**: Added `EVENT_SYSTEM_MINIMIZEEND` and `EVENT_SYSTEM_DESKTOPSWITCH` hooks, `10 × 75 ms` settle retries, and a `1000 ms` self-heal watchdog covering `LayerMode::off` null-foreground handoffs.
- **Borderless-Fullscreen Z-Order Lift**: Automatically re-asserts `HWND_TOPMOST` over borderless-fullscreen Unity windows so the HUD capsule never drops behind the game.

## [v0.4.0](https://github.com/AliceJump/ok-ap-lite/releases/tag/v0.4.0) — 2026-12-04

`ok-ap-tray.exe` 733.5 KiB · `Full ZIP` 15.18 MiB (**-67%**)

**中文**
- **自研 AVX2 SIMD 原生 OCR 引擎**：以纯原生 C++/Zig `okap-ocr.dll`（AVX2 SIMD `conv` / `im2col` / `transpose` / `fastExp`）替换外部推理运行时，离线完整包体积直降 **67%**（`45.86 MiB → 15.18 MiB`，解压后 `71.09 MiB → 22.85 MiB`）。
- **实时毛玻璃底基与主题扩展**：统一视觉与地图组件打包，状态胶囊接入系统级实时背景模糊（`BlurBehind` / `TintAlpha`）并扩展 `theme.ini` 配置项。

**English**
- **Custom AVX2 SIMD Native OCR Engine**: Replaced external inference runtimes with custom native C++/Zig `okap-ocr.dll` (AVX2 SIMD `conv` / `im2col` / `transpose` / `fastExp`), shrinking Offline Full ZIP size by **67%** (`45.86 MiB → 15.18 MiB`, unpacked `71.09 MiB → 22.85 MiB`).
- **Live Blur Backdrop & Theme Pack Expansion**: Unified vision/map packaging, added DWM live `BlurBehind` / `TintAlpha` capsule backdrop, and expanded `theme.ini` customization keys.

## [v0.3.0](https://github.com/AliceJump/ok-ap-lite/releases/tag/v0.3.0) — 2026-12-03

`ok-ap-tray.exe` 716.5 KiB · `Full ZIP` 45.86 MiB

![v0.3.0 Coaxial Rotary Header, Inline Regex Validator & 5-State Capsule](docs/gifs/v030-rotary-capsule-regex.gif)

**中文**
- **同轴三分类转盘顶栏**：引入 `常驻 / 日常 / 管理` 同轴圆环切换顶栏与左省略悬停完整提示气泡。
- **内嵌多行正则编辑与实时校验**：`96dp` 内嵌正则黑名单卡片，语法错误（如未闭合 `[`）即时亮起红框与故障指示灯。
- **五态无圆点意境胶囊与实时字体刷新**：流云巡航、流萤日常、暖橙定格暂停、红字异常脉冲、微光丝带待机五套胶囊内景，切语言即时刷新字体并开放 `theme.ini`。

**English**
- **Coaxial 3-Category Rotary Header**: Added coaxial `Triggers / Daily / Manage` rotary ring navigation and full-value hover tooltips for truncated labels.
- **Inline Multi-Line Regex Card & Live Validation**: Built-in `96dp` regex blacklist editor with instant red-border syntax error highlighting and fault lamp.
- **5-State Zero-Dot Capsule & Live Font Refresh**: Five ambient HUD scenes (cruising clouds, daily fireflies, amber pause freeze, red fault pulse, idle silk), `theme.ini` support, and instant UI font refresh on locale switch.

## [v0.2.0](https://github.com/AliceJump/ok-ap-lite/releases/tag/v0.2.0) — 2026-12-02

`ok-ap-tray.exe` 659.5 KiB · `Full ZIP` 45.8 MiB

![v0.2.0 On-Demand .okpkg Components & Full Daily Automation](docs/gifs/v020-components-daily.gif)

**中文**
- **双版本分发与按需 `.okpkg` 组件架构**：提供单文件最简版 + 8 个 SHA-256 校验热插拔 `.okpkg` 组件包与便携离线完整版 ZIP。
- **全套玩法与日常原生移植**：完成自动战斗与角色头像绑定、三合一小游戏（音游 / 宝箱开锁 / 祖赞卡之梯）、一键日常（家园每日 / 3 类 20 关委托每日 / 每日收菜 / 多账号覆盖与汇总报告）、递归配方家园订单及 4 图 44 点位地图传送。
- **系统集成与诊断工具链**：Windows 计划任务定时日常、WGC/GDI 采集后端、左下 UID 实时遮挡（Blur/Inpaint）、COCO 模板标注器、无头命令行（`-t` / `-e` / `-h`）、Explorer 重启托盘恢复及上游 `ok-ap` 配置导入器。

**English**
- **Dual-Edition & Hot-Swappable `.okpkg` Architecture**: Single-EXE Minimal edition with 8 SHA-256 verified hot-installable `.okpkg` packages alongside the portable Offline Full ZIP.
- **Full Native Gameplay & Daily Suite**: Native C++ port of Auto Combat & Character Portrait Manager, Rhythm/Treasure/Jenga minigames, One-Click Daily (Home, 20-stage 3-tier Commission, Claim, Multi-Account overrides & HTML/text reports), recursive Home Orders planner, and 4-map 44-waypoint Map Teleport.
- **System Integration & Diagnostics**: Windows Task Scheduler integration, WGC/GDI capture backends, live UID Blur/Inpaint cover, COCO Template Editor, headless CLI (`-t`, `-e`, `-h`), Explorer crash tray recovery, and upstream `ok-ap` config importer.

## [v0.1.0](https://github.com/AliceJump/ok-ap-lite/releases/tag/v0.1.0) — 2026-12-02

`ok-ap-tray.exe` 322.5 KiB

![v0.1.0 Single-EXE Native Win32 Core Triggers](docs/gifs/v010-core-triggers.gif)

**中文**
- **零 Python 依赖单文件原生初版**：`322.5 KiB` 纯原生 Win32 x64 托盘程序，双击即用。
- **四大内置常驻触发器**：跳剧情、辅助星结（绿/黄/红三色圆环识别准心辅助）、自动收集（F 当前选中行图标复核）、自动冲刺（按住 Shift 连续冲刺与切人）。
- **游戏内半透明胶囊与自适应托盘**：左侧状态胶囊（`Ctrl+Alt+F10` 解锁拖动、`Ctrl+Alt+F11` 全局暂停/继续）、悬停说明气泡与鼠标/触控自适应菜单行距。

**English**
- **Zero-Python Single-EXE Native Release**: `322.5 KiB` standalone Win32 x64 tray executable with zero external runtime dependencies.
- **4 Built-In Core Triggers**: Skip Dialog, Star Link aim assist (Green/Yellow/Red ring detection), F-selected-row icon Auto Pickup, and Hold-Shift Auto Sprint.
- **Translucent In-Game HUD & Adaptive Tray**: Left status capsule (`Ctrl+Alt+F10` unlock/drag, `Ctrl+Alt+F11` global pause/resume), hover tooltips, and mouse/touch adaptive menu density.
