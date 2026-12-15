// Injected module: loads the original mod logic inside explorer.exe without the
// Windhawk engine.

#include <windows.h>

#include <cstdio>
#include <string>

#include "hooking.h"

BOOL Wh_ModInit();
void Wh_ModUninit();
BOOL Wh_ModSettingsChanged(BOOL* bReload);
extern "C" bool WhCompat_SawWrapElement();

namespace {

constexpr wchar_t kSettingsEventName[] = L"Local\\TaskbarOutline.SettingsChanged";
constexpr wchar_t kShutdownEventName[] = L"Local\\TaskbarOutline.Shutdown";

HMODULE g_self = nullptr;
volatile LONG g_stop = 0;
volatile LONG g_initialized = 0;

void LogLine(const wchar_t* format, ...) {
    wchar_t message[1024] = {};
    va_list args;
    va_start(args, format);
    _vsnwprintf_s(message, ARRAYSIZE(message), _TRUNCATE, format, args);
    va_end(args);

    wchar_t path[MAX_PATH * 2] = {};
    DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", path, ARRAYSIZE(path));
    std::wstring file = length ? std::wstring(path, length) : std::wstring(L"C:");
    file += L"\\TaskbarOutline";
    CreateDirectoryW(file.c_str(), nullptr);
    file += L"\\taskbar-outline.log";
    HANDLE handle = CreateFileW(file.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return;
    SYSTEMTIME st = {};
    GetLocalTime(&st);
    wchar_t line[1600] = {};
    int written = swprintf_s(line, ARRAYSIZE(line), L"[%02u:%02u:%02u.%03u] [init] %s\r\n", st.wHour,
                             st.wMinute, st.wSecond, st.wMilliseconds, message);
    if (written > 0) {
        char utf8[6400] = {};
        int bytes = WideCharToMultiByte(CP_UTF8, 0, line, written, utf8, sizeof(utf8) - 1, nullptr,
                                       nullptr);
        if (bytes > 0) {
            DWORD wrote = 0;
            WriteFile(handle, utf8, (DWORD)bytes, &wrote, nullptr);
        }
    }
    CloseHandle(handle);
}

// Waits until the taskbar XAML module is present, so the mod takes its
// "module already loaded" path instead of hooking LoadLibraryExW.
bool WaitForTaskbarModule(DWORD timeoutMs) {
    ULONGLONG start = GetTickCount64();
    for (;;) {
        if (GetModuleHandleW(L"Taskbar.View.dll") || GetModuleHandleW(L"ExplorerExtensions.dll")) {
            return true;
        }
        if (GetTickCount64() - start > timeoutMs) return false;
        Sleep(200);
    }
}

// The mod is bootstrapped by its taskbar hooks, which only fire on real input.
// Nudge the pointer to the taskbar edge once or twice so styling applies right
// after login instead of waiting for the first mouse movement.
void NudgeTaskbarOnce() {
    POINT saved = {};
    if (!GetCursorPos(&saved)) return;
    int width = GetSystemMetrics(SM_CXSCREEN);
    int height = GetSystemMetrics(SM_CYSCREEN);
    if (width <= 0 || height <= 0) return;
    SetCursorPos(width / 2, height - 1);
    Sleep(120);
    mouse_event(MOUSEEVENTF_MOVE, 1, 0, 0, 0);
    Sleep(220);
    mouse_event(MOUSEEVENTF_MOVE, -1, 0, 0, 0);
    Sleep(120);
    SetCursorPos(saved.x, saved.y);
}

void Bootstrap() {
    // Registry opt-out: HKCU\Software\TaskbarOutline\Settings\AutoBootstrap = 0
    HKEY key = nullptr;
    DWORD enabled = 1;
    DWORD size = sizeof(enabled);
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\TaskbarOutline\\Settings", 0, KEY_READ,
                      &key) == ERROR_SUCCESS) {
        RegGetValueW(key, nullptr, L"AutoBootstrap", RRF_RT_REG_DWORD, nullptr, &enabled, &size);
        RegCloseKey(key);
    }
    if (!enabled) return;

    for (int attempt = 0; attempt < 6 && !g_stop; attempt++) {
        Sleep(1200);
        if (WhCompat_SawWrapElement()) {
            LogLine(L"bootstrap ok after %d nudge(s)", attempt);
            return;
        }
        LogLine(L"bootstrap nudge %d", attempt + 1);
        NudgeTaskbarOnce();
        if (WhCompat_SawWrapElement()) {
            LogLine(L"bootstrap ok after %d nudge(s)", attempt + 1);
            return;
        }
    }
    LogLine(L"bootstrap gave up");
}

DWORD WINAPI InitThread(LPVOID) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    LogLine(L"module attached, pid=%lu", GetCurrentProcessId());

    bool present = WaitForTaskbarModule(90000);
    LogLine(L"taskbar module present=%d", present ? 1 : 0);

    for (int attempt = 0; attempt < 6 && !g_stop; attempt++) {
        if (Wh_ModInit()) {
            InterlockedExchange(&g_initialized, 1);
            LogLine(L"mod init ok (attempt %d)", attempt + 1);
            break;
        }
        LogLine(L"mod init failed (attempt %d), retrying", attempt + 1);
        Sleep(2000);
    }

    Bootstrap();

    HANDLE settingsEvent = CreateEventW(nullptr, FALSE, FALSE, kSettingsEventName);
    HANDLE shutdownEvent = CreateEventW(nullptr, TRUE, FALSE, kShutdownEventName);

    for (;;) {
        if (g_stop) break;
        HANDLE handles[2] = {settingsEvent, shutdownEvent};
        DWORD wait = WaitForMultipleObjects(2, handles, FALSE, 5000);
        if (wait == WAIT_OBJECT_0) {
            LogLine(L"settings change signal");
            BOOL reload = FALSE;
            if (!Wh_ModSettingsChanged(&reload)) {
                LogLine(L"settings change failed");
            }
        } else if (wait == WAIT_OBJECT_0 + 1) {
            LogLine(L"shutdown signal");
            break;
        }
    }

    if (settingsEvent) CloseHandle(settingsEvent);
    if (shutdownEvent) CloseHandle(shutdownEvent);
    LogLine(L"init thread exiting");
    return 0;
}

}  // namespace

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = instance;
        DisableThreadLibraryCalls(instance);
        HANDLE thread = CreateThread(nullptr, 0, InitThread, nullptr, 0, nullptr);
        if (thread) CloseHandle(thread);
    }
    return TRUE;
}
