#include "symbols.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cwchar>

#include <dbghelp.h>

namespace {

// ---- dbghelp entry points, loaded dynamically so we can pick our own copy ----
using SymInitializeW_t = decltype(&::SymInitializeW);
using SymCleanup_t = decltype(&::SymCleanup);
using SymSetOptions_t = decltype(&::SymSetOptions);
using SymGetOptions_t = decltype(&::SymGetOptions);
using SymSetSearchPathW_t = decltype(&::SymSetSearchPathW);
using SymLoadModuleExW_t = decltype(&::SymLoadModuleExW);
using SymEnumSymbolsW_t = decltype(&::SymEnumSymbolsW);
using UnDecorateSymbolName_t = decltype(&::UnDecorateSymbolName);
using UnDecorateSymbolNameW_t = DWORD(WINAPI*)(PCWSTR, PWSTR, DWORD, DWORD);

struct DbgHelpApi {
    HMODULE module = nullptr;
    SymInitializeW_t SymInitializeW = nullptr;
    SymCleanup_t SymCleanup = nullptr;
    SymSetOptions_t SymSetOptions = nullptr;
    SymGetOptions_t SymGetOptions = nullptr;
    SymSetSearchPathW_t SymSetSearchPathW = nullptr;
    SymLoadModuleExW_t SymLoadModuleExW = nullptr;
    SymEnumSymbolsW_t SymEnumSymbolsW = nullptr;
    UnDecorateSymbolName_t UnDecorateSymbolName = nullptr;
    UnDecorateSymbolNameW_t UnDecorateSymbolNameW = nullptr;
};

DbgHelpApi g_api;

struct ModuleEntry {
    HMODULE module = nullptr;
    DWORD64 base = 0;
    uintptr_t imageBase = 0;
    uintptr_t imageEnd = 0;
    std::wstring pdbPath;
};

std::vector<ModuleEntry> g_modules;
std::wstring g_symbolDirectory;

std::wstring ToLower(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](wchar_t c) { return (wchar_t)towlower(c); });
    return value;
}

// Strips whitespace and access/calling-convention noise so that strings coming
// from a PDB and from a mod source compare equal.
std::wstring Normalize(const std::wstring& value) {
    std::wstring out;
    out.reserve(value.size());
    for (wchar_t c : value) {
        if (c == L' ' || c == L'\t' || c == L'\r' || c == L'\n') continue;
        out.push_back((wchar_t)towlower(c));
    }
    return out;
}

// Returns "method(params)" from a full signature, e.g.
// "private: void __cdecl a::b::f(void)" -> "f(void)".
std::wstring TailSignature(const std::wstring& normalized) {
    size_t paren = normalized.find(L'(');
    size_t end = paren == std::wstring::npos ? normalized.size() : paren;
    size_t scope = normalized.rfind(L"::", end);
    size_t start = scope == std::wstring::npos ? 0 : scope + 2;
    return normalized.substr(start);
}

// Comparison key that ignores access specifiers, calling conventions, return
// types and the parameter list: "class::method" (lowercase, no spaces).
std::wstring CoreKey(const std::wstring& normalized) {
    std::wstring value = normalized;
    size_t paren = value.find(L'(');
    if (paren != std::wstring::npos) value = value.substr(0, paren);

    // Drop trailing qualifiers that can appear after the name.
    for (const wchar_t* suffix : {L" const", L" volatile"}) {
        size_t position = value.rfind(suffix);
        if (position != std::wstring::npos && position + wcslen(suffix) == value.size()) {
            value = value.substr(0, position);
        }
    }

    size_t scope = value.rfind(L"::");
    if (scope == std::wstring::npos) return value;
    size_t methodStart = scope + 2;
    size_t previous = scope == 0 ? std::wstring::npos : value.rfind(L"::", scope - 1);
    size_t classStart = previous == std::wstring::npos ? 0 : previous + 2;
    if (classStart >= methodStart) return value.substr(methodStart);
    return value.substr(classStart);
}

// Extracts the method name from a signature, preserving original casing
// (symbol enumeration masks are case sensitive).
std::wstring MethodNameFromSignature(const std::wstring& signature) {
    size_t paren = signature.find(L'(');
    std::wstring head = paren == std::wstring::npos ? signature : signature.substr(0, paren);
    while (!head.empty() && iswspace(head.back())) head.pop_back();
    size_t scope = head.rfind(L"::");
    if (scope == std::wstring::npos) {
        size_t space = head.find_last_of(L" \t");
        return space == std::wstring::npos ? head : head.substr(space + 1);
    }
    return head.substr(scope + 2);
}

