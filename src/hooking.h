#pragma once

#include <windows.h>

// Minimal x64 inline hook engine (absolute-jump patch + relocated trampoline).
// Replaces the engine's Wh_SetFunctionHook / Wh_ApplyHookOperations.
namespace Hook {

// Installs a hook. On success *trampolineOut receives a callable copy of the
// original function prologue. Returns false (and leaves the target untouched)
// when the prologue cannot be relocated safely.
bool Install(void* target, void* detour, void** trampolineOut);

// Allows hooking function entries that are themselves relative jumps (thunks).
void SetAllowThunkHooks(bool allow);

// Restores the original bytes. Returns false when the address isn't hooked.
bool Remove(void* target);

void RemoveAll();

// Human-readable debug dump of the first bytes at the target, for the log.
void DescribeTarget(void* target, wchar_t* buffer, size_t bufferChars);

// Dry-run diagnostic: decodes the prologue and reports the plan without
// patching anything. Returns false when the prologue can't be hooked.
bool DescribePlan(void* target, wchar_t* buffer, size_t bufferChars);

// Reason for the last failed Install() call.
const wchar_t* LastError();

}  // namespace Hook
