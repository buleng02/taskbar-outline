// Implementation of the Windhawk mod API (InternalWh_*) so the original mod
// source compiles and runs without the Windhawk engine.

#include <windows.h>
#include <windhawk_api.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <atomic>
#include <string>

#include "hooking.h"
#include "symbols.h"

namespace {

constexpr wchar_t kSettingsKey[] = L"Software\\TaskbarOutline\\Settings";
constexpr wchar_t kRootKey[] = L"Software\\TaskbarOutline";

// Anchor used to resolve this DLL's own path (function pointers can't be cast
// to LPCWSTR portably).
int g_moduleAnchor = 0;

// Set once the mod has wrapped a taskbar element, i.e. bootstrap succeeded.
std::atomic<bool> g_sawWrapElement{false};

std::wstring AppDataDirectory() {
    wchar_t buffer[MAX_PATH * 2] = {};
    DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", buffer, ARRAYSIZE(buffer));
    std::wstring directory = length ? std::wstring(buffer, length)
                                    : std::wstring(L"C:\\");
    directory += L"\\TaskbarOutline";
    CreateDirectoryW(directory.c_str(), nullptr);
    return directory;
}

std::wstring LogFilePath() {
    static std::wstring path = AppDataDirectory() + L"\\taskbar-outline.log";
    return path;
}

// Keeps the log bounded so it can never grow without limit inside explorer.
void RotateLogIfNeeded() {
    static std::wstring path = LogFilePath();
    static bool checked = false;
    if (checked) return;
    checked = true;
    WIN32_FILE_ATTRIBUTE_DATA data = {};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) {
        ULARGE_INTEGER size = {};
        size.LowPart = data.nFileSizeLow;
        size.HighPart = data.nFileSizeHigh;
        if (size.QuadPart > 4 * 1024 * 1024) DeleteFileW(path.c_str());
    }
}

void AppendLog(const wchar_t* text) {
    RotateLogIfNeeded();
    std::wstring path = LogFilePath();
    HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    SYSTEMTIME st = {};
    GetLocalTime(&st);
    wchar_t line[2048] = {};
    int written = swprintf_s(line, ARRAYSIZE(line), L"[%02u:%02u:%02u.%03u] %s\r\n", st.wHour,
                             st.wMinute, st.wSecond, st.wMilliseconds, text);
    if (written > 0) {
        char utf8[8192] = {};
        int bytes = WideCharToMultiByte(CP_UTF8, 0, line, written, utf8, sizeof(utf8) - 1, nullptr,
                                       nullptr);
        if (bytes > 0) {
            DWORD wrote = 0;
            WriteFile(file, utf8, (DWORD)bytes, &wrote, nullptr);
        }
    }
    CloseHandle(file);
}

// Defaults must match the values baked into the mod's Settings struct.
struct IntDefault {
    PCWSTR name;
    int value;
};

const IntDefault kIntDefaults[] = {
    {L"TextOutline", 1},     {L"OutlineThickness", 1}, {L"OutlineOpacity", 100},
    {L"AutoColor", 1},       {L"LeftIconPlate", 0},    {L"IconPlate", 1},
    {L"PlateOpacity", 45},   {L"PlateRadius", 6},      {L"OutlineLabels", 1},
    {L"OutlineClock", 1},    {L"OutlineTray", 1},      {L"OutlineSearch", 1},
    {L"DebugLog", 0},
};

int DefaultFor(PCWSTR name) {
    for (const auto& entry : kIntDefaults) {
        if (wcscmp(entry.name, name) == 0) return entry.value;
    }
    return 0;
}

int ReadIntSetting(PCWSTR name) {
    DWORD value = 0;
    DWORD size = sizeof(value);
    LONG result = RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, name, RRF_RT_REG_DWORD, nullptr,
                               &value, &size);
    if (result != ERROR_SUCCESS) return DefaultFor(name);
    return (int)value;
}

bool ReadRootFlag(PCWSTR valueName) {
    DWORD value = 0;
    DWORD size = sizeof(value);
    LONG result = RegGetValueW(HKEY_CURRENT_USER, kRootKey, valueName, RRF_RT_REG_DWORD, nullptr,
                               &value, &size);
    if (result != ERROR_SUCCESS) return false;
    return value != 0;
}

