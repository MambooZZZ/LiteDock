# LiteDock

[![Platform](https://img.shields.io/badge/Platform-Windows%2011%20x64-0078D6?logo=windows11&logoColor=white)](https://github.com/MambooZZZ/LiteDock/releases)
[![Language](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus&logoColor=white)](https://github.com/MambooZZZ/LiteDock)
[![License](https://img.shields.io/badge/License-MIT-22C55E)](LICENSE)
[![Release](https://img.shields.io/github/v/release/MambooZZZ/LiteDock?label=Release)](https://github.com/MambooZZZ/LiteDock/releases)

一个面向 **Windows 11** 的超轻量原生桌面美化 Dock，使用 **C++20 + Win32 + Direct2D (WIC) + DWM Thumbnail API** 从零编写，静态链接运行库，单文件即开即用，零第三方重量级框架依赖。

---

## 为什么做 LiteDock？

传统桌面 Dock 软件常存在两个痛点：
1. 后台长期占用较高的内存与 CPU；
2. 隐藏 Windows 系统任务栏后，最小化到系统托盘的程序难以再次打开，往往不得不反复取消隐藏任务栏。

**LiteDock** 针对这两点进行了专门设计：

* **极致轻量、单文件免安装**：静态链接 C++ 运行库，单文件可执行程序仅约 **550 KB**，无需安装 VC++ 运行库；日常运行私有内存仅 **~13–18 MB**，静止状态纯事件驱动（**0% CPU**）。
* **隐藏任务栏的同时直出原生托盘内容**：点击 Dock 最右侧的 **`^` 按钮** 或按 **`Alt + T`**，无需呼出整条系统任务栏，直接在按钮正上方无闪烁弹出 Windows 11 原生圆角毛玻璃托盘浮窗（完整支持所有托盘图标的左键、双击、右键菜单），并具备副屏任务栏防弹出保护以及异常退出自动恢复任务栏兜底。

---

## 下载与快速开始

### 方式一：直接下载 Release（推荐）

1. 前往 [Releases 页面](https://github.com/MambooZZZ/LiteDock/releases) 下载最新版本的 **`LiteDock.exe`** 或 **`LiteDock-vX.Y.Z-win64.zip`**。
2. 将 `LiteDock.exe` 放到任意固定文件夹（如 `D:\Tools\LiteDock\`）后双击运行即可，首次运行会自动在同目录生成 `config.json`。
3. **系统要求**：Windows 11（22H2 / 23H2 / 24H2，64 位）。

> **关于 Windows SmartScreen 安全提示**
> 由于本项目为个人开源软件，可执行文件未购买商业代码签名证书，首次运行时 Windows Defender SmartScreen 可能会弹出“Windows 已保护你的电脑”提示。你可以核对 Release 页面附带的 `SHA256SUMS.txt`（也可查看 GitHub Actions 公开构建记录或自行从源码编译），确认无误后点击 **「更多信息」→「仍要运行」** 即可。

> **关于退出与恢复系统任务栏**
> 如果你开启了“隐藏 Windows 系统任务栏”，通过右键菜单点击 **「退出 LiteDock (恢复系统任务栏)」**，系统任务栏会立即自动恢复；即使遇到极端异常退出，程序也内置了退出钩子与崩溃兜底恢复逻辑。

---

## 核心特性

### 视觉与动效
* **极简透明外观**：默认无背景底板（可在右键菜单/设置中一键开启半透明底板），配合可调比例的 60% 渐变镜面倒影。
* **丝滑交互动效**：高跟手窄波浪悬停放大、启动/切窗点击弹跳动画、零抖动的新增与关闭程序原地进出动画。
* **自定义消息闪动提醒**：基于 `HSHELL_FLASH` 事件驱动捕获微信、QQ 等后台新消息提醒，内置 6 种配色预设，支持 Windows 原生调色板自定义颜色与 3 秒实时预览。

### 托盘直出与窗口追踪
* **无感弹出原生系统托盘**：隐藏主/副屏任务栏的同时，点击 `^` 或按 `Alt + T` 直接在按钮上方弹出 Win11 原生托盘溢出浮窗，自动清理残留提示气泡并防止副屏任务栏闪现。
* **零轮询事件驱动窗口追踪**：基于 `SetWinEventHook` 实时感知窗口变化；左侧固定应用自动合并运行状态指示光点，右侧未固定应用按打开顺序稳定排列、切换不乱跳。
* **UWP/MSIX 与多窗口 / Chrome 多账户精准识别**：自动穿透 `ApplicationFrameHost.exe` 并读取 `PKEY_AppUserModel_ID`，为“设置”等 Win11 系统应用（含最小化状态）正确提取高清图标；自动拆分微信 4.x / QQ 的图片预览等独立辅助窗口；检测到 Chrome 多账户时，固定栏图标点击直接呼出 Chrome 原生账户选择页，右侧运行中区域自动按不同账户拆分并显示各自的头像角标图标。
* **硬件实时窗口缩略图预览**：悬停运行中应用图标弹出基于 `DwmRegisterThumbnail` 的实时缩略图卡片，支持点击切窗与悬停 `×` 直接关闭窗口。

### 专注防误触与高效定制
* **全屏 / 游戏防误触**：自动识别独占全屏与无边框全屏游戏/视频，进入全屏后完全隐藏 Dock 并禁用底部触发区域，彻底避免游戏中鼠标移到屏幕底部误点切回桌面。
* **最大化自动隐藏与可选底部唤出**：最大化窗口时自动隐藏 Dock；默认关闭底部边缘悬停唤出以防误触，如需要可在右键菜单或设置中随时开启 **「隐藏时允许底部边缘唤出 Dock」**；支持 **`Win + D`** 显示桌面时保持 Dock 可见。
* **便捷管理图标**：支持右键右侧运行中程序一键 **「固定到 Dock」**（兼容 Win11 UWP/MSIX 应用）、右键菜单 **「添加应用到 Dock...」** 多选添加、直接拖入 `.exe`/`.lnk` 添加、右键直接移除、自定义更换/恢复图标（支持 `.png`/`.ico`/`.exe`），以及拖拽重排或右键左右微调顺序。
* **原生 Win11 深色偏好设置窗**：按需创建、关闭即释放内存，支持实时滑块调节图标大小/放大尺寸/间距/倒影/偏移、多显示器选择、消息闪动配色与一键开机自启。
* **Nexus 配置平滑迁移**：首次运行若检测到本地 Winstep Nexus 配置，支持自动导入原有固定应用列表。

---

## 快捷键与常用操作

| 操作 / 快捷键 | 功能说明 |
| :--- | :--- |
| **`Alt + T`** / 点击最右侧 **`^`** | 隐藏任务栏时直接打开 / 关闭 Win11 原生系统托盘内容浮窗 |
| **右键 Dock 任意位置** | 打开控制菜单（添加应用、偏好设置、开机自启、隐藏任务栏、全屏防误触、底部边缘唤出、闪动颜色、锁定图标位置、退出并恢复任务栏等） |
| **右键运行中应用图标** | 一键 **「固定到 Dock」**、切换窗口或以管理员身份运行 |
| **右键固定应用图标** | 更换/恢复自定义图标、左移/右移顺序、或直接 **「从 Dock 移除此图标」** |
| **拖入 `.exe` / `.lnk`** | 将程序或快捷方式直接拖到 Dock 上即可固定（自动去重） |
| **左键按住横向拖动** | 取消勾选「锁定图标位置」后，自由拖动左侧固定图标重排顺序 |
| **悬停运行中应用图标** | 弹出实时窗口缩略图预览卡片，点击切换或点右上角 `×` 关闭 |

---

## 配置文件说明

首次运行后会在 `LiteDock.exe` 同目录自动生成 `config.json`，常用字段说明如下（也可直接通过右键 → **偏好设置...** 图形化调整）：

| 字段 | 默认值 | 说明 |
| :--- | :---: | :--- |
| `iconSize` / `magnifiedSize` | `32` / `41` | 基础图标尺寸 / 悬停放大最大尺寸（DIP） |
| `iconSpacing` | `17` | 图标水平间距（DIP） |
| `reflectionRatio` / `showReflection` | `0.6` / `true` | 图标镜面倒影比例与开关 |
| `showBackground` | `false` | 是否显示半透明圆角背景底板 |
| `flashColor` | `"#38BDF8"` | 后台新消息闪动光晕颜色（`#RRGGBB`） |
| `xOffsetPercent` / `bottomEdgeOffset` | `0` / `0` | 水平居中偏移百分比 / 距离屏幕底部偏移（px） |
| `hideSystemTaskbar` | `false` | 是否隐藏 Windows 系统任务栏（右键菜单可一键切换） |
| `autoHideOnMaximized` | `true` | 存在最大化窗口时自动隐藏 Dock |
| `hideOnFullscreen` | `true` | 全屏 / 无边框全屏游戏时完全隐藏并屏蔽误触 |
| `edgeSummonWhenHidden` | `false` | 隐藏状态下是否允许鼠标移到屏幕底边唤出 Dock |
| `keepVisibleOnShowDesktop` | `true` | 按 `Win + D` 显示桌面时保持 Dock 可见 |
| `showWindowPreview` | `true` | 悬停运行中应用时显示 DWM 实时窗口缩略图 |
| `monitorIndex` | `-1` | 显示所在屏幕（`-1` 为自动跟随主显示器，`0/1/...` 指定屏幕） |

---

## 从源码编译

### 环境要求
* **操作系统**：Windows 11（x64）
* **工具链**：Visual Studio 2022（MSVC C++20）+ Windows 10/11 SDK + CMake 3.20+

### 编译命令

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release --parallel
```

编译产物位于 `build\Release\LiteDock.exe`（已配置 `/MT` 静态链接运行库，可直接复制到任意 Win11 电脑运行）。

---

## 目录结构

```text
LiteDock/
├── .github/workflows/  # GitHub Actions 自动编译与发布 Release 工作流
├── CMakeLists.txt      # CMake 构建脚本（C++20 / 静态运行时 / LTCG）
├── LICENSE             # MIT 开源协议
├── assets/             # 应用图标 (LiteDock.ico)、版本资源与 Per-Monitor V2 DPI 清单
├── docs/               # 架构说明文档
└── src/
    ├── main.cpp        # 入口、单实例锁、DPI 感知、崩溃日志与恢复任务栏兜底
    ├── app/            # 总控编排 (DockController) 与 JSON / Nexus 配置管理
    ├── core/           # 数据模型、高清图标缓存、启动器、窗口/全屏追踪、边缘触发
    ├── system/         # 任务栏/原生托盘浮窗控制、全局热键、多显示器管理
    ├── ui/             # Direct2D 渲染、动效引擎、右键菜单、DWM 预览弹窗、深色设置窗
    └── utils/          # Win32 工具函数、自启注册表、零依赖 JSON 解析、日志
```

---

## 开源协议

本项目基于 [MIT License](LICENSE) 开源。
