#include "hooking.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include <tlhelp32.h>

namespace {

constexpr size_t kPatchSize = 14;  // FF 25 00 00 00 00 + 8-byte address

struct HookEntry {
    uint8_t* target = nullptr;
    uint8_t* detour = nullptr;
    uint8_t* trampoline = nullptr;
    uint8_t saved[32] = {};
    size_t savedLen = 0;
};

std::vector<HookEntry> g_hooks;
thread_local const wchar_t* g_lastError = L"";
bool g_allowThunkHooks = false;

#define HOOK_FAIL(reason)     \
    do {                      \
        g_lastError = reason; \
        return false;         \
    } while (0)

struct Decoded {
    size_t length = 0;
    bool ripRelative = false;
    size_t dispOffset = 0;
    bool branch = false;  // relative branch (E8/E9/EB/Jcc), relocated by Install
    size_t branchOffset = 0;
    size_t branchSize = 0;
    bool unknown = false;
};

enum class OpClass {
    kNoModRm,
    kModRm,
    kModRmImm8,
    kModRmImmZ,
    kImmZ,
    kImm8,
    kRel8,
    kRelZ,
    kImm16,
    kImm16Imm8,
    kImmAbs,       // moffs: unsupported
    kUnsupported,
    kGroup3,       // F6/F7: immediate depends on modrm.reg
    kMovImm,       // B0-BF
};

OpClass ClassifyOneByte(uint8_t op) {
    // ALU group 00-3F.
    if (op < 0x40) {
        switch (op & 0x07) {
            case 0:
            case 1:
            case 2:
            case 3:
                return OpClass::kModRm;
            case 4:
                return OpClass::kImm8;
            case 5:
                return OpClass::kImmZ;
        }
        switch (op) {
            case 0x06:
            case 0x07:
            case 0x0E:
            case 0x16:
            case 0x17:
            case 0x1E:
            case 0x1F:
            case 0x27:
            case 0x2F:
            case 0x37:
            case 0x3F:
                return OpClass::kUnsupported;
        }
        return OpClass::kModRm;
    }
    if (op >= 0x50 && op <= 0x5F) return OpClass::kNoModRm;  // push/pop
    if (op >= 0x70 && op <= 0x7F) return OpClass::kRel8;     // jcc rel8
    if (op >= 0x90 && op <= 0x9F) return OpClass::kNoModRm;
    if (op >= 0xA4 && op <= 0xA7) return OpClass::kNoModRm;
    if (op >= 0xAA && op <= 0xAF) return OpClass::kNoModRm;
    if (op >= 0xB0 && op <= 0xBF) return OpClass::kMovImm;
    if (op >= 0xD8 && op <= 0xDF) return OpClass::kModRm;   // x87
    if (op >= 0xE0 && op <= 0xE3) return OpClass::kRel8;
    if (op >= 0xEC && op <= 0xEF) return OpClass::kNoModRm;
    if (op >= 0xF8) return OpClass::kNoModRm;

    switch (op) {
        case 0x60:
        case 0x61:
        case 0x6C:
        case 0x6D:
        case 0x6E:
        case 0x6F:
        case 0x90:
        case 0x98:
        case 0x99:
        case 0x9B:
        case 0x9C:
        case 0x9D:
        case 0x9E:
        case 0x9F:
        case 0xC3:
        case 0xC9:
        case 0xCB:
        case 0xCC:
        case 0xCE:
        case 0xCF:
        case 0xD7:
        case 0xF1:
        case 0xF4:
        case 0xF5:
            return OpClass::kNoModRm;
        case 0x62:  // EVEX prefix
        case 0xEA:
            return OpClass::kUnsupported;
        case 0x63:
        case 0x69:
        case 0x6B:
        case 0x84:
        case 0x85:
        case 0x86:
        case 0x87:
        case 0x8F:
        case 0xC0:
        case 0xC1:
        case 0xD0:
        case 0xD1:
        case 0xD2:
        case 0xD3:
        case 0xFE:
        case 0xFF:
            return OpClass::kModRm;
        case 0x68:
            return OpClass::kImmZ;
        case 0x6A:
        case 0xA8:
        case 0xCD:
        case 0xD4:
        case 0xD5:
        case 0xE4:
        case 0xE5:
        case 0xE6:
        case 0xE7:
            return OpClass::kImm8;
        case 0xA0:
        case 0xA1:
        case 0xA2:
        case 0xA3:
            return OpClass::kImmAbs;
        case 0xA9:
            return OpClass::kImmZ;
        case 0xC2:
        case 0xCA:
            return OpClass::kImm16;
        case 0xC6:
            return OpClass::kModRmImm8;
        case 0xC7:
            return OpClass::kModRmImmZ;
        case 0xC8:
            return OpClass::kImm16Imm8;
        case 0xE8:
        case 0xE9:
            return OpClass::kRelZ;
        case 0xEB:
            return OpClass::kRel8;
        case 0xF6:
        case 0xF7:
            return OpClass::kGroup3;
    }
    return OpClass::kModRm;
}

// Returns false when the instruction cannot be decoded.
bool DecodeOne(const uint8_t* code, Decoded& out) {
    size_t i = 0;
    bool operandSize16 = false;
    bool addressSize32 = false;
    bool rexW = false;

    for (int guard = 0; guard < 16; guard++) {
        uint8_t b = code[i];
        if (b == 0x66) {
            operandSize16 = true;
            i++;
            continue;
        }
        if (b == 0x67) {
            addressSize32 = true;
            i++;
            continue;
        }
        if (b == 0xF0 || b == 0xF2 || b == 0xF3 || b == 0x2E || b == 0x36 || b == 0x3E ||
            b == 0x26 || b == 0x64 || b == 0x65) {
            i++;
            continue;
        }
        if ((b & 0xF0) == 0x40) {
            rexW = (b & 0x08) != 0;
            i++;
        }
        break;
    }

    if (code[i] == 0x0F) {
        i++;
        uint8_t op2 = code[i++];
        bool hasModRm = true;
        switch (op2) {
            case 0x05:  // syscall
            case 0x0B:  // ud2
            case 0x31:  // rdtsc
            case 0x34:  // sysenter
            case 0x35:  // sysexit
            case 0x06:  // clts
            case 0x08:  // invd
            case 0x09:  // wbinvd
            case 0x0E:  // femms
            case 0x30:  // wrmsr
            case 0x32:  // rdmsr
            case 0x33:  // rdpmc
            case 0x77:  // emms
            case 0xA2:  // cpuid
                hasModRm = false;
                break;
            case 0x38:
            case 0x3A: {
                uint8_t op3 = code[i++];
                (void)op3;
                hasModRm = true;
                if (op2 == 0x3A) i += 0;  // imm8 handled below
                break;
            }
            default:
                hasModRm = true;
                break;
        }
        if (hasModRm) {
            uint8_t modrm = code[i];
            uint8_t mod = (uint8_t)(modrm >> 6);
            uint8_t rm = (uint8_t)(modrm & 0x07);
            i++;
            if (mod != 3 && rm == 4) {
                uint8_t sib = code[i++];
                uint8_t base = (uint8_t)(sib & 0x07);
                if (mod == 0 && base == 5) i += 4;
            }
            if (mod == 0 && rm == 5) {
                out.ripRelative = true;
                out.dispOffset = i;
                i += 4;
            } else if (mod == 1) {
                i += 1;
            } else if (mod == 2) {
                i += 4;
            }
        }
        if (op2 == 0x3A) i += 1;  // imm8 for the 3-byte escape
        out.length = i;
        return true;
    }

    uint8_t op = code[i];
    OpClass cls = ClassifyOneByte(op);
    i++;

    if (cls == OpClass::kUnsupported || cls == OpClass::kImmAbs) {
        out.unknown = true;
        return false;
    }
    if (cls == OpClass::kRel8 || cls == OpClass::kRelZ) {
        out.branch = true;
        out.branchOffset = i;
        out.branchSize = cls == OpClass::kRel8 ? 1 : 4;
        out.length = i + out.branchSize;
        return true;
    }
    if (cls == OpClass::kNoModRm) {
        out.length = i;
        return true;
    }
    if (cls == OpClass::kImm8) {
        out.length = i + 1;
        return true;
    }
    if (cls == OpClass::kImmZ) {
        out.length = i + (operandSize16 ? 2 : 4);
        return true;
    }
    if (cls == OpClass::kImm16) {
        out.length = i + 2;
        return true;
    }
    if (cls == OpClass::kImm16Imm8) {
        out.length = i + 3;
        return true;
    }
    if (cls == OpClass::kMovImm) {
        // B0-B7: imm8. B8-BF: imm16/32/64 depending on operand size and REX.W.
        if (op < 0xB8) {
            out.length = i + 1;
        } else if (operandSize16) {
            out.length = i + 2;
        } else if (rexW) {
            out.length = i + 8;
        } else {
            out.length = i + 4;
        }
        return true;
    }

    // Everything below has a ModR/M byte.
    uint8_t modrm = code[i];
    uint8_t mod = (uint8_t)(modrm >> 6);
    uint8_t rm = (uint8_t)(modrm & 0x07);
    uint8_t reg = (uint8_t)((modrm >> 3) & 0x07);
    i++;
    if (mod != 3 && rm == 4) {
        uint8_t sib = code[i++];
        uint8_t base = (uint8_t)(sib & 0x07);
        if (mod == 0 && base == 5) {
            i += 4;
        }
    }
    if (mod == 0 && rm == 5) {
        if (!addressSize32) {
            out.ripRelative = true;
            out.dispOffset = i;
        }
        i += 4;
    } else if (mod == 1) {
        i += 1;
    } else if (mod == 2) {
        i += 4;
    }

    switch (cls) {
        case OpClass::kModRmImm8:
            i += 1;
            break;
        case OpClass::kModRmImmZ:
            i += operandSize16 ? 2 : 4;
            break;
        case OpClass::kGroup3:
            if (reg == 0 || reg == 1) {
                if (op == 0xF6) {
                    i += 1;
                } else {
                    i += operandSize16 ? 2 : 4;
                }
            }
            break;
        default:
            break;
    }
    out.length = i;
    return true;
}

void WriteAbsoluteJump(uint8_t* where, const void* destination) {
    where[0] = 0xFF;
    where[1] = 0x25;
    where[2] = 0x00;
    where[3] = 0x00;
    where[4] = 0x00;
    where[5] = 0x00;
    uint64_t address = reinterpret_cast<uint64_t>(destination);
    memcpy(where + 6, &address, sizeof(address));
}

// Allocates executable memory close to `target` so that relocated relative
// displacements (rip-relative operands and rel32 branches) stay in range.
uint8_t* AllocateNear(const void* target, size_t size) {
    SYSTEM_INFO info = {};
    GetSystemInfo(&info);
    uintptr_t granularity = info.dwAllocationGranularity ? info.dwAllocationGranularity : 0x10000;
    uintptr_t base = reinterpret_cast<uintptr_t>(target);
    const uintptr_t kMaxDistance = 0x30000000ULL;  // 768 MB, well inside rel32 range
    for (uintptr_t delta = granularity; delta < kMaxDistance; delta += granularity) {
        for (int direction = -1; direction <= 1; direction += 2) {
            uintptr_t candidate;
            if (direction < 0) {
                if (delta > base) continue;
                candidate = base - delta;
            } else {
                candidate = base + delta;
            }
            void* memory = VirtualAlloc(reinterpret_cast<void*>(candidate), size,
                                        MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
            if (memory) return static_cast<uint8_t*>(memory);
        }
    }
    return static_cast<uint8_t*>(
        VirtualAlloc(nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
}

class ThreadFreezer {
   public:
    ThreadFreezer() {
        DWORD self = GetCurrentProcessId();
        DWORD selfThread = GetCurrentThreadId();
        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (snapshot == INVALID_HANDLE_VALUE) return;
        THREADENTRY32 entry = {};
        entry.dwSize = sizeof(entry);
        if (Thread32First(snapshot, &entry)) {
            do {
                if (entry.th32OwnerProcessID != self || entry.th32ThreadID == selfThread) continue;
                HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME, FALSE, entry.th32ThreadID);
                if (!thread) continue;
                if (SuspendThread(thread) != (DWORD)-1) {
                    threads_.push_back(thread);
                } else {
                    CloseHandle(thread);
                }
            } while (Thread32Next(snapshot, &entry));
        }
        CloseHandle(snapshot);
    }

    ~ThreadFreezer() {
        for (HANDLE thread : threads_) {
            ResumeThread(thread);
            CloseHandle(thread);
        }
    }

   private:
    std::vector<HANDLE> threads_;
};

HookEntry* Find(void* target) {
    for (auto& entry : g_hooks) {
        if (entry.target == target) return &entry;
    }
    return nullptr;
}

}  // namespace

namespace Hook {

void SetAllowThunkHooks(bool allow) {
    g_allowThunkHooks = allow;
}

const wchar_t* LastError() {
    return g_lastError;
}

void DescribeTarget(void* target, wchar_t* buffer, size_t bufferChars) {
    if (!buffer || bufferChars < 8) return;
    buffer[0] = 0;
    const uint8_t* code = static_cast<const uint8_t*>(target);
    wchar_t* out = buffer;
    for (int k = 0; k < 16; k++) {
        if (out + 4 >= buffer + bufferChars) break;
        swprintf_s(out, (size_t)(buffer + bufferChars - out), L"%02X ", code[k]);
        out += 3;
    }
}

bool Install(void* target, void* detour, void** trampolineOut) {
    g_lastError = L"";
    if (!target || !detour) HOOK_FAIL(L"bad arguments");

    // A function entry that is itself a relative jump is a linker/import thunk.
    // Patching it would redirect every caller of the shared thunk and is not
    // what we want, so refuse and let the caller try another symbol.
    if (!g_allowThunkHooks &&
        (static_cast<const uint8_t*>(target)[0] == 0xE9 ||
         static_cast<const uint8_t*>(target)[0] == 0xEB)) {
        HOOK_FAIL(L"entry is a jump thunk");
    }

    if (HookEntry* existing = Find(target)) {
        if (trampolineOut) *trampolineOut = existing->trampoline;
        return true;
    }

    HookEntry entry;
    entry.target = static_cast<uint8_t*>(target);
    entry.detour = static_cast<uint8_t*>(detour);

    // Decode whole instructions and record the possible patch boundaries.
    size_t offset = 0;
    std::vector<Decoded> instructions;
    while (offset < kPatchSize || instructions.size() < 32) {
        Decoded decoded;
        if (!DecodeOne(entry.target + offset, decoded) || decoded.length == 0) HOOK_FAIL(L"decode failed (prologue)");
        instructions.push_back(decoded);
        offset += decoded.length;
        if (offset >= kPatchSize) break;
        if (instructions.size() >= 16) break;
    }

    // Prefer the smallest patch: a 5-byte relative jump (still outside the
    // function body when the symbol points at a hotpatch thunk). Fall back to
    // the 14-byte absolute jump when the detour is out of range.
    int64_t detourDelta = reinterpret_cast<int64_t>(entry.detour) -
                          (reinterpret_cast<int64_t>(entry.target) + 5);
    bool shortJump = detourDelta <= INT32_MAX && detourDelta >= INT32_MIN;

    size_t wanted = shortJump ? 5 : kPatchSize;
    size_t patchLen = 0;
    for (const auto& decoded : instructions) {
        patchLen += decoded.length;
        if (patchLen >= wanted) break;
    }
    if (patchLen < wanted) HOOK_FAIL(L"patch region too small");
    if (patchLen > sizeof(entry.saved)) HOOK_FAIL(L"patch region too large");

    // Trim the instruction list to the chosen patch length.
    instructions.clear();
    size_t walk = 0;
    while (walk < patchLen) {
        Decoded decoded;
        if (!DecodeOne(entry.target + walk, decoded) || decoded.length == 0) HOOK_FAIL(L"decode failed (trim)");
        instructions.push_back(decoded);
        walk += decoded.length;
    }
    entry.savedLen = patchLen;
    memcpy(entry.saved, entry.target, entry.savedLen);

    // Trampoline: relocated prologue + absolute jump back.
    size_t trampolineSize = entry.savedLen + kPatchSize + 16;
    uint8_t* trampoline = AllocateNear(entry.target, trampolineSize);
    if (!trampoline) HOOK_FAIL(L"trampoline allocation failed");

    size_t srcOffset = 0;
    size_t dstOffset = 0;
    for (const auto& decoded : instructions) {
        memcpy(trampoline + dstOffset, entry.target + srcOffset, decoded.length);
        if (decoded.ripRelative) {
            int32_t displacement = 0;
            memcpy(&displacement, entry.target + srcOffset + decoded.dispOffset, sizeof(displacement));
            int64_t targetAddress = reinterpret_cast<int64_t>(entry.target) +
                                    (int64_t)srcOffset + (int64_t)decoded.dispOffset + 4 +
                                    (int64_t)displacement;
            int64_t trampolineAddress = reinterpret_cast<int64_t>(trampoline) +
                                        (int64_t)dstOffset + (int64_t)decoded.dispOffset + 4;
            int64_t delta = targetAddress - trampolineAddress;
            if (delta > INT32_MAX || delta < INT32_MIN) {
                VirtualFree(trampoline, 0, MEM_RELEASE);
                HOOK_FAIL(L"rip-relative out of range");
            }
            int32_t newDisplacement = (int32_t)delta;
            memcpy(trampoline + dstOffset + decoded.dispOffset, &newDisplacement,
                   sizeof(newDisplacement));
        }
        if (decoded.branch) {
            // Relocate relative branches (E8/E9/EB/Jcc) so the copied stub keeps
            // jumping where it originally jumped.
            int64_t original = 0;
            if (decoded.branchSize == 1) {
                int8_t small = 0;
                memcpy(&small, entry.target + srcOffset + decoded.branchOffset, sizeof(small));
                original = small;
            } else {
                int32_t wide = 0;
                memcpy(&wide, entry.target + srcOffset + decoded.branchOffset, sizeof(wide));
                original = wide;
            }
            int64_t targetAddress = reinterpret_cast<int64_t>(entry.target) +
                                    (int64_t)srcOffset + (int64_t)decoded.branchOffset +
                                    (int64_t)decoded.branchSize + original;
            int64_t trampolineAddress = reinterpret_cast<int64_t>(trampoline) +
                                        (int64_t)dstOffset + (int64_t)decoded.branchOffset +
                                        (int64_t)decoded.branchSize;
            int64_t delta = targetAddress - trampolineAddress;
            if (decoded.branchSize == 1) {
                if (delta > INT8_MAX || delta < INT8_MIN) {
                    VirtualFree(trampoline, 0, MEM_RELEASE);
                    HOOK_FAIL(L"rel8 branch out of range");
                }
                int8_t small = (int8_t)delta;
                memcpy(trampoline + dstOffset + decoded.branchOffset, &small, sizeof(small));
            } else {
                if (delta > INT32_MAX || delta < INT32_MIN) {
                    VirtualFree(trampoline, 0, MEM_RELEASE);
                    HOOK_FAIL(L"rel32 branch out of range");
                }
                int32_t wide = (int32_t)delta;
                memcpy(trampoline + dstOffset + decoded.branchOffset, &wide, sizeof(wide));
            }
        }
        srcOffset += decoded.length;
        dstOffset += decoded.length;
    }
    WriteAbsoluteJump(trampoline + dstOffset, entry.target + entry.savedLen);
    dstOffset += kPatchSize;

    // Apply the patch.
    uint8_t patch[32] = {};
    if (shortJump) {
        patch[0] = 0xE9;
        int32_t relative = (int32_t)detourDelta;
        memcpy(patch + 1, &relative, sizeof(relative));
    } else {
        WriteAbsoluteJump(patch, entry.detour);
    }
    for (size_t k = kPatchSize; k < entry.savedLen; k++) patch[k] = 0x90;  // NOP padding

    DWORD oldProtect = 0;
    if (!VirtualProtect(entry.target, entry.savedLen, PAGE_EXECUTE_READWRITE, &oldProtect)) {
        VirtualFree(trampoline, 0, MEM_RELEASE);
        HOOK_FAIL(L"VirtualProtect failed");
    }
    {
        ThreadFreezer freezer;
        memcpy(entry.target, patch, entry.savedLen);
    }
    DWORD ignored = 0;
    VirtualProtect(entry.target, entry.savedLen, oldProtect, &ignored);
    FlushInstructionCache(GetCurrentProcess(), entry.target, entry.savedLen);

    entry.trampoline = trampoline;
    g_hooks.push_back(entry);
    if (trampolineOut) *trampolineOut = trampoline;
    return true;
}

bool Remove(void* target) {
    for (size_t index = 0; index < g_hooks.size(); index++) {
        HookEntry& entry = g_hooks[index];
        if (entry.target != target) continue;
        DWORD oldProtect = 0;
        if (VirtualProtect(entry.target, entry.savedLen, PAGE_EXECUTE_READWRITE, &oldProtect)) {
            {
                ThreadFreezer freezer;
                memcpy(entry.target, entry.saved, entry.savedLen);
            }
            DWORD ignored = 0;
            VirtualProtect(entry.target, entry.savedLen, oldProtect, &ignored);
            FlushInstructionCache(GetCurrentProcess(), entry.target, entry.savedLen);
        }
        if (entry.trampoline) VirtualFree(entry.trampoline, 0, MEM_RELEASE);
        g_hooks.erase(g_hooks.begin() + (ptrdiff_t)index);
        return true;
    }
    return false;
}

bool DescribePlan(void* target, wchar_t* buffer, size_t bufferChars) {
    if (!target || !buffer || bufferChars < 64) return false;
    uint8_t* resolved = static_cast<uint8_t*>(target);
    size_t offset = 0;
    int instructions = 0;
    bool ripRelative = false;
    wchar_t tokens[128] = {};
    wchar_t* cursor = tokens;
    while (offset < kPatchSize) {
        Decoded decoded;
        if (!DecodeOne(resolved + offset, decoded) || decoded.length == 0) {
            swprintf_s(buffer, bufferChars, L"stub=%p decode-failed at +%zu", resolved, offset);
            return false;
        }
        if (decoded.branch) {
            // Relocatable, but note it in the plan for diagnostics.
        }
        if (decoded.ripRelative) ripRelative = true;
        if (cursor + 8 < tokens + ARRAYSIZE(tokens)) {
            swprintf_s(cursor, (size_t)(tokens + ARRAYSIZE(tokens) - cursor), L"%zu ",
                       decoded.length);
            cursor += wcslen(cursor);
        }
        instructions++;
        offset += decoded.length;
    }
    if (offset > 32) {
        swprintf_s(buffer, bufferChars, L"stub=%p region-too-large (%zu)", resolved, offset);
        return false;
    }
    wchar_t hex[192] = {};
    wchar_t* hexCursor = hex;
    for (size_t k = 0; k < offset && k < 16; k++) {
        swprintf_s(hexCursor, (size_t)(hex + ARRAYSIZE(hex) - hexCursor), L"%02X ", resolved[k]);
        hexCursor += 3;
    }
    swprintf_s(buffer, bufferChars, L"stub=%p len=%zu insn=%d rip=%d bytes=[%s] tokens=[%s]",
               resolved, offset, instructions, ripRelative ? 1 : 0, hex, tokens);
    return true;
}

void RemoveAll() {
    while (!g_hooks.empty()) {
        Remove(g_hooks.back().target);
    }
}

}  // namespace Hook
