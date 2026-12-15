# TaskbarOutline —— 不依赖 Windhawk 的独立工具

> Windows 11 任务栏「文字描边 + 图标衬底」，独立进程实现，不需要 Windhawk、不需要管理员权限。
> 仓库：<https://github.com/buleng02/taskbar-outline>

## 下载

到 [Releases](https://github.com/buleng02/taskbar-outline/releases/latest) 下载 `TaskbarOutline-release.zip`，
解压后运行 `TaskbarOutline.exe` 即可（首次运行会把程序装到 `%LOCALAPPDATA%\TaskbarOutline` 并注册开机自启）。

把原来 Windhawk 里的 `taskbar-text-outline` 模组改成 **独立程序**：一个常驻托盘的小工具 + 一个注入到 `explorer.exe` 的模块。运行期间 **完全不需要 Windhawk**，不需要管理员权限，不需要 Windhawk 服务。

功能与原来一致：

- **文字描边**：任务栏按钮标签、时钟/日期、托盘文字（含电池字形）、搜索框文字都叠一圈描边副本。
- **图标衬底**：左侧/中间任务栏图标、右侧系统托盘图标可分别开关的圆角半透明衬底。
- 左侧衬底关闭时，图标背景与高亮 **完全交还 Windows 原生绘制**（悬停/运行/活动窗口高亮都正常）。

![任务栏效果](docs/taskbar-standalone.png)

![右侧托盘](docs/taskbar-right.png)

## 已安装位置

| 内容 | 路径 |
|---|---|
| 托盘程序 | `%LOCALAPPDATA%\TaskbarOutline\TaskbarOutline.exe` |
| 注入模块 | `%LOCALAPPDATA%\TaskbarOutline\TaskbarOutline.Mod.dll` |
| 符号文件 | `%LOCALAPPDATA%\TaskbarOutline\symbols\Taskbar.View.pdb` |
| 设置（注册表） | `HKCU\Software\TaskbarOutline\Settings` |
| 运行日志 | `%LOCALAPPDATA%\TaskbarOutline\host.log`、`taskbar-outline.log` |
| 开机自启 | `HKCU\Software\Microsoft\Windows\CurrentVersion\Run` → `TaskbarOutline` |

关闭 Windhawk 里那个原版模组：`HKLM\SOFTWARE\Windhawk\Engine\Mods\taskbar-text-outline` 的 `Disabled=1`（**已设置**，避免两边同时改写同一批 XAML 元素）。

## 原理（和 Windhawk 版的差别只在外围）

原来的模组逻辑（约 1200 行 C++/WinRT XAML 操作）**一行没改**，直接编进新 DLL。被替换掉的只有 Windhawk 运行时提供的那一层：

| Windhawk 提供 | 本工具的替代 |
|---|---|
| 注入 explorer + 服务 | `TaskbarOutline.exe`：定位任务栏窗口 → `CreateRemoteThread(LoadLibraryW)` 注入 |
| `Wh_GetIntSetting` 等设置 API | `src/whcompat.cpp` 读 `HKCU\Software\TaskbarOutline\Settings` |
| `HookSymbols`（PDB 符号服务） | `src/symbols.cpp`：`dbghelp` + 本地 PDB，按未修饰签名精确匹配 |
| `Wh_SetFunctionHook` | `src/hooking.cpp`：自写 x64 inline hook（5 字节短跳 + 近距离 trampoline） |
| Mod 生命周期 / 设置热重载 | 命名事件 `Local\TaskbarOutline.SettingsChanged` |

关键实现细节（都是踩出来的）：

1. `Taskbar.View.dll` 的符号地址常常是 **linker 跳转桩**（`E9 rel32` + `CC CC`）。短跳只覆盖 5 字节，不破坏后面的真实序言；trampoline 必须分配在函数附近，否则重定位后的相对位移超出 `int32`。
2. `ExperienceToggleButton::UpdateVisualStates` 的桩是 **共享分发桩**，钩上去会拿到错误的 `this` 而崩溃，因此对该符号只解析不挂钩（模组本身也不需要它）。
3. `OnPointerMoved` 在 PDB 里有多个同名重载，按“模板实参 + 方法名”精确匹配；不唯一就放弃（模组把它标成 optional）。
4. 符号文件名必须匹配 `Taskbar.View.dll` 的 CodeView GUID/Age，否则 dbghelp 会加载到错的 PDB。
5. 模组要靠任务栏的 hook 触发才会有 XAML 根节点；DLL 启动后会把鼠标轻推到任务栏边缘一次来自举（可用 `AutoBootstrap=0` 关闭）。

## 使用

- 双击 `TaskbarOutline.exe`（或重启后自动启动），托盘出现蓝色方块图标。
- 右键菜单：暂停/恢复注入、设置、立即注入、重启任务栏、打开日志、退出。
- 设置里的项目与 Windhawk 版一一对应，改完即时生效（不需要重启 explorer）。

默认状态：`LeftIconPlate=0`（左侧无衬底，Windows 原生），`IconPlate=1`（右侧托盘保留衬底）。

## 验证记录（本机 Windows 11 26300）

```
[init] mod init ok (attempt 1)
[init] bootstrap nudge 1
[init] bootstrap ok after 1 nudge(s)
hook: UpdateVisualStates
hook: UpdateButtonPadding
scan: sources=21 copies=0  borders=17 textOn=1 leftPlate=0 rightPlate=1
plates applied: left=0 right=4
scan: sources=21 copies=168 borders=17 textOn=1 leftPlate=0 rightPlate=1
```

设置热重载（等价于在设置窗口里勾选左侧衬底）：

```
Wh_ModSettingsChanged: leftPlate=1 ... -> plates applied: left=14 right=4
Wh_ModSettingsChanged: leftPlate=0 ... -> plates released: 14 -> plates applied: left=0 right=4
```

稳定性：连续悬停任务栏、开关开始菜单、开关窗口后 explorer PID 不变，无崩溃事件。

## 故障排查

| 现象 | 处理 |
|---|---|
| 任务栏没变化 | 看 `taskbar-outline.log` 是否有 `mod init ok`；再看 `%TEMP%\taskbar-outline-debug.log` 是否有 `hook:` / `scan:` |
| **托盘里找不到图标** | 图标默认可能被 Windows 收进 `^` 里。程序启动后会自动把图标设为"始终显示"（写 `HKCU\Control Panel\NotifyIconSettings` 的 `IsPromoted=1`）。若日志出现 `tray icon registration failed`，说明是系统托盘服务本身异常（连系统自带托盘程序也注册不上），注销或重启一次即可恢复 |
| 日志里有 `symbol not found` | 系统更新后 `Taskbar.View.dll` 变了：运行 `tools\refresh-symbols.ps1` 重新下载 PDB，然后重启任务栏 |
| explorer 反复重启 | 托盘程序会自动暂停注入并提示；点“恢复注入”前先看日志 |
| 想彻底停用 | 托盘菜单“退出”，并删除自启项；注销或重启一次 explorer 即可完全卸载注入 |

## 卸载

### 一键卸载（推荐）

双击安装目录里的 `Uninstall.exe`，或在托盘图标右键菜单选 **卸载...**：

1. 结束托盘程序、删除开机自启项
2. 重启一次资源管理器（注入的模块随之卸载，任务栏闪一下）
3. 删除程序文件与注册表设置，最后自删

支持静默模式：`Uninstall.exe --quiet`（不弹确认框）。

### 手工卸载

```powershell
# 1. 关掉托盘程序
Get-Process TaskbarOutline -ErrorAction SilentlyContinue | Stop-Process -Force
# 2. 删除自启
Remove-ItemProperty 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run' -Name TaskbarOutline -ErrorAction SilentlyContinue
# 3. 重启一次 explorer，注入的模块随之消失
Get-Process explorer | Stop-Process -Force; Start-Sleep 3; Start-Process explorer
# 4. 删除文件与设置
Remove-Item "$env:LOCALAPPDATA\TaskbarOutline" -Recurse -Force
Remove-Item 'HKCU:\Software\TaskbarOutline' -Recurse -Force
```

如果想回到 Windhawk 版：把 `Disabled` 改回 0 并重启 explorer。

## 从源码构建

```powershell
pwsh -File .\build.ps1
```

- DLL 用 Windhawk 自带的 clang（C++/WinRT 头文件也来自它）编译，**运行期不需要 Windhawk**。
- 托盘程序用 .NET Framework 4.8 的 `csc.exe` 编译，无需额外运行时。
- 产物三个：`dist\TaskbarOutline.exe`、`dist\TaskbarOutline.Mod.dll`、`dist\Uninstall.exe`。

## 发布到 GitHub（维护者用）

```powershell
pwsh -File .\publish.ps1 -Token <你的 PAT>
```

脚本会：创建/复用仓库 `buleng02/taskbar-outline` → 推送 `main` → 创建 `v1.2.0` Release 并上传
`TaskbarOutline-release.zip`（包含 exe、dll、卸载器、README、`refresh-symbols.ps1`）。
Token 只需一次：classic PAT 勾 `repo`，或 fine-grained PAT 给该仓库 `Contents` + `Administration` 写权限。

## 许可证

[MIT](LICENSE)

## 目录

```
src\
  whcompat.cpp        Windhawk API 兼容层（设置/日志/符号/hook 粘合）
  hooking.cpp x64 inline hook 引擎（指令长度解码、重定位、trampoline）
  symbols.cpp         dbghelp 符号解析（未修饰 C++ 签名 → 地址）
  dllmain.cpp         注入入口、等待 Taskbar.View.dll、自举、设置监听
  mod\taskbar_outline_mod.cpp   原 Windhawk 模组源码（未修改）
host\TaskbarOutline.cs          托盘程序 / 注入器 / 设置界面
tools\inject.ps1                手工注入（调试用）
tools\refresh-symbols.ps1       系统更新后重新获取 Taskbar.View.pdb
tools\admin-run.ps1             以管理员身份运行一个 Node 脚本（仅开发时用）
build.ps1                       构建脚本
```

## 已知限制

- 依赖 `Taskbar.View.pdb` 的私有符号：Windows 功能更新后可能需要重跑 `refresh-symbols.ps1`。符号缺失时会安全降级（不注入钩子、不改任务栏），不会破坏系统。
- 注入 explorer 属于典型的行为监控对象；本机 Defender 实时防护当前是关闭状态。若以后开启后拦截，需要在杀软里放行 `TaskbarOutline.Mod.dll` 或给 exe 签名。
- 关闭左/右衬底切换、文字开关等设置都走同一套逻辑；只有首次注入需要让鼠标碰一下任务栏（或依赖自举机制）。
