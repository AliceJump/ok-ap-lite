# ok-ap-lite

[![Build](https://github.com/AliceJump/ok-ap-lite/actions/workflows/build.yml/badge.svg)](https://github.com/AliceJump/ok-ap-lite/actions/workflows/build.yml)
[![Release](https://img.shields.io/github/v/release/AliceJump/ok-ap-lite?label=release)](https://github.com/AliceJump/ok-ap-lite/releases/latest)
[![Platform](https://img.shields.io/badge/platform-Windows%2010%2F11%20x64-0078D6)](#下载与快速上手)
[![License: AGPL v3](https://img.shields.io/badge/License-AGPL%20v3-blue.svg)](LICENSE)

**简体中文** | [English](README_en.md) · [发布页与历史更新](https://github.com/AliceJump/ok-ap-lite/releases)

面向《蓝色星原：旅谣》（*Azur Promilia*）的纯原生 **C++20 / Win32** 轻量系统托盘助手。零 Python 运行时依赖，全部基于窗口局部画面识别与标准 `SendInput` 键鼠事件驱动，**不注入进程、不读写游戏内存、不修改任何客户端文件**。

> [!CAUTION]
> 任何第三方自动化工具均可能违反游戏服务条款。请自行评估风险，仅用于学习与技术研究。

## 下载与快速上手

前往 [GitHub Releases](https://github.com/AliceJump/ok-ap-lite/releases/latest) 按需选择发行包：

| 版本 | 体积 | 适用场景 |
| :--- | :--- | :--- |
| **`ok-ap-tray.exe`（最简版）** | `~770 KiB` | 单文件即点即用；内置跳剧情、辅助星结、基础图标拾取与连续冲刺，其余模块可在菜单内按需下载 |
| **`ok-ap-lite-*-full-windows-x64.zip`（完整版）** | `~17 MiB` | 预置全部 8 个离线校验组件（含原生 SIMD 多语种 OCR、路线导航与刷闪等），解压到任意可写目录即用 |

1. **运行准备**：游戏需保持 **`16:9` 窗口或无边框分辨率**（推荐 `1920×1080`，最低 `1280×720`）；若游戏以管理员权限启动，请同样以**管理员身份**运行 `ok-ap-tray.exe`。
2. **游戏内浮层**：`Ctrl + Alt + F10` 解锁或重新锁定左上角毛玻璃状态胶囊（解锁后可直接拖拽定位或展开三页完整菜单）。
3. **暂停与轮盘**：`Ctrl + Alt + F11`（或短按已配置的 `F9–F12`）一键暂停/恢复；在游戏前台**长按 `F9–F12` 满 `180 ms`** 可在准星处呼出六扇区快捷轮盘，划选松开即可盲切功能。

## 实机画面与动态效果

### 1. 自适应毛玻璃胶囊、星结锁定准星与六扇区轮盘

胶囊实时模糊背后游戏画面并采样环境色驱动流光边框；星结缩圈命中时叠加瞬态锁定准星，长按热键即刻展开六扇区快捷轮盘，遇到非 `16:9` 分辨率自动挂起并醒目提示。

![游戏内毛玻璃胶囊、星结准星与六扇区快捷轮盘](docs/gifs/hud-radial-reticle.gif)

### 2. 三页同轴转盘、四套主题热切换与行内正则校验

顶栏同轴转盘在 **常驻 / 日常 / 管理** 三页间丝滑轮转；支持 **默认 / 樱落暮色 / 极夜霓虹 / 珍珠浅色** 四套主题免重启热切换，并在行内多行编辑器中提供 PCRE2 正则语法实时标红校验。

![同轴转盘、实时主题热切换与行内正则校验](docs/gifs/rotary-themes-regex.gif)

### 3. 首次启动流光彗星引导与二次启动水波唤醒

首次冷启动时自光标发射贝塞尔流光彗星落入托盘区并弹出毛玻璃指引气泡；进程驻留期间再次运行程序，自动定位托盘图标绽放三圈水波纹并就地展开主面板。

![托盘流光彗星引导与水波唤醒](docs/gifs/tray-comet-wakeup.gif)

### 4. 模块化 `.okpkg` 组件管理与紧凑主题联动路线工作台

「管理 → 功能组件」支持 8 个 SHA-256 签名组件包按需安装、查看与卸载；自绘圆角 **路线管理** 面板实时同步四套界面主题，将 V3 路线与路段编辑、多图队列编排与方案存取收纳于紧凑双页卡片中。

![组件管理与紧凑主题联动路线工作台](docs/gifs/components-routes-daily.gif)

## 核心功能速览

| 分类 | 功能项 | 说明 |
| :--- | :--- | :--- |
| **常驻触发** | **自动跳剧情 / 辅助星结** | 识别剧情跳过提示与红/黄/绿星结圆环光效，自动精准触发（内置于单文件 EXE） |
| **常驻触发** | **自动收集 / 连续冲刺** | 核对 `F` 挖矿、砍树、拾取图标并支持 OCR + 正则黑名单过滤；支持 1–3 名角色轮切冲刺 |
| **常驻触发** | **自动小游戏 / 自动战斗** | 覆盖祖赞卡之梯、音游（输入延迟补偿）、宝箱开锁；按已采集队伍头像自动轮转技能与连携 |
| **单次任务** | **日常与家园（`CLI 1–5`）** | `1` 一键日常（支持多账号轮换与汇总报告）、`2` 家园每日、`3` 委托每日、`4` 每日收菜、`5` 家园订单 |
| **单次任务** | **大世界路线与刷闪（`CLI 6`）** | 基于内置 4 张区域地图（44 个传送点，详见 [`docs/map-assets.md`](docs/map-assets.md)）实现小地图特征定位导航与闪光奇波识别停驻 |

## 命令行与本地构建

> [!NOTE]
> 为兼容上游脚本习惯，**`-h` 固定代表 `--headless`（无界面后台模式）**；查看命令行帮助请使用 `--help`。

```powershell
# 执行单次任务后自动退出（1=日常, 2=家园, 3=委托, 4=收菜, 5=家园订单, 6=路线）
.\ok-ap-tray.exe -t 1 -e

# 无界面后台开启指定常驻触发器（Ctrl+C 退出）
.\ok-ap-tray.exe -h --triggers combat,dialog,star-link,pickup

# 本地编译全部二进制、离线组件包并运行 C++ 单元测试（依赖 Python 3.11+，自动配置 Zig/C++ 工具链）
.\build.ps1 -Test

# 在隔离沙盒中重新录制文档实机 GIF（需系统 PATH 含 ffmpeg）
.\.venv\Scripts\python.exe tools\record_demo.py
```

## 致谢与许可证

* 自动化任务逻辑、视觉阈值与地图传送数据整理自 [longer-sausage/ok-ap](https://github.com/longer-sausage/ok-ap/tree/350cfa7) 与 [ok-oldking/ok-script](https://github.com/ok-oldking/ok-script)。
* 多智能体协作流程参考 [AliceJump/codex-muti](https://github.com/AliceJump/codex-muti)。
* 本项目基于 **[GNU AGPL v3.0](LICENSE)** 开源；第三方库与模型权重声明见 **[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)**。