bool DryRunEnabled() {
    static int cached = -1;
    if (cached < 0) cached = ReadIntSetting(L"DryRun") ? 1 : 0;
    return cached != 0;
}

// Jump-thunk entries (E9 rel32 at the function address) are refused by default
// because patching them can redirect every caller of a shared thunk.
bool AllowThunkHooks() {
    static int cached = -1;
    if (cached < 0) cached = ReadIntSetting(L"AllowThunkHooks") ? 1 : 0;
    return cached != 0;
}

struct SymbolStringMirror {
    WCHAR* string;
    size_t length;
};

struct SymbolHookMirror {
    const SymbolStringMirror* symbols;
    size_t symbolsCount;
    void** pOriginalFunction;
    void* hookFunction;
    bool optional;
};

}  // namespace

extern "C" {

BOOL InternalWh_IsLogEnabled(void* mod) {
    (void)mod;
    // Always enabled: the standalone runtime uses the mod's own log calls as a
    // bootstrap signal (and they are useful for diagnostics).
    return TRUE;
}

void InternalWh_Log(void* mod, PCWSTR format, va_list args) {
    (void)mod;
    wchar_t message[1024] = {};
    _vsnwprintf_s(message, ARRAYSIZE(message), _TRUNCATE, format, args);
    if (wcsstr(message, L"Wrapped element")) g_sawWrapElement.store(true);
    AppendLog(message);
}

bool WhCompat_SawWrapElement() {
    return g_sawWrapElement.load();
}

int InternalWh_GetIntValue(void* mod, PCWSTR valueName, int defaultValue) {
    (void)mod;
    (void)valueName;
    return defaultValue;
}
BOOL InternalWh_SetIntValue(void* mod, PCWSTR valueName, int value) {
    (void)mod;
    (void)valueName;
    (void)value;
    return FALSE;
}
size_t InternalWh_GetStringValue(void* mod, PCWSTR valueName, PWSTR stringBuffer,
                                 size_t bufferChars) {
    (void)mod;
    (void)valueName;
    if (stringBuffer && bufferChars) stringBuffer[0] = 0;
    return 0;
}
BOOL InternalWh_SetStringValue(void* mod, PCWSTR valueName, PCWSTR value) {
    (void)mod;
    (void)valueName;
    (void)value;
    return FALSE;
}
size_t InternalWh_GetBinaryValue(void* mod, PCWSTR valueName, void* buffer, size_t bufferSize) {
    (void)mod;
    (void)valueName;
    (void)buffer;
    (void)bufferSize;
    return 0;
}
BOOL InternalWh_SetBinaryValue(void* mod, PCWSTR valueName, const void* buffer, size_t bufferSize) {
    (void)mod;
    (void)valueName;
    (void)buffer;
    (void)bufferSize;
    return FALSE;
}
BOOL InternalWh_DeleteValue(void* mod, PCWSTR valueName) {
    (void)mod;
    (void)valueName;
    return FALSE;
}

size_t InternalWh_GetModStoragePath(void* mod, PWSTR pathBuffer, size_t bufferChars) {
    (void)mod;
    std::wstring directory = AppDataDirectory();
    if (!pathBuffer || bufferChars <= directory.size()) return 0;
    wcscpy_s(pathBuffer, bufferChars, directory.c_str());
    return directory.size();
}

int InternalWh_GetIntSetting(void* mod, PCWSTR valueName, va_list args) {
    (void)mod;
    (void)args;
    return ReadIntSetting(valueName);
}

PCWSTR InternalWh_GetStringSetting(void* mod, PCWSTR valueName, va_list args) {
    (void)mod;
    (void)args;
    std::wstring name = valueName;
    DWORD size = 0;
    RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, name.c_str(), RRF_RT_REG_SZ, nullptr, nullptr,
                 &size);
    if (size == 0) {
        const wchar_t* fallback = L"#000000";
        size = (DWORD)((wcslen(fallback) + 1) * sizeof(wchar_t));
        auto* buffer = (WCHAR*)malloc(size);
        if (!buffer) return L"";
        wcscpy_s(buffer, size / sizeof(wchar_t), fallback);
        return buffer;
    }
    auto* buffer = (WCHAR*)malloc(size);
    if (!buffer) return L"";
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, name.c_str(), RRF_RT_REG_SZ, nullptr, buffer,
                     &size) != ERROR_SUCCESS) {
        free(buffer);
        return L"";
    }
    return buffer;
}

