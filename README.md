# ok-ap-lite

《蓝色星原：旅谣》的 Windows x64 原生托盘助手。下载小主程序 `ok-ap-tray.exe`，双击即可使用跳剧情、辅助星结、按图标拾取和冲刺。首次运行时任务默认关闭。高级任务、复杂视觉和文字识别按需安装，勾选任务前会显示所需组件及下载大小。

**已发布的 v0.1.0** 提供跳剧情、辅助星结、自动拾取、连续冲刺和游戏状态条。**下文介绍当前源码版**，包括新增的战斗、小游戏、日常任务和管理工具。[下载 v0.1.0 Windows x64](https://github.com/AliceJump/ok-ap-lite/releases/download/v0.1.0/ok-ap-tray.exe) · [发布记录](https://github.com/AliceJump/ok-ap-lite/releases) · [Windows 构建](https://github.com/AliceJump/ok-ap-lite/actions/workflows/windows.yml)

## 开始使用

1. 打开游戏，进入角色可操作的画面，再点 Windows 通知区域里的助手图标。左键、右键都可以打开菜单。
2. 点顶部状态行右侧的小图标，依次切换「常驻」「日常」「管理」。在「常驻」点任务名启停，点或悬停在任务行的箭头上，选项会在右侧弹出。鼠标悬停可查看说明。
3. 在「日常」点任务名会立即开始一次任务，再点正在执行的同一项可停止。三个类别底部都有暂停或继续、浮层、固定和退出四项操作。固定后可拖动托盘面板，未固定时点到外部即可收起。

「管理 → 通用设置」可选择游戏程序并启动，可选用 DX11。支持的游戏程序名为 `AzurPromilia.exe` 和 `AzurPromiliaJP.exe`。常规识别使用 16:9 游戏客户区，音游另有游戏区域定位。自动输入要求游戏在前台。游戏使用管理员权限时，助手也需使用相应权限。

### 安装可选组件

点需要额外组件的任务，或打开「管理 → 功能组件」。选择「安装所选」后，正式发布版从该版本的 GitHub Release 获取匹配文件。也可选择「本地安装」，打开与主程序同一次构建的 `.okpkg` 文件。多个所需文件放在同一目录即可。安装器在启用文件前校验 SHA-256。需要释放空间时可选择已安装组件并点「移除」。

| 使用场景 | 需要安装的组件 |
| --- | --- |
| 跳剧情、星结、按图标收集、冲刺 | 主程序即可运行。 |
| 自动战斗和角色管理、音游、宝箱开锁 | 高级任务组件。在同一个托盘进程中启用。 |
| 祖赞卡之梯、日常页面识别 | 高级任务及复杂图像识别组件。 |
| 物品名称过滤、委托文字、多账号识别 | 文字检测与推理引擎、所选语言的识别模型。需要正则匹配的任务还会列出名称匹配组件。 |

中文、日文和拉丁文字共用主识别模型，韩语使用独立的识别模型。程序根据当前功能和语言列出缺少的包。源码构建产生的 `build/components/` 目录可直接用于离线安装。

## 常驻任务

| 任务 | 使用方式 |
| --- | --- |
| 跳剧情 | 自动点击剧情跳过、确认和教程提示。 |
| 辅助星结 | 瞄准目标，助手识别射击提示后点击准心。可选绿、黄、红三色，默认要求环形或弧形。三色全关会检测全部颜色。可在右侧选项切换点击日志和调试框。 |
| 自动收集 | 在拾取、挖矿、砍树中选择所需类别，默认启用拾取。基础模式复核 F 当前选中行的图标。开启高级名称过滤或填写黑名单后，还会核对选中行的名称。每个类别有独立的正则黑名单，规则可用换行、逗号或顿号分隔。 |
| 自动冲刺 | 游戏前台按住左或右 Shift 半秒后开始，松手即停。可选 1–3 名角色，调整连续冲刺和切人间隔。单人模式保持当前角色。 |
| 自动小游戏 | 打开总开关，再在选项中启用所需玩法。祖赞卡之梯按图腾位置和运动时机投放。音游处理 A、D 的单键、双键和长按，可调输入延迟。宝箱开锁校准钥匙与条带，可显示调试框。 |
| 自动战斗 | 检测倒计时或敌方血条并确认队伍后进入战斗。根据角色头像、技能冷却和队伍状态轮换，首领破盾提示优先。可在「角色管理」绑定角色，末音、米砂、米蒂和涂山小玉有专属动作。 |

## 日常与管理

| 一次性任务 | 执行内容 |
| --- | --- |
| 一键日常 | 按家园每日、委托每日、每日收菜的顺序执行已勾选的项目。首次配置默认勾选家园每日。可按账号执行，并生成包含成功、失败、跳过和未处理项目的汇总报告。 |
| 家园每日 | 进入家园，处理升级提示并领取建筑和牧场产出，完成后回到主界面。 |
| 委托每日 | 从基础材料、首领挑战、武备获取三类共 20 关中选择目标。体力足够时重复挑战。默认由助手战斗，也可选择游戏内自动战斗。请先通关目标副本解锁托管，并在游戏设置开启自动领取原初之流宝箱。 |
| 每日收菜 | 依次领取邮件、免费惊喜盒子、日常与周常活跃、大月卡任务与奖励。商店要求识别已选的限时珍藏和免费领取按钮。「删除已读邮件」可单独关闭。 |

- 在**角色管理**里点「截取队伍头像」前，先让队伍头像显示在游戏里。核对三个槽位并保存绑定。历史头像按模板单独管理，同一角色可以保留多种外观。助手按角色在当前队伍的实际槽位使用对应策略。
- 在**账号配置**里每行填写一个游戏登录记录中已保存的账号，列表顺序就是日常执行顺序。开启一键日常的「多账户模式」后可以启用独立配置。选择账号和任务，勾选需要覆盖的设置，其余沿用全局值。账号切换会核对所选登录项再进入该轮任务。
- 通过**定时日常**可新增、修改、启停或删除 Windows 计划。可选每天、每周一、每月 1 日、单次，或自定义每隔几天或几小时执行。自定义间隔同时填写天数和小时数时按天数执行。还可设置开始时间、执行时限和完成后退出。Windows 在用户登录期间按计划启动助手。移动 EXE 后，更新所选计划可写入新路径。
- 在**通用设置**里选择游戏语言。自动模式为日服程序选择日语，其余选择简体中文。也可手动指定简繁中文、英语、日语、韩语或西班牙语，用于游戏文字和资源名识别。
- **截图方式**默认选用前台局部采集。选择「自动」后按 Windows Graphics Capture、前台局部采集、窗口 BitBlt、窗口完整渲染的顺序尝试。也可以指定首选方式。Windows Graphics Capture 的窗口接口适用于 Windows 10 1903 及以上版本。[微软窗口采集说明](https://learn.microsoft.com/zh-cn/windows/win32/api/windows.graphics.capture.interop/nf-windows-graphics-capture-interop-igraphicscaptureiteminterop-createforwindow)
- 开启**遮挡 UID**后，助手会在游戏左下覆盖 UID，可选 Blur 或 Inpaint，默认每秒刷新一次。手动和异常截图单独在落盘前覆盖 UID。

## 游戏内状态条

游戏在前台时，默认在左侧显示半透明状态条，列出已开启任务或当前状态。锁定时鼠标可穿透，无变化 4 秒后淡化。切出游戏或最小化时自动收起。远程桌面或游戏串流要看到状态条，请采集游戏所在的整个显示器。

| 操作 | 方法 |
| --- | --- |
| 锁定或解锁 | `Ctrl + Alt + F10`。解锁后可在浮层选择任务、切换类别和调整选项。按 Esc 或点锁定按钮可收起。 |
| 移动或关闭 | 解锁后拖动面板顶栏，松开时保存相对游戏窗口的位置。点顶栏关闭按钮可隐藏，之后可从托盘重新打开。 |
| 暂停或继续 | `Ctrl + Alt + F11`。保留任务勾选。继续后，锁定或关闭编辑面板并切回游戏即可恢复自动操作。 |

## 命令行与诊断

Windows PowerShell 示例。

```powershell
.\ok-ap-tray.exe --help
.\ok-ap-tray.exe --list-components
.\ok-ap-tray.exe --install-component vision --package-dir .\components
.\ok-ap-tray.exe -t 1 -e -h
.\ok-ap-tray.exe --headless --task AutoSprintTask
.\ok-ap-tray.exe -t 3 --timeout-hours 2 -e
.\ok-ap-tray.exe --debug
```

`-t` 或 `--task` 支持一次性任务序号、显示名、类名和完整模块名。`-h` 或 `--headless` 也可选单个常驻任务。该次命令单独运行所选任务，托盘已保存的勾选仍可恢复。`-e` 或 `--exit` 等待一次性任务结束并退出此次命令。`--timeout-hours N` 设置本次任务的执行时限，0 表示不限，最大 12 小时。已有托盘实例时会把请求交给它，同一时间运行一个一次性任务。

在 PowerShell 脚本中，可用 `(Start-Process .\ok-ap-tray.exe -ArgumentList '-t 1 -e -h' -Wait -PassThru).ExitCode` 获取结果。0 表示成功，1 表示执行失败或超时，2 表示参数无效，3 表示已有实例未能接收任务或任务已取消，5 表示需要安装匹配的组件。

| 编号 | 任务 |
| --- | --- |
| 1–4 | 依次为一键日常、家园每日、委托每日、每日收菜。 |
| 5 | 截图测试。等待设置的延迟后，保存游戏客户区的截图。 |
| 6 | 交互测试。通过 `post`、`foreground_post`、`pynput`、`pydirect` 或 `alt_click` 对应的原生输入方式，点击已识别的账号切换控件。 |
| 7 | 宝箱条带测试。绿色是检测区，红色是命中的条带，蓝色是被过滤的候选。可调阈值和保存首张命中截图。 |
| 8 | 界面导航测试。选择目标页面、超时和每次切换后的等待时间。 |

`--debug` 会在「日常」里显示 5–8 号工具。调试模式下，`Ctrl + Alt + S` 手动截图，`Ctrl + Alt + D` 保存助手自身的线程诊断。「管理 → 导出日志」可将日志和截图打成 ZIP，相同图片只保留一份。带检测框的截图将坐标保存在同名的 `_boxes.json` 中。需要恢复重复图片并重新画框时，可在装有 Python 和 Pillow 的环境运行 `python scripts/restore_log_screenshots.py <ZIP路径>`。[恢复脚本](scripts/restore_log_screenshots.py)

## 本地数据

下列路径相对于 `%LOCALAPPDATA%\ok-ap-lite\`。

| 位置 | 内容 |
| --- | --- |
| `settings.ini`、`menu.ini`、`overlay.ini` | 任务、识别与启动设置，托盘类别，以及浮层的开关与位置。 |
| `char\` | 角色头像 PNG 和按 UUID 管理的 `bindings.json`。 |
| `configs\account_scoped_overrides.json` | 账号顺序、稳定标识和独立设置。 |
| `reports\ok-ap-lite\一键日常\` | 本地日常汇总，可配置执行后自动打开。 |
| `screenshots\`、`logs\` | 手动或异常截图、检测框信息、点击日志和调试记录。 |
| `components\` | 已安装的组件、模型及随附许可。主程序按组件和内容哈希区分版本。 |

## 从源码构建

在 Windows x64 上准备 Python 3.12，以及 Visual Studio 的 x64 C++ 桌面工具和 Windows SDK，也可使用 Zig。构建脚本使用 CMake、Ninja、Pillow、`curl.exe` 和支持 Zstandard 的 `tar.exe`。在源码目录运行以下命令。

```powershell
py -3.12 -m venv .venv
.\.venv\Scripts\python.exe -m pip install -r requirements-build.txt
.\build.ps1 -Test
```

输出包括基础程序 `build\ok-ap-tray.exe`、独立组件包 `build\components\*.okpkg` 及第三方许可附件。指定 Zig 可使用 `.\build.ps1 -Zig zig -Test`。首次制作发行包会下载固定版本的 OpenCV 源码及 OCR 资源并核验 SHA-256。已有缓存可通过 `OKAP_OPENCV_SOURCE` 指向对应的 OpenCV 源码目录，或用 `-OcrCache <目录>` 复用 OCR 下载包。仅有主程序时可以运行基础功能。发行构建用 `-ReleaseTag vX.Y.Z` 指定在线组件所在的版本。

`-Test` 包含图像样本回放、角色和按键时序、日常流程、多账号覆盖、私有桌面菜单与浮层等原生回归。定时计划和交互测试使用隔离的测试后端。[构建脚本](build.ps1) · [测试目录](tests)

## 来源与许可

AliceJump 将 `longer-sausage/ok-ap` 的任务和识别逻辑移植为独立 Win32 程序。当前迁移基线是上游提交 `be97f3f`。图像模板、参考画面和对应测试来自上游，框架行为参考 ok-script，托盘交互参考 codex-muti。游戏画面与标识归各自权利人所有。[上游源码快照](https://github.com/longer-sausage/ok-ap/tree/be97f3f2f7f6dba55f2ac1d3f07091fa7f04f3ca) · [上游使用说明](https://github.com/longer-sausage/ok-ap/blob/be97f3f2f7f6dba55f2ac1d3f07091fa7f04f3ca/README.md) · [ok-script](https://github.com/ok-oldking/ok-script) · [codex-muti](https://github.com/AliceJump/codex-muti)

本项目代码采用 GNU Affero General Public License v3。OpenCV、ONNX Runtime、PaddleOCR 模型、PCRE2、Microsoft VC 运行库及其依赖按各自许可分发。构建脚本记录下载来源、校验值和随包许可。[项目许可证](LICENSE) · [视觉组件许可](src/jenga/vision/licenses) · [OCR 资源与许可](scripts/prepare_ocr.py)
