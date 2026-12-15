param(
    [string]$Configuration = 'Release'
)

# Builds both artifacts of TaskbarOutline:
#   dist\TaskbarOutline.Mod.dll  - injected into explorer.exe
#   dist\TaskbarOutline.exe      - tray host / injector / settings UI
#
# The DLL is compiled against the C++/WinRT headers shipped with Windhawk's
# clang toolchain (the mod code uses C++/WinRT projections). Any clang 17+ with
# matching WinRT headers works; the runtime has no Windhawk dependency.

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$src = Join-Path $root 'src'
$dist = Join-Path $root 'dist'

# 工具链：clang++（LLVM / Visual Studio 自带）+ C++/WinRT 头文件
$clangCandidates = @()
$found = Get-Command clang++ -ErrorAction SilentlyContinue
if ($found) { $clangCandidates += $found.Source }
if ($env:CLANGXX) { $clangCandidates += $env:CLANGXX }
$clangCandidates += @(
    'C:\Program Files\LLVM\bin\clang++.exe',
    'C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Tools\Llvm\x64\bin\clang++.exe',
    'C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Tools\Llvm\x64\bin\clang++.exe',
    'C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Tools\Llvm\x64\bin\clang++.exe',
    # 某些工具会自带一份私有 clang 工具链，存在就直接用
    'C:\Program Files\Windhawk\Compiler\bin\clang++.exe'
)
$clang = $clangCandidates | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
if (-not $clang) { throw 'clang++ not found: install LLVM or the Visual Studio C++ workload' }

# C++/WinRT 头文件：环境变量 CPPWINRT_INCLUDE、NuGet 包目录、或 Windows SDK
$includeCandidates = @()
if ($env:CPPWINRT_INCLUDE) { $includeCandidates += $env:CPPWINRT_INCLUDE }
$includeCandidates += @(Get-ChildItem -Path "$env:USERPROFILE\.nuget\packages\microsoft.windows.cppwinrt" -Directory -ErrorAction SilentlyContinue |
    Sort-Object Name -Descending | ForEach-Object { Join-Path $_.FullName 'include' })
$includeCandidates += @('C:\Program Files (x86)\Windows Kits\10\Include\10.0.26100.0\cppwinrt')
$includeCandidates += @('C:\Program Files\Windhawk\Compiler\include')
$include = $includeCandidates | Where-Object { $_ -and (Test-Path -LiteralPath (Join-Path $_ 'winrt')) } | Select-Object -First 1
if (-not $include) {
    throw 'C++/WinRT headers not found: install the "C++/WinRT" NuGet package and set CPPWINRT_INCLUDE'
}
Write-Output "clang: $clang"
Write-Output "cppwinrt: $include"

New-Item -ItemType Directory -Path $dist -Force | Out-Null

$sources = @(
    (Join-Path $src 'platform.cpp'),
    (Join-Path $src 'hooking.cpp'),
    (Join-Path $src 'symbols.cpp'),
    (Join-Path $src 'dllmain.cpp'),
    (Join-Path $src 'mod\taskbar_outline_mod.cpp')
)

$common = @(
    '-std=c++23', '-O2'
)
if ($Configuration -eq 'Release') { $common += '-static' }

$dllArgs = $common + @(
    '-shared',
    '-DUNICODE', '-D_UNICODE',
    '-DWINVER=0x0A00', '-D_WIN32_WINNT=0x0A00', '-D_WIN32_IE=0x0A00',
    '-DNTDDI_VERSION=0x0A000008', '-D__USE_MINGW_ANSI_STDIO=0',
    '-DWH_MOD', '-DWH_MOD_ID=L"taskbar-text-outline"', '-DWH_MOD_VERSION=L"1.2.1"',
    '-target', 'x86_64-w64-mingw32',
    "-I$include", "-I$src",
    '-Wl,--export-all-symbols',
    '-Wno-unused-parameter', '-Wno-unused-variable',
    '-o', (Join-Path $dist 'TaskbarOutline.Mod.dll')
) + $sources + @(
    '-lole32', '-loleaut32', '-lruntimeobject', '-lshcore', '-lwindowsapp',
    '-luser32', '-ladvapi32'
)

Write-Output 'compiling TaskbarOutline.Mod.dll'
& $clang @dllArgs
if ($LASTEXITCODE -ne 0) { throw "mod compile failed: $LASTEXITCODE" }

$csc = 'C:\Windows\Microsoft.NET\Framework64\v4.0.30319\csc.exe'
if (-not (Test-Path -LiteralPath $csc)) { throw 'csc.exe (.NET Framework) not found' }
Write-Output 'compiling TaskbarOutline.exe'
& $csc /nologo /target:winexe /optimize+ /platform:x64 `
    ("/out:" + (Join-Path $dist 'TaskbarOutline.exe')) `
    /reference:System.dll /reference:System.Drawing.dll `
    /reference:System.Windows.Forms.dll /reference:System.Core.dll `
    (Join-Path $root 'host\TaskbarOutline.cs')
if ($LASTEXITCODE -ne 0) { throw "host compile failed: $LASTEXITCODE" }

Write-Output 'compiling Uninstall.exe'
& $csc /nologo /target:winexe /optimize+ /platform:x64 `
    ("/out:" + (Join-Path $dist 'Uninstall.exe')) `
    /reference:System.dll /reference:System.Windows.Forms.dll `
    (Join-Path $root 'host\Uninstall.cs')
if ($LASTEXITCODE -ne 0) { throw "uninstaller compile failed: $LASTEXITCODE" }

Get-ChildItem $dist -File | Select-Object Name, Length | Format-Table -AutoSize
