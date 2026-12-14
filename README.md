# TrafficMonitor 任务栏「液体胶囊」改造版

基于 [zhongyang219/TrafficMonitor](https://github.com/zhongyang219/TrafficMonitor)（1.86，HEAD `930f175`）的本地改造版：
把任务栏那块又窄又小的网速条，换成 **58×48px 的双列胶囊面板**——左边温度（带占用液面），右边网速（带方向三角）。

![效果](docs/img/final-live.png)

## 效果一览

| 位置 | 显示内容 | 视觉 |
|---|---|---|
| 左列上行 | CPU 温度（如 `41°`） | 胶囊底色 = CPU 占用率液面（从底往上升，越高越深），≥95% 加红边 |
| 左列下行 | 显卡温度（如 `33°`） | 胶囊底色 = 内存占用率液面（紫色） |
| 右列上行 | 上传速度（如 `11K`） | 背景为同色 `▲`，底边在下表示「上行」 |
| 右列下行 | 下载速度（如 `43K`） | 背景为同色 `▼`，底边在上表示「下行」 |

两列胶囊同高（18px）、同字号（Segoe UI Semibold 9pt）、上下行严格对齐；窗口总宽固定 58px，右边缘贴任务栏通知区左边界。

## 改了哪些（相对上游原版）

1. **任务栏窗口高度 32 → 48px**
   `TrafficMonitor/TaskBarDlg.h`：`#define TASKBAR_WND_HEIGHT DPI(32)` → `DPI(48)`，让任务栏窗口能占满 Win11 的 48px 任务栏高度。

2. **定位去掉「右压托盘 2px」的偏移**
   `TrafficMonitor/Win11TaskbarDlg.cpp`：`notify_x_pos - m_rect.Width() + 2` → `notify_x_pos - m_rect.Width()`（两处）。原版故意往右压 2px 贴住托盘图标，窗口一宽就会盖住托盘；改为严格对齐通知区左边界。

3. **修一个上游的崩溃 bug**
   `TrafficMonitor/WindowsWebExperienceDetector.cpp`：`IsDetected()` 是 `noexcept`，Win11 未安装「小组件」（MicrosoftWindows.Client.WebExperience）时 `PackageManager::FindPackagesForUser` 会抛 WinRT 异常，异常穿出 noexcept 直接终止进程（`0xc0000409`）。现象是打开「显示任务栏窗口」程序立刻退出。补丁把调用包进 `try/catch(...) { return false; }`。

4. **新增自绘插件 `TmGauge`**（本项目的主要工作）
   `src/TmGauge/TmGauge.cpp`：纯 Win32 + GDI/GDI+ 实现 `ITMPlugin`，接管任务栏窗口的绘制（`IsCustomDraw()` 返回 true，`GetItemWidth()` 返回 58）。
   - 胶囊、液面、圆角、三角全部 GDI+ 绘制；**文字全部走 GDI**（`CreateFontIndirectW` + `GetTextExtentPoint32W` + `ExtTextOutW`）——GDI+ 的 `DrawString` 有约 3px 的 phantom 内缩，会把 `0.1M` 的 `M`、`100°` 的 `°` 裁掉。
   - 数值格式化：单位自动切换、最多两位有效数字、满 100 进位（`0.1K / 10K / 9.9M / 0.2G`），保证任何速度都单行显示。
   - 字号自适应：胶囊内放不下时逐像素降档（下限 8px），所以 `100°` 这种三位数也不会溢出。

## 安装（换到任何 Windows 11 机器）

前置：Windows 11（任务栏高 48px），已安装 .NET Framework 4.8 与 VC++ 运行库。

```powershell
# 1. 把 bin\ 整个目录拷到目标位置，例如：
#    C:\Program Files DIY\TrafficMonitor
# 2. 用管理员身份运行一次（首次会初始化配置）
#    TrafficMonitor.exe
```

`bin\` 里已经包含：`TrafficMonitor.exe`（改造版宿主）、`plugins\TmGauge.dll`、`LibreHardwareMonitorLib.dll`、`OpenHardwareMonitorApi.dll`、`config.ini`（已按本方案配置好）。

`tools\install.ps1` 可自动完成拷贝与旧文件备份：

```powershell
powershell -ExecutionPolicy Bypass -File tools\install.ps1 -Target "D:\Apps\TrafficMonitor"
```

启动后如果任务栏没出现面板：右键任务栏空白处 → 任务栏设置 → 打开「显示任务栏窗口」；或右键托盘图标 → 选项 → 任务栏窗口 → 勾选「显示任务栏窗口」。

## 关键配置（`config.ini`）

```ini
[task_bar]
tbar_display_item = 0          ; 关闭所有内置显示项，全部交给插件
plugin_display_item = TmGauge  ; 启用自绘插件
[general]
hardware_monitor_item = 15     ; 开启 CPU/GPU 温度采集
```

温度需要管理员权限读取传感器；若显示 `--`，用管理员身份重启程序。

## 调试开关（环境变量）

| 变量 | 作用 |
|---|---|
| `TM_GAUGE_DEMO=1` | 网速强制显示 `0.1M` / `9.9M`，用于验证单位不被裁 |
| `TM_GAUGE_DEMO_TEMP=100` | 温度强制显示 100°，用于验证三位数不溢出 |
| `TM_GAUGE_DEBUG=1` | 每 2 秒把绘制几何写进 `%TEMP%\tmgauge.log` |

## 自己构建

```bat
:: 1. 克隆上游
git clone https://github.com/zhongyang219/TrafficMonitor.git
:: 2. 用 src/patched/ 下的三个文件覆盖对应文件（或应用 trafficmonitor-changes.patch）
:: 3. 编宿主（VS2022 BuildTools，x64 Release）
msbuild TrafficMonitor\TrafficMonitor.vcxproj /p:Configuration=Release /p:Platform=x64
:: 4. 编插件
cd src\TmGauge && build_tmgauge.bat
```

## 已知限制

- 只测过 Windows 11（任务栏 48px、居中图标、100% DPI）。DPI 缩放下插件按 `窗口高/48` 自适应，但未逐档验证。
- 网速/CPU/内存数据来自宿主每秒一次的推送；CPU 满载时刷新会跟着变慢（显示滞后），不会卡死或崩溃——绘制是固定次数的 GDI 调用，无循环、无阻塞 I/O。
- 温度依赖 LibreHardwareMonitor，个别主板/笔记本可能读不到。


## 便携模式（重要）

in\global_cfg.ini 里的 portable_mode = true 决定配置读写位置：

```
[config]
portable_mode = true
```

有这个文件 → 读写程序目录下的 config.ini（真正的绿色版，拷到哪都能用）。
没有它 → 回退到 %APPDATA%\TrafficMonitor\config.ini，会显示成内置的 `↑: 0.0 K/s` 样式（插件不生效）。
**所以打包时千万别漏掉 global_cfg.ini。**
## 许可

上游采用 **"Anti 996" License Version 1.0 (Draft)**，本改造版沿用同一许可，见 [LICENSE](LICENSE)。
原版版权：Copyright (c) 2019 zhongyang219。