const wchar_t* BaseName(const std::wstring& path) {
    size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path.c_str() : path.c_str() + slash + 1;
}

std::wstring DirectoryOf(const std::wstring& path) {
    size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring() : path.substr(0, slash);
}

bool FileExists(const std::wstring& path) {
    DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring ModulePath(HMODULE module) {
    wchar_t buffer[MAX_PATH * 2] = {};
    DWORD length = GetModuleFileNameW(module, buffer, ARRAYSIZE(buffer));
    if (length == 0) return std::wstring();
    return std::wstring(buffer, length);
}

// Reads the CodeView record of an already loaded PE image to build the
// "GUID+age" folder name that symsrv uses.
bool ReadCodeViewId(HMODULE module, std::wstring* idOut) {
    if (!module || !idOut) return false;
    auto* base = reinterpret_cast<uint8_t*>(module);
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;
    auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG];
    if (!dir.VirtualAddress || dir.Size < sizeof(IMAGE_DEBUG_DIRECTORY)) return false;
    auto* debug = reinterpret_cast<IMAGE_DEBUG_DIRECTORY*>(base + dir.VirtualAddress);
    if (debug->Type != IMAGE_DEBUG_TYPE_CODEVIEW) return false;
    auto* codeview = reinterpret_cast<uint8_t*>(base + debug->AddressOfRawData);
    if (memcmp(codeview, "RSDS", 4) != 0) return false;
    const GUID* guid = reinterpret_cast<const GUID*>(codeview + 4);
    DWORD age = 0;
    memcpy(&age, codeview + 4 + sizeof(GUID), sizeof(age));
    wchar_t buffer[64] = {};
    swprintf_s(buffer, ARRAYSIZE(buffer), L"%08X%04X%04X", guid->Data1, guid->Data2,
               guid->Data3);
    std::wstring id = buffer;
    for (int k = 0; k < 8; k++) {
        wchar_t byteText[4] = {};
        swprintf_s(byteText, ARRAYSIZE(byteText), L"%02X", guid->Data4[k]);
        id += byteText;
    }
    wchar_t ageText[16] = {};
    swprintf_s(ageText, ARRAYSIZE(ageText), L"%X", age);
    id += ageText;
    *idOut = id;
    return true;
}

struct FindContext {
    struct Candidate {
        void* address = nullptr;
        std::wstring display;
        std::wstring normalized;
        std::wstring core;
        bool exact = false;
    };
    std::wstring requestedNormalized;
    std::wstring requestedCore;
    std::vector<Candidate> candidates;
    size_t visited = 0;
    uintptr_t imageBase = 0;
    uintptr_t imageEnd = 0;
};

// Matches PSYM_ENUMERATESYMBOLS_CALLBACKW exactly (second parameter is ULONG).
BOOL CALLBACK EnumCallback(PSYMBOL_INFOW symbol, ULONG symbolSize, PVOID userContext) {
    auto* context = static_cast<FindContext*>(userContext);
    if (!context || !symbol || !symbol->NameLen) return TRUE;
    (void)symbolSize;
    context->visited++;
    if (symbol->Flags & SYMFLAG_TLSREL) return TRUE;
    if (symbol->Address == 0) return TRUE;

    wchar_t undecorated[4096] = {};
    std::wstring display;
    if (g_api.UnDecorateSymbolNameW &&
        g_api.UnDecorateSymbolNameW(symbol->Name, undecorated, ARRAYSIZE(undecorated), 0)) {
        display = undecorated;
    } else if (g_api.UnDecorateSymbolName) {
        char narrowInput[2048] = {};
        WideCharToMultiByte(CP_UTF8, 0, symbol->Name, -1, narrowInput, sizeof(narrowInput),
                            nullptr, nullptr);
        char narrowOutput[4096] = {};
        if (g_api.UnDecorateSymbolName(narrowInput, narrowOutput, sizeof(narrowOutput), 0)) {
            wchar_t wide[4096] = {};
            MultiByteToWideChar(CP_UTF8, 0, narrowOutput, -1, wide, ARRAYSIZE(wide));
            display = wide;
        }
    }
    if (display.empty()) display = symbol->Name;

    std::wstring normalized = Normalize(display);

    bool exact = normalized == context->requestedNormalized;
    bool coreMatch = !context->requestedCore.empty() &&
                     CoreKey(normalized) == context->requestedCore;
    if (!exact && !coreMatch) return TRUE;

    // DbgHelp has reported either a module-relative or an absolute address
    // depending on version/options; pick whichever lands inside this image.
    uintptr_t absolute = (uintptr_t)symbol->Address;
    uintptr_t relative = (uintptr_t)(symbol->ModBase + symbol->Address);
    uintptr_t resolved = relative;
    if (context->imageBase && absolute >= context->imageBase && absolute < context->imageEnd) {
        resolved = absolute;
    } else if (context->imageBase && relative >= context->imageBase &&
               relative < context->imageEnd) {
        resolved = relative;
    }
    void* address = reinterpret_cast<void*>(resolved);
    if (context->candidates.size() < 64) {
        FindContext::Candidate candidate;
        candidate.address = address;
        candidate.display = display;
        candidate.normalized = normalized;
        candidate.core = CoreKey(normalized);
        candidate.exact = exact;
        context->candidates.push_back(std::move(candidate));
    }
    // Exact matches are decisive; otherwise keep scanning for a unique core match.
    return exact ? FALSE : TRUE;
}

