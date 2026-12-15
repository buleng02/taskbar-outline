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

$clang = 'C:\Program Files\Windhawk\Compiler\bin\clang++.exe'
$include = 'C:\Program Files\Windhawk\Compiler\include'
if (-not (Test-Path -LiteralPath $clang)) {
    $found = Get-Command clang++ -ErrorAction SilentlyContinue
    if (-not $found) { throw 'clang++ not found (install LLVM or Windhawk)' }
    $clang = $found.Source
}
if (-not (Test-Path -LiteralPath (Join-Path $include 'winrt'))) {
    throw "C++/WinRT headers not found under $include"
}

New-Item -ItemType Directory -Path $dist -Force | Out-Null

$sources = @(
    (Join-Path $src 'whcompat.cpp'),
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
