<h1 align="center">ok-ap-lite</h1>

<p align="center">
  《蓝色星原：旅谣》Windows x64 纯原生托盘助手（零 Python 依赖 · C++/Zig + AVX2 SIMD OCR）<br />
  <i>仅通过常规窗口截图与系统输入接口交互，无内存读写、无游戏文件修改；开源免费仅供学习交流，请遵守游戏公平运营规则并自担风险。</i>
</p>

<div align="center">

![Platform](https://img.shields.io/badge/platform-Windows%20x64-0078D4)
[![GitHub release](https://img.shields.io/github/v/release/AliceJump/ok-ap-lite)](https://github.com/AliceJump/ok-ap-lite/releases)
[![Downloads](https://img.shields.io/github/downloads/AliceJump/ok-ap-lite/total)](https://github.com/AliceJump/ok-ap-lite/releases)
[![Build](https://github.com/AliceJump/ok-ap-lite/actions/workflows/build.yml/badge.svg)](https://github.com/AliceJump/ok-ap-lite/actions/workflows/build.yml)
[![License: AGPL v3](https://img.shields.io/badge/License-AGPLv3-blue.svg)](LICENSE)

</div>

### [English Readme](README_en.md) | 中文说明

## 下载与统计

| 发行版本 | 说明 |
| --- | --- |
| [最简版 · 单文件 `ok-ap-tray.exe`](https://github.com/AliceJump/ok-ap-lite/releases/latest/download/ok-ap-tray.exe) (`826 KiB`) | 双击即用（跳剧情 / 辅助星结 / 图标拾取 / 自动冲刺），其余模块在 `管理 → 功能组件` 按需 SHA-256 校验热装 |
| [完整版 · 离线 ZIP（Releases）](https://github.com/AliceJump/ok-ap-lite/releases/latest) (`17.0 MiB`) | 解压至可写目录后双击 `ok-ap-tray.exe`，内置全部 8 个 `.okpkg` 组件（路线、战斗、日常、地图、6 语种 OCR） |

![downloads](./.github/stats/downloads.svg)

## 功能与快捷键速览

- **支持客户端**：`AzurPromilia.exe` / `AzurPromiliaJP.exe`（常规识别要求 16:9 前台窗口；游戏若以管理员运行，助手需相同权限）。

| 常驻触发 | 作用 | 一次性任务 / 管理 | 作用 |
| --- | --- | --- | --- |
| 跳剧情 | 自动跳过对话、确认弹窗与教程 | 一键日常 (`-t 1`) | 按序执行家园每日、委托每日、每日收菜（支持多账号与报告） |
| 辅助星结 | 绿/黄/红圆环识别自动点击准心 | 家园每日 (`-t 2`) | 家园建筑与牧场一键收取 |
| 自动收集 | 拾取/挖矿/砍树 + F 选中行正则黑名单 | 委托每日 (`-t 3`) | 3 类 20 关连刷，体力容错识别与自动 `1x–3x` 倍数开箱 |
| 自动冲刺 | 按住 `Shift` 0.5s 连冲与 `1–3` 人轮换 | 每日收菜 (`-t 4`) | 邮件、免费礼盒、日/周活跃与大月卡奖励 |
| 自动小游戏 | 音游 (`A`/`D`)、宝箱开锁、祖赞卡之梯 | 一键家园订单 (`-t 5`) | 库存盘点 + 递归配方并行排产与提交 |
| 自动战斗 | 队伍头像识别、冷却轮换与破盾优先 | 运行路线 / 路线管理 (`-t 6`) | 双栏录制编辑、V3 路线队列循环、闪光奇波自动暂停 |

| 交互操作 | 触发方式 | 按需 `.okpkg` 组件 | 启用范围 |
| --- | --- | --- | --- |
| 解锁 / 拖动 / 编辑浮层 | `Ctrl + Alt + F10`（或托盘 `游戏浮层 →`） | 主程序内置 | 跳剧情、星结、按图标收集、冲刺 |
| 全局暂停 / 继续 | `Ctrl + Alt + F11`（或启停键 `F9–F12`） | `runtime` + `vision` | 自动战斗、小游戏、日常页面识别 |
| 呼出六扇区星环轮盘 | 长按已选启停键 `F9–F12`（≥180 ms） | `ocr-core` + `ocr-main`/`ko` + `ocr-regex` | 订单、委托体力、多账号、正则名称过滤 |
| 唤醒已运行托盘菜单 | 再次双击 `ok-ap-tray.exe` 或点托盘图标 | `maps` + `ui-locales` | 路线管理/导航、4 图 44 点位传送、多语言界面 |

## 各版本更新与实机展示（[双语完整日志 CHANGELOG.md](CHANGELOG.md)）

### [v0.5.0](https://github.com/AliceJump/ok-ap-lite/releases/tag/v0.5.0) — 原生双栏路线管理与闪光奇波保护

![v0.5.0 路线管理与闪光奇波自动暂停](docs/gifs/v050-route-kibo.gif)

- 原生 Win32 双栏 `路线管理`（路段录制/追加/重录/预览、`单次导航` 与 `刷闪` 模式、多路线队列循环与 `route_plans.json` 方案存取）。
- 纯原生兼容上游 V3 路线目录（不执行外部 Python `meta.py`），集成多线程小地图定位、SIFT 视角对齐、高空起降及闪光奇波金环自动暂停提醒。

### [v0.4.5](https://github.com/AliceJump/ok-ap-lite/releases/tag/v0.4.5) — 委托自动 `1x–3x` 开箱与全链路识别加固

![v0.4.5 委托体力恢复与自动多倍领取](docs/gifs/v045-commission-multiplier.gif)

- 委托体力斜杠漏识恢复（`69240 → 69/240`）并自动选择最高可领开箱倍数（`1x–3x`）；家园订单连字库存精确前后缀恢复。
- 6 语种跳剧情弹窗校验与采集黑名单扩充、地图 OpenCC `t2s` 归一化 + 3 起点 DCT 哈希拖动重试、加载暂停倒计时及战斗血条渐变过滤/全默认队伍防误触保护。

### [v0.4.4](https://github.com/AliceJump/ok-ap-lite/releases/tag/v0.4.4) — 六扇区星环轮盘与混合「或」变色龙胶囊

![v0.4.4 星环轮盘与混合或状态胶囊](docs/gifs/v044-radial-mixed-hud.gif)

- 长按 `F9–F12` 呼出逐像素 SDF 六扇区星环轮盘 + AR 准心锁定脉冲；单层 30dp 呼吸皇冠与 4 秒无变化解耦渐隐（保留变色龙取色流光外框）。
- 非 16:9 或局部受阻采用混合「或」运行态：可运行任务继续工作，仅受阻项标红并附 2 秒冷却原因微弹窗。

### [v0.4.3](https://github.com/AliceJump/ok-ap-lite/releases/tag/v0.4.3) — 彗星入托引导与三环波纹唤醒

![v0.4.3 启动彗星入托引导与重复启动波纹唤醒](docs/gifs/v043-tray-guide.gif)

- 冷启动划出贝塞尔彗星轨迹飞入系统托盘（折叠在 `^` 区时浮出毛玻璃提示卡）；重复双击三环波纹直接唤醒菜单；默认自动记录运行中游戏路径。

### [v0.4.2](https://github.com/AliceJump/ok-ap-lite/releases/tag/v0.4.2) — 免重启四套主题实时换肤

![v0.4.2 四套内置主题实时切换与浮层分体控制](docs/gifs/v042-live-themes.gif)

- `默认暗夜 / 樱落暮色 / 极夜霓虹 / 珍珠浅色` 免重启同步换肤；底栏「游戏浮层」分体开关/展开解锁重置；220 px 紧凑排版与两段式弹簧勾选笔触。

### [v0.4.1](https://github.com/AliceJump/ok-ap-lite/releases/tag/v0.4.1) — 前台挂载看门狗与无边框全屏置顶加固

- *底层窗口事件与自愈修复*：接入 `EVENT_SYSTEM_MINIMIZEEND` / `DESKTOPSWITCH` 钩子、`10 × 75 ms` 稳定重试、`1000 ms` 未挂载自愈看门狗，以及 Unity 无边框全屏 `HWND_TOPMOST` 自动抬升。

### [v0.4.0](https://github.com/AliceJump/ok-ap-lite/releases/tag/v0.4.0) — 自研 AVX2 SIMD OCR 引擎（完整包体积 `-67%`）

- *推理引擎重构与体积瘦身*：自研原生 C++/Zig `okap-ocr.dll`（AVX2 SIMD 算子），离线完整版 ZIP 由 `45.86 MiB` 直降至 **`15.18 MiB`**（解压后 `71.09 MiB → 22.85 MiB`），新增胶囊实时背景模糊（`BlurBehind`）。

### [v0.3.0](https://github.com/AliceJump/ok-ap-lite/releases/tag/v0.3.0) — 同轴三分类转盘、内嵌正则校验与五态胶囊

![v0.3.0 同轴转盘顶栏、内嵌正则实时校验与五态胶囊](docs/gifs/v030-rotary-capsule-regex.gif)

- `常驻 / 日常 / 管理` 同轴圆环顶栏、`96dp` 内嵌多行正则实时红框语法校验、五态无圆点意境胶囊（流云/流萤/定格/红脉冲/丝带）与 `theme.ini` 主题配置。

### [v0.2.0](https://github.com/AliceJump/ok-ap-lite/releases/tag/v0.2.0) — 按需 `.okpkg` 组件架构与全套日常/战斗移植

![v0.2.0 按需组件包管理与全套日常任务](docs/gifs/v020-components-daily.gif)

- 双版本分发（单 EXE + 8 个 SHA-256 `.okpkg` 组件 / 离线完整 ZIP）；原生移植自动战斗、角色头像管理、三合一小游戏、一键日常（含 20 关委托与多账号）、递归家园订单、44 点位传送、Windows 计划任务、UID 遮挡、COCO 标注器与无头 CLI。

### [v0.1.0](https://github.com/AliceJump/ok-ap-lite/releases/tag/v0.1.0) — 322.5 KiB 单文件原生初版

![v0.1.0 单文件原生核心触发器](docs/gifs/v010-core-triggers.gif)

- `322.5 KiB` 零依赖单 EXE 初版：内置跳剧情、绿/黄/红辅助星结、F 行图标自动收集、按住 Shift 自动冲刺及左侧半透明状态胶囊。

## 命令行与本地数据

```powershell
.\ok-ap-tray.exe -t 1 -e -h                                       # 无头执行 1 号任务（一键日常）并在结束后退出
.\ok-ap-tray.exe -t 6 --timeout-hours 2 -e                        # 运行路线队列，限时 2 小时
.\ok-ap-tray.exe --install-component vision --package-dir .\components
.\ok-ap-tray.exe --debug                                          # 启用调试工具（7-11 号测试任务、模板截图与 COCO 标注）
```

- **任务编号 `-t`**：`1` 一键日常 · `2` 家园每日 · `3` 委托每日 · `4` 每日收菜 · `5` 一键家园订单 · `6` 运行路线 · `7–11` 调试测试（截图 / 交互 / 宝箱条带 / 页面导航 / 传送）；退出码：`0` 成功、`1` 失败/超时、`2` 参数错误、`3` 忙/取消、`5` 缺少组件。
- **数据目录 `%LOCALAPPDATA%\ok-ap-lite`**：`settings.ini` / `menu.ini` / `overlay.ini`（任务与浮层配置）、`theme.ini` 与 `themes\*`（主题外观）、`char\`（角色头像绑定）、`configs\account_scoped_overrides.json`（多账号覆盖）、`reports\`（日常报告）、`logs\` 与 `screenshots\`（可用 [`scripts/restore_log_screenshots.py`](scripts/restore_log_screenshots.py) 还原检测框）、`components\`（便携版使用主程序旁带 `.ok-ap-portable` 的目录）。

## 从源码构建与许可

```powershell
py -3.12 -m venv .venv
.\.venv\Scripts\python.exe -m pip install -r requirements-build.txt
.\build.ps1 -Test   # 或 .\build.ps1 -Zig zig -Test；地图素材生成见 docs/map-assets.md
```

- **致谢与来源**：移植自 [`longer-sausage/ok-ap`](https://github.com/longer-sausage/ok-ap/tree/350cfa7)（基线 `10da24a..350cfa7`），框架行为参考 [`ok-script`](https://github.com/ok-oldking/ok-script)，托盘交互参考 [`codex-muti`](https://github.com/AliceJump/codex-muti)。
- **开源许可**：[GNU Affero General Public License v3 (AGPL-3.0)](LICENSE)；第三方组件许可详见 [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md)、[`src/jenga/vision/licenses`](src/jenga/vision/licenses) 与 [`scripts/prepare_ocr.py`](scripts/prepare_ocr.py)。