void InternalWh_FreeStringSetting(void* mod, PCWSTR string) {
    (void)mod;
    if (string) free((void*)string);
}

BOOL InternalWh_SetFunctionHook(void* mod, void* targetFunction, void* hookFunction,
                                void** originalFunction) {
    (void)mod;
    if (DryRunEnabled()) {
        wchar_t plan[512] = {};
        Hook::DescribePlan(targetFunction, plan, ARRAYSIZE(plan));
        wchar_t message[768] = {};
        swprintf_s(message, ARRAYSIZE(message), L"[dry-run] %s", plan);
        AppendLog(message);
        if (originalFunction) *originalFunction = targetFunction;
        return TRUE;
    }
    void* trampoline = nullptr;
    bool ok = Hook::Install(targetFunction, hookFunction, &trampoline);
    if (ok && originalFunction) *originalFunction = trampoline;
    if (!ok) {
        wchar_t message[512] = {};
        wchar_t dump[128] = {};
        Hook::DescribeTarget(targetFunction, dump, ARRAYSIZE(dump));
        swprintf_s(message, ARRAYSIZE(message), L"hook failed at %p (bytes: %s) reason=%s",
                   targetFunction, dump, Hook::LastError());
        AppendLog(message);
    }
    return ok ? TRUE : FALSE;
}

BOOL InternalWh_RemoveFunctionHook(void* mod, void* targetFunction) {
    (void)mod;
    return Hook::Remove(targetFunction) ? TRUE : FALSE;
}

BOOL InternalWh_ApplyHookOperations(void* mod) {
    (void)mod;
    return TRUE;  // hooks are applied immediately
}

HANDLE InternalWh_FindFirstSymbol4(void* mod, HMODULE hModule,
                                   const WH_FIND_SYMBOL_OPTIONS* options,
                                   WH_FIND_SYMBOL* findData) {
    (void)mod;
    (void)hModule;
    (void)options;
    (void)findData;
    return nullptr;
}
BOOL InternalWh_FindNextSymbol2(void* mod, HANDLE symSearch, WH_FIND_SYMBOL* findData) {
    (void)mod;
    (void)symSearch;
    (void)findData;
    return FALSE;
}
void InternalWh_FindCloseSymbol(void* mod, HANDLE symSearch) {
    (void)mod;
    (void)symSearch;
}