bool TryLoad(HMODULE module, const std::wstring& pdbPath, DWORD64* baseOut) {
    if (!g_api.SymLoadModuleExW) return false;
    std::wstring imagePath = ModulePath(module);
    if (imagePath.empty()) return false;
    DWORD64 base = 0;

    // Strategy A: image + explicit PDB path as module name.
    if (!pdbPath.empty()) {
        base = g_api.SymLoadModuleExW(GetCurrentProcess(), nullptr, imagePath.c_str(),
                                      pdbPath.c_str(), (DWORD64)(uintptr_t)module, 0, nullptr, 0);
        if (base) {
            *baseOut = base;
            return true;
        }
    }

    // Strategy B: search path based lookup (symsrv layout).
    base = g_api.SymLoadModuleExW(GetCurrentProcess(), nullptr, imagePath.c_str(), nullptr,
                                  (DWORD64)(uintptr_t)module, 0, nullptr, 0);
    if (base) {
        *baseOut = base;
        return true;
    }

    if (GetLastError() == ERROR_SUCCESS) {
        // Already loaded from an earlier call.
        *baseOut = (DWORD64)(uintptr_t)module;
        return true;
    }
    return false;
}

}  // namespace

namespace Symbols {

bool Init(const wchar_t* symbolDirectory) {
    if (symbolDirectory) g_symbolDirectory = symbolDirectory;

    // Prefer a dbghelp.dll that sits next to our own binary (it can pair with a
    // symsrv.dll for on-demand downloads); otherwise use the system one.
    wchar_t ownPath[MAX_PATH * 2] = {};
    DWORD length = GetModuleFileNameW(nullptr, ownPath, ARRAYSIZE(ownPath));
    if (length) {
        std::wstring local = DirectoryOf(ownPath) + L"\\dbghelp.dll";
        if (FileExists(local)) {
            g_api.module = LoadLibraryExW(local.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        }
    }
    if (!g_api.module) g_api.module = LoadLibraryW(L"dbghelp.dll");
    if (!g_api.module) return false;

    g_api.SymInitializeW =
        (SymInitializeW_t)GetProcAddress(g_api.module, "SymInitializeW");
    g_api.SymCleanup = (SymCleanup_t)GetProcAddress(g_api.module, "SymCleanup");
    g_api.SymSetOptions = (SymSetOptions_t)GetProcAddress(g_api.module, "SymSetOptions");
    g_api.SymGetOptions = (SymGetOptions_t)GetProcAddress(g_api.module, "SymGetOptions");
    g_api.SymSetSearchPathW =
        (SymSetSearchPathW_t)GetProcAddress(g_api.module, "SymSetSearchPathW");
    g_api.SymLoadModuleExW =
        (SymLoadModuleExW_t)GetProcAddress(g_api.module, "SymLoadModuleExW");
    g_api.SymEnumSymbolsW =
        (SymEnumSymbolsW_t)GetProcAddress(g_api.module, "SymEnumSymbolsW");
    g_api.UnDecorateSymbolName =
        (UnDecorateSymbolName_t)GetProcAddress(g_api.module, "UnDecorateSymbolName");
    g_api.UnDecorateSymbolNameW =
        (UnDecorateSymbolNameW_t)GetProcAddress(g_api.module, "UnDecorateSymbolNameW");

    if (!g_api.SymInitializeW || !g_api.SymLoadModuleExW || !g_api.SymEnumSymbolsW) return false;

    g_api.SymSetOptions(SYMOPT_DEFERRED_LOADS | SYMOPT_UNDNAME | SYMOPT_LOAD_LINES |
                        SYMOPT_FAIL_CRITICAL_ERRORS | SYMOPT_NO_PROMPTS);

    std::wstring searchPath;
    if (!g_symbolDirectory.empty()) {
        searchPath = g_symbolDirectory;
        // If a symsrv.dll is available next to our binaries, allow downloads.
        if (FileExists(g_symbolDirectory + L"\\..\\symsrv.dll")) {
            searchPath += L";srv*" + g_symbolDirectory + L"*https://msdl.microsoft.com/download/symbols";
        }
    }

    if (!g_api.SymInitializeW(GetCurrentProcess(), searchPath.empty() ? nullptr : searchPath.c_str(),
                              FALSE)) {
        if (GetLastError() != ERROR_SUCCESS) return false;
    }
    return true;
}

void Shutdown() {
    g_modules.clear();
    if (g_api.SymCleanup) g_api.SymCleanup(GetCurrentProcess());
    if (g_api.module) {
        FreeLibrary(g_api.module);
        g_api.module = nullptr;
    }
}

bool LoadModule(HMODULE module, const std::wstring& pdbDirectory, std::wstring* pdbPathOut) {
    if (!module || !g_api.SymLoadModuleExW) return false;
    for (const auto& entry : g_modules) {
        if (entry.module == module) {
            if (pdbPathOut) *pdbPathOut = entry.pdbPath;
            return true;
        }
    }

    std::wstring moduleName = BaseName(ModulePath(module));
    std::wstring baseName = moduleName;
    size_t dot = baseName.find_last_of(L'.');
    if (dot != std::wstring::npos) baseName = baseName.substr(0, dot);
    std::wstring pdbName = baseName + L".pdb";

    std::wstring codeViewId;
    ReadCodeViewId(module, &codeViewId);

    // Candidate PDB locations, in priority order.
    std::vector<std::wstring> candidates;
    if (!pdbDirectory.empty()) {
        if (!codeViewId.empty()) {
            candidates.push_back(pdbDirectory + L"\\" + pdbName + L"\\" + codeViewId + L"\\" + pdbName);
            candidates.push_back(pdbDirectory + L"\\" + codeViewId + L"\\" + pdbName);
        }
        candidates.push_back(pdbDirectory + L"\\" + pdbName);
    }

    std::wstring chosen;
    for (const auto& candidate : candidates) {
        if (FileExists(candidate)) {
            chosen = candidate;
            break;
        }
    }

    if (!chosen.empty()) {
        // Make strategy B work as well by extending the search path with the
        // directory that holds the PDB in a symsrv layout.
        std::wstring layoutRoot = chosen.size() > pdbName.size() + 1
                                      ? chosen.substr(0, chosen.size() - pdbName.size() - 1)
                                      : pdbDirectory;
        size_t separator = layoutRoot.find_last_of(L"\\/");
        if (!codeViewId.empty() && separator != std::wstring::npos) {
            std::wstring maybeRoot = layoutRoot.substr(0, separator);
            if (!maybeRoot.empty() && maybeRoot != layoutRoot) layoutRoot = maybeRoot;
        }
        std::wstring searchPath = layoutRoot + L";" + pdbDirectory;
        if (g_api.SymSetSearchPathW) {
            g_api.SymSetSearchPathW(GetCurrentProcess(), searchPath.c_str());
        }
    }

    DWORD64 base = 0;
    if (!TryLoad(module, chosen, &base)) return false;

    ModuleEntry entry;
    entry.module = module;
    entry.base = base;
    entry.imageBase = (uintptr_t)module;
    {
        auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(module);
        if (dos->e_magic == IMAGE_DOS_SIGNATURE) {
            auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>((uint8_t*)module + dos->e_lfanew);
            if (nt->Signature == IMAGE_NT_SIGNATURE) {
                entry.imageEnd = entry.imageBase + nt->OptionalHeader.SizeOfImage;
            }
        }
    }
    if (!entry.imageEnd) entry.imageEnd = entry.imageBase + 0x4000000;
    entry.pdbPath = chosen;
    g_modules.push_back(entry);
    if (pdbPathOut) *pdbPathOut = chosen;
    return true;
}

void* Find(const std::wstring& undecoratedName, std::wstring* matchedNameOut) {
    if (g_modules.empty() || !g_api.SymEnumSymbolsW) return nullptr;

    FindContext context;
    context.requestedNormalized = Normalize(undecoratedName);
    context.requestedCore = CoreKey(context.requestedNormalized);

    // Wildcard mask: the last identifier before the parameter list.
    std::wstring mask = L"*";
    std::wstring methodName = MethodNameFromSignature(undecoratedName);
    if (!methodName.empty()) mask = L"*" + methodName + L"*";

    for (const auto& entry : g_modules) {
        context.candidates.clear();
        context.imageBase = entry.imageBase;
        context.imageEnd = entry.imageEnd;
        g_api.SymEnumSymbolsW(GetCurrentProcess(), entry.base, mask.c_str(), EnumCallback,
                              &context);

        // Preference: exact signature match, then a unique overload match.
        const FindContext::Candidate* chosen = nullptr;
        for (const auto& candidate : context.candidates) {
            if (candidate.exact) {
                chosen = &candidate;
                break;
            }
        }
        if (!chosen) {
            const FindContext::Candidate* unique = nullptr;
            bool ambiguous = false;
            for (const auto& candidate : context.candidates) {
                if (candidate.core != context.requestedCore) continue;
                if (unique) {
                    ambiguous = true;
                    break;
                }
                unique = &candidate;
            }
            if (unique && !ambiguous) chosen = unique;
            if (!chosen && ambiguous && matchedNameOut) {
                matchedNameOut->clear();
                int shown = 0;
                for (const auto& candidate : context.candidates) {
                    if (candidate.core != context.requestedCore) continue;
                    if (shown++ >= 4) break;
                    if (!matchedNameOut->empty()) *matchedNameOut += L" | ";
                    *matchedNameOut += L"ambiguous: " + candidate.display;
                }
            }
        }
        if (chosen) {
            if (matchedNameOut) *matchedNameOut = chosen->display;
            return chosen->address;
        }
    }
    return nullptr;
}

std::wstring DebugSummary() {
    if (g_modules.empty() || !g_api.SymEnumSymbolsW) return L"no modules";
    FindContext context;
    context.requestedCore.clear();
    for (const auto& entry : g_modules) {
        context.visited = 0;
        context.candidates.clear();
        g_api.SymEnumSymbolsW(GetCurrentProcess(), entry.base, L"*", EnumCallback, &context);
    }
    wchar_t buffer[1024] = {};
    swprintf_s(buffer, ARRAYSIZE(buffer), L"enum visited=%zu matched=%zu", context.visited,
               context.candidates.size());
    std::wstring result = buffer;
    for (size_t index = 0; index < context.candidates.size() && index < 3; index++) {
        result += L" | " + context.candidates[index].display;
    }
    result += L" | base=";
    swprintf_s(buffer, ARRAYSIZE(buffer), L"%p", (void*)g_modules[0].base);
    result += buffer;
    return result;
}

namespace {

struct DumpContext {
    std::wstring out;
    size_t limit = 20;
    size_t shown = 0;
    uintptr_t imageBase = 0;
};

BOOL CALLBACK DumpCallback(PSYMBOL_INFOW symbol, ULONG symbolSize, PVOID userContext) {
    auto* context = static_cast<DumpContext*>(userContext);
    if (!context || !symbol || !symbol->NameLen) return TRUE;
    (void)symbolSize;
    if (context->shown >= context->limit) return FALSE;
    wchar_t undecorated[2048] = {};
    std::wstring display = symbol->Name;
    if (g_api.UnDecorateSymbolNameW &&
        g_api.UnDecorateSymbolNameW(symbol->Name, undecorated, ARRAYSIZE(undecorated), 0)) {
        display = undecorated;
    }
    wchar_t line[2304] = {};
    swprintf_s(line, ARRAYSIZE(line), L"%s @ rva=0x%llX", display.c_str(),
               (unsigned long long)symbol->Address);
    if (!context->out.empty()) context->out += L" || ";
    context->out += line;
    context->shown++;
    return context->shown < context->limit;
}

}  // namespace

std::wstring DumpMatches(const std::wstring& mask, size_t limit) {
    if (g_modules.empty() || !g_api.SymEnumSymbolsW) return L"no modules";
    DumpContext context;
    context.limit = limit ? limit : 20;
    for (const auto& entry : g_modules) {
        g_api.SymEnumSymbolsW(GetCurrentProcess(), entry.base, mask.c_str(), DumpCallback, &context);
    }
    return context.out.empty() ? L"(no match)" : context.out;
}

}  // namespace Symbols
