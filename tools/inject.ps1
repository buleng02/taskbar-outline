param(
    [Parameter(Mandatory = $true)][string]$DllPath,
    [int]$ProcessId = 0,
    [int]$TimeoutMs = 8000
)

$ErrorActionPreference = 'Stop'

if (-not (Test-Path -LiteralPath $DllPath)) {
    throw "DLL not found: $DllPath"
}

Add-Type @'
using System;
using System.Runtime.InteropServices;
using System.Text;

public static class RemoteInject {
    const uint PROCESS_ACCESS = 0x0002 | 0x0008 | 0x0010 | 0x0020 | 0x0400;
    const uint MEM_COMMIT_RESERVE = 0x3000;
    const uint PAGE_READWRITE = 0x04;
    const uint MEM_RELEASE = 0x8000;

    [DllImport("kernel32.dll", SetLastError = true)]
    static extern IntPtr OpenProcess(uint access, bool inherit, int pid);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern IntPtr VirtualAllocEx(IntPtr process, IntPtr address, UIntPtr size, uint type, uint protect);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool VirtualFreeEx(IntPtr process, IntPtr address, UIntPtr size, uint type);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool WriteProcessMemory(IntPtr process, IntPtr address, byte[] buffer, UIntPtr size, out UIntPtr written);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern IntPtr CreateRemoteThread(IntPtr process, IntPtr attributes, UIntPtr stackSize,
        IntPtr startAddress, IntPtr parameter, uint flags, out uint threadId);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern uint WaitForSingleObject(IntPtr handle, uint milliseconds);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool CloseHandle(IntPtr handle);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
    static extern IntPtr GetModuleHandle(string name);
    [DllImport("kernel32.dll", CharSet = CharSet.Ansi)]
    static extern IntPtr GetProcAddress(IntPtr module, string name);

    public static string Inject(int pid, string dllPath, int timeoutMs) {
        IntPtr process = OpenProcess(PROCESS_ACCESS, false, pid);
        if (process == IntPtr.Zero) return "OpenProcess failed: " + Marshal.GetLastWin32Error();

        byte[] pathBytes = Encoding.Unicode.GetBytes(dllPath + "\0");
        IntPtr remote = VirtualAllocEx(process, IntPtr.Zero, (UIntPtr)pathBytes.Length,
            MEM_COMMIT_RESERVE, PAGE_READWRITE);
        if (remote == IntPtr.Zero) {
            CloseHandle(process);
            return "VirtualAllocEx failed: " + Marshal.GetLastWin32Error();
        }

        UIntPtr written;
        if (!WriteProcessMemory(process, remote, pathBytes, (UIntPtr)pathBytes.Length, out written)) {
            int error = Marshal.GetLastWin32Error();
            VirtualFreeEx(process, remote, UIntPtr.Zero, MEM_RELEASE);
            CloseHandle(process);
            return "WriteProcessMemory failed: " + error;
        }

        IntPtr loadLibrary = GetProcAddress(GetModuleHandle("kernel32.dll"), "LoadLibraryW");
        uint threadId;
        IntPtr thread = CreateRemoteThread(process, IntPtr.Zero, UIntPtr.Zero, loadLibrary, remote, 0, out threadId);
        if (thread == IntPtr.Zero) {
            int error = Marshal.GetLastWin32Error();
            VirtualFreeEx(process, remote, UIntPtr.Zero, MEM_RELEASE);
            CloseHandle(process);
            return "CreateRemoteThread failed: " + error;
        }

        uint wait = WaitForSingleObject(thread, (uint)timeoutMs);
        CloseHandle(thread);
        VirtualFreeEx(process, remote, UIntPtr.Zero, MEM_RELEASE);
        CloseHandle(process);

        if (wait == 0x102) {
            return "Injected, but LoadLibraryW is still running (module may be blocked)";
        }
        return "ok";
    }
}
'@

if ($ProcessId -eq 0) {
    $ProcessId = (Get-Process explorer).Id
}

$result = [RemoteInject]::Inject($ProcessId, (Resolve-Path -LiteralPath $DllPath).Path, $TimeoutMs)
Write-Output "inject pid=$ProcessId -> $result"