BOOL InternalWh_HookSymbols(void* mod, HMODULE module, const WH_SYMBOL_HOOK* symbolHooks,
                            size_t symbolHooksCount, const WH_HOOK_SYMBOLS_OPTIONS* options) {
    (void)mod;
    (void)options;

    wchar_t modulePath[MAX_PATH * 2] = {};
    GetModuleFileNameW(module, modulePath, ARRAYSIZE(modulePath));

    // The injected DLL lives in the install folder; symbols sit next to it.
    std::wstring symbolDir;
    {
        wchar_t dllPath[MAX_PATH * 2] = {};
        HMODULE self = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCWSTR)&g_moduleAnchor, &self);
        if (self && GetModuleFileNameW(self, dllPath, ARRAYSIZE(dllPath))) {
            std::wstring path = dllPath;
            size_t slash = path.find_last_of(L"\\/");
            if (slash != std::wstring::npos) symbolDir = path.substr(0, slash) + L"\\symbols";
        }
    }

    static bool symbolsInitialized = false;
    Hook::SetAllowThunkHooks(AllowThunkHooks());
    if (!symbolsInitialized) {
        symbolsInitialized = Symbols::Init(symbolDir.c_str());
        wchar_t message[512] = {};
        swprintf_s(message, ARRAYSIZE(message), L"symbols init=%d dir=%s",
                   symbolsInitialized ? 1 : 0, symbolDir.c_str());
        AppendLog(message);
        if (!symbolsInitialized) return FALSE;
    }

    std::wstring pdbPath;
    bool moduleLoaded = Symbols::LoadModule(module, symbolDir, &pdbPath);
    {
        wchar_t message[1024] = {};
        swprintf_s(message, ARRAYSIZE(message), L"module %s loaded=%d pdb=%s", modulePath,
                   moduleLoaded ? 1 : 0, pdbPath.c_str());
        AppendLog(message);
    }
    if (!moduleLoaded) return FALSE;

    if (ReadIntSetting(L"DumpSymbols")) {
        static bool dumped = false;
        if (!dumped) {
            dumped = true;
            for (const wchar_t* mask : {L"*OnPointerMoved*", L"*UpdateVisualStates*",
                                        L"*TaskbarFrame::On*"}) {
                std::wstring list = Symbols::DumpMatches(mask, 12);
                AppendLog((std::wstring(L"dump ") + mask + L": " + list).c_str());
            }
        }
    }

    auto* hooks = reinterpret_cast<const SymbolHookMirror*>(symbolHooks);
    bool allResolved = true;
    for (size_t index = 0; index < symbolHooksCount; index++) {
        const SymbolHookMirror& hook = hooks[index];
        void* address = nullptr;
        std::wstring matched;
        std::wstring requested;
        for (size_t s = 0; s < hook.symbolsCount && !address; s++) {
            std::wstring name(hook.symbols[s].string, hook.symbols[s].length);
            requested = name;
            address = Symbols::Find(name, &matched);
        }

        if (!address) {
            wchar_t message[2048] = {};
            swprintf_s(message, ARRAYSIZE(message), L"symbol not found: %s%s%s", requested.c_str(),
                       matched.empty() ? L"" : L"\n  samples: ", matched.c_str());
            AppendLog(message);
            {
                std::wstring summary = Symbols::DebugSummary();
                AppendLog((L"symbol db: " + summary).c_str());
            }
            if (!hook.optional) allResolved = false;
            continue;
        }

        {
            wchar_t message[1024] = {};
            swprintf_s(message, ARRAYSIZE(message), L"symbol %s -> %p", matched.c_str(), address);
            AppendLog(message);
        }

        if (hook.hookFunction) {
            // Some Taskbar.View entry points are linker/import thunks shared by
            // several methods; hooking them hands the detour a "this" pointer
            // that belongs to a different object and crashes the shell.
            // ExperienceToggleButton::UpdateVisualStates is such a case, and the
            // mod does not need it (TaskListButton hooks already bootstrap).
            if (matched.find(L"ExperienceToggleButton") != std::wstring::npos) {
                if (hook.pOriginalFunction) *hook.pOriginalFunction = address;
                AppendLog((L"skip unsafe shared-thunk hook: " + matched).c_str());
                continue;
            }
            if (DryRunEnabled()) {
                wchar_t plan[512] = {};
                Hook::DescribePlan(address, plan, ARRAYSIZE(plan));
                wchar_t planMessage[768] = {};
                swprintf_s(planMessage, ARRAYSIZE(planMessage), L"[dry-run] %s", plan);
                AppendLog(planMessage);
                if (hook.pOriginalFunction) *hook.pOriginalFunction = address;
                continue;
            }
            void* trampoline = nullptr;
            if (!Hook::Install(address, hook.hookFunction, &trampoline)) {
                wchar_t message[1024] = {};
                wchar_t dump[128] = {};
                Hook::DescribeTarget(address, dump, ARRAYSIZE(dump));
                swprintf_s(message, ARRAYSIZE(message),
                           L"hook install failed for %s at %p (%s) reason=%s", matched.c_str(),
                           address, dump, Hook::LastError());
                AppendLog(message);
                if (!hook.optional) allResolved = false;
                continue;
            }
            if (hook.pOriginalFunction) *hook.pOriginalFunction = trampoline;
        } else if (hook.pOriginalFunction) {
            *hook.pOriginalFunction = address;
        }
    }

    return allResolved ? TRUE : FALSE;
}

BOOL InternalWh_Disasm(void* mod, void* address, WH_DISASM_RESULT* result) {
    (void)mod;
    (void)address;
    (void)result;
    return FALSE;
}

const WH_URL_CONTENT* InternalWh_GetUrlContent(void* mod, PCWSTR url,
                                               const WH_GET_URL_CONTENT_OPTIONS* options) {
    (void)mod;
    (void)url;
    (void)options;
    return nullptr;
}

void InternalWh_FreeUrlContent(void* mod, const WH_URL_CONTENT* content) {
    (void)mod;
    (void)content;
}

}  // extern "C"
