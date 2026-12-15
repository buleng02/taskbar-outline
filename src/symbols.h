#pragma once

#include <windows.h>

#include <string>
#include <vector>

// Resolves private C++ symbols of a system module using the module's PDB.
// Replaces Windhawk's symbol service (HookSymbols), but keeps the same
// "undecorated C++ signature" input format.
namespace Symbols {

// Loads dbghelp.dll (prefers a local copy next to the host executable) and
// points the symbol search path at the given directory.
bool Init(const wchar_t* symbolDirectory);

void Shutdown();

// Registers a loaded module and loads its PDB. `pdbDirectory` may contain
// <Module>.pdb either flat or in a symsrv layout.
bool LoadModule(HMODULE module, const std::wstring& pdbDirectory, std::wstring* pdbPathOut);

// Finds a function by its undecorated C++ signature (the same string format
// that Windhawk mods pass to HookSymbols). Returns nullptr when not found.
void* Find(const std::wstring& undecoratedName, std::wstring* matchedNameOut);

// Diagnostic: returns "count=N first: a, b, c" for the loaded modules.
std::wstring DebugSummary();

// Diagnostic: lists symbol names matching a wildcard mask, with their RVAs.
std::wstring DumpMatches(const std::wstring& mask, size_t limit);

}  // namespace Symbols
