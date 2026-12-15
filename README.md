# TaskbarOutline

Windows 11 任务栏增强小工具：给任务栏文字加一圈描边，给图标加圆角衬底，让它在透明 / 半透明任务栏和复杂壁纸上依然清晰可读。

[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
![Platform](https://img.shields.io/badge/platform-Windows%2011-0078D4)
[![Release](https://img.shields.io/github/v/release/buleng02/taskbar-outline)](https://github.com/buleng02/taskbar-outline/releases/latest)

![开启前后对比](docs/taskbar-compare.png)

<sub>深色壁纸 + 半透明任务栏（TranslucentTB）。上图：原生效果，图标和文字直接压在壁纸上，遇到亮部就糊成一片；下图：开启后，托盘图标有独立衬底，时钟/日期文字带描边，任何背景上都清楚。</sub>

![托盘区域放大对比](docs/tray-zoom.png)

## 功能特性

- **文字描边**：给任务栏按钮标签、时钟与日期、托盘文字（含电池/网络等字形图标）、搜索框文字叠加描边副本，冷色/亮色壁纸下也能读清楚。
- **图标衬底**：左侧应用图标与右侧系统托盘可分别开关的圆角半透明底板，壁纸再花也不影响识别。
- **原生优先**：左侧衬底关闭时，图标背景、悬停与运行指示完全交给 Windows 自己绘制，不改变系统原有手感。
- **透明任务栏友好**：与 TranslucentTB 这类把任务栏变透明/模糊的工具叠加使用，是本工具的主要使用场景。
- **改完即生效**：设置项热更新，不需要重启资源管理器或重新登录。
- **托盘常驻**：托盘图标 + 右键菜单（设置 / 立即注入 / 重启任务栏 / 卸载 / 退出），默认开机自启，可在设置里关掉。
- **不需要管理员权限**，也不需要安装任何运行时或服务。

## 系统要求

| 项目 | 要求 |
|---|---|
| 系统 | Windows 11 22H2 及以上（开发与验证环境：Windows 11 Build 26300） |
| 运行时 | .NET Framework 4.8（系统自带） |
| 权限 | 普通用户权限即可 |

## 安装

1. 到 [Releases](https://github.com/buleng02/taskbar-outline/releases/latest) 下载 `TaskbarOutline-release.zip`。
2. 解压到任意目录（建议保留在固定位置，卸载与自启都依赖这个路径）。
3. 双击 `TaskbarOutline.exe`。

首次运行会把程序复制到 `%LOCALAPPDATA%\TaskbarOutline\`，注册开机自启，并把模块注入任务栏进程，任务栏立即变样。托盘出现图标（蓝底白框的小方块），右键可进设置。

## 使用

右键托盘图标：

| 菜单项 | 作用 |
|---|---|
| 设置... | 打开设置窗口，改完即时生效 |
| 立即注入到任务栏 | 手动重新注入（正常情况下不需要） |
| 重启任务栏 | 重启资源管理器并重新注入 |
| 打开日志 | 用记事本打开运行日志 |
| 卸载... | 启动卸载程序 |
| 暂停注入 / 退出 | 临时或永久停止工作 |

### 设置项

| 设置 | 默认 | 说明 |
|---|---|---|
| 文字描边 | 开 | 描边总开关 |
| 描边粗细 / 透明度 | 1 px / 100% | 描边副本的宽度与不透明度 |
| 描边颜色 | 自动 | 自动按文字颜色取反，也可手动指定 |
| 文字范围 | 全部 | 按钮标签、时钟、托盘文字、搜索框文字可分别开关 |
| 左侧图标衬底 | 关 | 应用图标区的底板；关闭时使用 Windows 原生绘制 |
| 托盘图标衬底 | 开 | 系统托盘区（时钟、网络、音量、输入法…）的底板 |
| 衬底透明度 / 圆角 | 45% / 6 px | 底板外观 |
| 衬底颜色 | 自动 | 跟随系统亮暗主题 |
| 开机自启 | 开 | 写 `HKCU\...\Run` |

设置保存在 `HKCU\Software\TaskbarOutline\Settings`，日志在 `%LOCALAPPDATA%\TaskbarOutline\`。

## 工作原理

实现上分两部分：一个常驻托盘的宿主程序，一个注入到 `explorer.exe` 的模块。

1. **注入**：宿主程序通过任务栏窗口 `Shell_TrayWnd` 拿到资源管理器 PID，用 `CreateRemoteThread(LoadLibraryW)` 把自己的模块加载进去，同级权限，不需要提权。
2. **符号定位**：模块用 `dbghelp` 读取 `symbols\Taskbar.View.pdb`，按未修饰的 C++ 签名解析任务栏内部的几个私有函数地址（PDB 文件名与 `Taskbar.View.dll` 的 CodeView GUID/Age 必须匹配）。
3. **挂钩**：自写的 x64 inline hook 引擎在这些函数入口打 5 字节跳转，入口是 linker 跳转桩时只覆盖桩本身，trampoline 分配在目标函数附近以保证相对位移不越界。
4. **改造视觉树**：钩子被任务栏的真实交互触发后，模块取得任务栏的 XAML 根节点，遍历可视树，为每个 `TextBlock` 生成一层描边副本，为图标容器套一个圆角 `Border`；随后挂到合成渲染回调上，在任务栏重建 UI 时自动重做一遍。
5. **设置热更新**：宿主写注册表并触发命名事件 `Local\TaskbarOutline.SettingsChanged`，模块收到后重新读取设置并刷新，不需要重启。

## 符号文件

`symbols\Taskbar.View.pdb` 是从微软公共符号服务器下载的，用于定位任务栏内部函数。Windows 功能更新会改变 `Taskbar.View.dll`，届时符号失配，工具会安全降级（不改任务栏、不崩溃，只在日志里提示 `symbol not found`）。

重新获取：

```powershell
pwsh -File .\tools\refresh-symbols.ps1
```

脚本会读 `Taskbar.View.dll` 的 CodeView 记录（GUID + Age），拼出符号服务器路径并下载对应 PDB 到安装目录的 `symbols\`，然后重启一次资源管理器即可。

## 常见问题

| 现象 | 处理 |
|---|---|
| 任务栏没有变化 | 看 `%LOCALAPPDATA%\TaskbarOutline\taskbar-outline.log` 是否有 `mod init ok`；再看 `%TEMP%\taskbar-outline-debug.log` 是否有 `hook:` / `scan:` 记录 |
| 系统更新后失效 | 日志里出现 `symbol not found` 时，运行 `tools\refresh-symbols.ps1` 更新符号，再重启任务栏 |
| 托盘里找不到图标 | Windows 会把新图标收进 `^`，程序启动后会自动把它设为“始终显示”。若日志出现 `tray icon registration failed`，说明系统托盘服务本身异常，注销或重启一次即可恢复 |
| 资源管理器反复重启 | 程序会感知到并在连续三次后自动暂停注入，托盘提示后可从菜单恢复 |
| 和 TranslucentTB / 圆角工具冲突 | 二者可以同时使用，它们是各自处理不同的元素；若出现异常，先关掉其它任务栏美化工具再试 |
| 杀毒软件报警 | 注入与挂钩属于会被行为监控关注的操作，可把 `TaskbarOutline.Mod.dll` 加入信任 |

## 卸载

推荐用一键卸载程序：双击安装目录里的 `Uninstall.exe`，或在托盘菜单选 **卸载...**。它会结束宿主进程、删除自启项、重启一次资源管理器（让注入的模块卸载）、删除程序文件与注册表设置，最后自删。

静默卸载（不弹确认框）：`Uninstall.exe --quiet`

手工卸载：

```powershell
Get-Process TaskbarOutline -ErrorAction SilentlyContinue | Stop-Process -Force
Remove-ItemProperty 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run' -Name TaskbarOutline -ErrorAction SilentlyContinue
Get-Process explorer | Stop-Process -Force; Start-Sleep 3; Start-Process explorer
Remove-Item "$env:LOCALAPPDATA\TaskbarOutline" -Recurse -Force
Remove-Item 'HKCU:\Software\TaskbarOutline' -Recurse -Force
```

## 从源码构建

```powershell
pwsh -File .\build.ps1
```

依赖：

- `clang++`（LLVM 或 Visual Studio 的 C++ 工具链），C++23
- C++/WinRT 头文件，以及本仓库兼容层用的 `windhawk_api.h` / `windhawk_utils.h` 头文件声明；
  把 `CPPWINRT_INCLUDE` 指向同时包含 `winrt\` 与这两个头文件的目录即可（NuGet 包 `Microsoft.Windows.CppWinRT` 提供 `winrt\`）
- .NET Framework 4.8 的 `csc.exe`（系统自带）

产物：`dist\TaskbarOutline.exe`、`dist\TaskbarOutline.Mod.dll`、`dist\Uninstall.exe`。

## 目录结构

```
src\
  platform.cpp                    设置读取、日志、符号与挂钩的粘合层
  hooking.cpp / hooking.h         x64 inline hook 引擎（指令解码、重定位、trampoline）
  symbols.cpp / symbols.h         dbghelp 符号解析（未修饰签名 → 地址）
  dllmain.cpp                     注入入口：等待任务栏模块、初始化、自举、设置监听
  mod\taskbar_outline_mod.cpp     视觉树改造逻辑（描边副本、衬底、渲染回调）
host\
  TaskbarOutline.cs               托盘宿主：注入、守护、设置界面、自启
  Uninstall.cs                    一键卸载程序
tools\
  refresh-symbols.ps1             重新下载 Taskbar.View.pdb
  inject.ps1                      手动注入（调试用）
build.ps1                         构建脚本
publish.ps1                       发布脚本（建仓库 / 推送 / 发 Release）
```

## 已知限制

- 依赖任务栏私有符号：Windows 功能更新后可能需要重新下载 PDB。
- 仅支持 Windows 11：内部实现依赖 `Taskbar.View.dll` 的 XAML 结构，Windows 10 不适用。
- 注入与挂钩属于会被安全软件关注的行为，遇到拦截时把模块加入信任即可。
- 首次注入依赖任务栏自身的交互回调触发一次初始化，程序会把鼠标轻推到任务栏边缘来自举，通常一瞬间完成。

## 许可证

[MIT](LICENSE)
