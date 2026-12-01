# ok-ap-lite

《蓝色星原：旅谣》的 Windows 轻量托盘助手，提供**跳剧情、辅助星结、自动拾取和连续冲刺**。四个任务共用一个原生 C++ 进程。识别任务只采集游戏窗口的局部画面，连续冲刺由按键事件驱动。发布程序是单个 `ok-ap-tray.exe`，可单独放在任意目录运行，无需安装 Python、Qt、OpenCV 或完整版 ok-ap。

## 使用

在最近一次成功的构建页面下载 `ok-ap-tray-windows-x64`，解压后双击 EXE。程序出现在 Windows 通知区域，所有任务初始均关闭。支持 x64 Windows 10 1703 及更高版本。[Windows 构建](https://github.com/AliceJump/ok-ap-lite/actions/workflows/windows.yml)

- **跳剧情**：点整行即可启停，自动处理剧情跳过确认和教程提示。
- **辅助星结**：点行首勾选区域启停。点击或悬停任务名可展开六个选项，包括检测绿、黄、红三色、要求环形、记录点击日志和画调试框。三种颜色全部关闭时，按原任务规则检测全部颜色。
- **自动拾取**：点整行启停。当 F 提示与采集图标在同一行时按 F，每次按键前重新识别。提示消失或选中另一种交互时停止。
- **连续冲刺**：点整行启停。在游戏前台按住左或右 Shift 半秒，当前角色会连续冲刺；松开 Shift 或切出游戏即停止。单独启用此项时不截屏。
- 两项一起开时，助手会在冲刺的松键间隔重新确认采集行，再按 F 拾取。
- 将鼠标停在任务名或选项上约半秒，可查看该项的说明。星结的六个选项以及右键菜单里的固定、退出也支持悬停提示。
- Esc 逐层收起菜单。右键托盘图标可固定面板或退出。
  未固定时，切到其他窗口或在菜单外按下鼠标会收起整个菜单；在两级菜单之间移动焦点可继续操作。固定后切换应用仍会保留面板。
- 识别任务需要游戏以前台窗口或无边框窗口显示 16:9 画面。切出游戏后停止操作，切回后自动恢复识别；连续冲刺需要重新按住 Shift。游戏以管理员身份运行时，助手也需以相同权限运行。

![四项托盘任务与辅助星结选项](docs/menu.png)

## 游戏内状态条

进入游戏时，左侧会出现一列半透明状态提示，列出已开启的任务。默认处于锁定状态，鼠标可以直接操作下面的游戏；切换到其他应用或最小化游戏时，状态条会收起。

| 操作 | 使用方式 |
| --- | --- |
| 解锁或锁定状态条 | `Ctrl + Alt + F10`。解锁后点任务可启停，点「辅助星结」旁的箭头可调六个选项。锁定后恢复游戏输入。 |
| 移动位置 | 解锁后拖动状态条顶部。松手时保存相对游戏窗口的位置，改变分辨率或重启后会按比例定位。 |
| 暂停或继续全部任务 | `Ctrl + Alt + F11`。暂停立即停止采样和自动输入，保留任务勾选；在编辑状态下点继续，锁定后才执行。 |
| 关闭或重新打开 | 解锁后关闭状态条；右键托盘图标可重新打开。快捷键被其他程序占用时，也可用托盘菜单解锁、暂停或继续。 |

状态条的显示偏好和位置保存在 `%LOCALAPPDATA%\ok-ap-lite\overlay.ini`。

设置保存在 `%LOCALAPPDATA%\ok-ap-lite\settings.ini`。点击日志和调试框默认关闭，启用日志后输出到同目录的 `star-link.log`。从早期轻量版迁移时可继续沿用当前设置。

## 从源码构建

在 Windows 的 PowerShell 中运行下列命令。构建需要 Python 3.12 和 Pillow 来生成模板，以及 MSVC 的 x64 C++ 桌面工具或 Zig。构建用的图标、模板、坐标和测试素材都在本仓库内。

```powershell
git clone https://github.com/AliceJump/ok-ap-lite.git
cd ok-ap-lite

py -3.12 -m venv .venv
.\.venv\Scripts\python.exe -m pip install -r requirements-build.txt
.\build.ps1 -Test
```

脚本优先查找 MSVC，也支持直接指定 Zig，例如 `.\build.ps1 -Zig zig -Test`。输出为 `build\ok-ap-tray.exe`。`-Test` 会运行状态条、菜单首帧与焦点、模板与拾取行匹配、前台按键、跳剧情和星结检测的原生测试。

## 来源与许可

本项目由 AliceJump 将 ok-ap 的常用任务移植为独立 Win32 程序。识别逻辑、模板和测试画面取自上游的固定快照，感谢上游贡献者。托盘菜单的交互参考了 codex-muti。[上游源码快照](https://github.com/longer-sausage/ok-ap/tree/bc316aa3710de67d1e42ead0236663b03903a45b) · [原任务与使用说明](https://github.com/longer-sausage/ok-ap/blob/bc316aa3710de67d1e42ead0236663b03903a45b/README.md) · [codex-muti](https://github.com/AliceJump/codex-muti)

代码沿用上游的 GNU Affero General Public License v3。项目中引用的游戏画面和标识归相应权利人所有。[许可证全文](LICENSE)
