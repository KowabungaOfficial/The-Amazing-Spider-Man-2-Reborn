// Debug only: who writes to an address (a hardware watch on every thread of the game). Remote: "watch <hex address> <ms>",
// "watchbody <hex offset> <ms>" (the player's body object), "watchnode <hex offset> <ms>" (the node the body moves). To ASM2Reborn\watch.txt.
#include "engine_ui.h"
#include <tlhelp32.h>
#include <stdio.h>
#include <vector>
using namespace eui;
struct Hit { uint32_t eip; double t; float v[3]; uint32_t st[14]; };
static Hit s_hits[4000]; static volatile LONG s_n = 0; static uint32_t s_addr = 0; static void* s_veh = nullptr;
static bool Code(uint32_t p) { uint32_t g = (uint32_t)(uintptr_t)gl; return (p > 0x401000 && p < 0x7c8000) || (p > g + 0x1000 && p < g + 0x592000); }
static LONG CALLBACK Veh(EXCEPTION_POINTERS* e) {
    if (e->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP || !(e->ContextRecord->Dr6 & 1)) return EXCEPTION_CONTINUE_SEARCH;
    LONG n = InterlockedIncrement(&s_n) - 1;
    if (n < 4000) {
        Hit& h = s_hits[n]; h.eip = e->ContextRecord->Eip; memcpy(h.v, (void*)(uintptr_t)s_addr, 12);
        LARGE_INTEGER q, f; QueryPerformanceCounter(&q); QueryPerformanceFrequency(&f); h.t = (double)q.QuadPart / f.QuadPart;
        uint32_t sp[400] = {}; int k = 0; { SIZE_T got = 0; uint32_t top = (uint32_t)(uintptr_t)((NT_TIB*)NtCurrentTeb())->StackBase, esp = e->ContextRecord->Esp; ReadProcessMemory(GetCurrentProcess(), (void*)(uintptr_t)esp, sp, top > esp && top - esp < sizeof sp ? top - esp : sizeof sp, &got); }
        for (int i = 0; i < 400 && k < 14; ++i) { uint32_t p = sp[i]; if (Code(p) && (*(uint8_t*)(uintptr_t)(p - 5) == 0xe8 || *(uint8_t*)(uintptr_t)(p - 2) == 0xff || *(uint8_t*)(uintptr_t)(p - 3) == 0xff || *(uint8_t*)(uintptr_t)(p - 6) == 0xff)) h.st[k++] = p; }
        while (k < 14) h.st[k++] = 0;
    }
    e->ContextRecord->Dr6 = 0;
    return EXCEPTION_CONTINUE_EXECUTION;
}
static void Arm(uint32_t addr) {
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0); THREADENTRY32 te = {sizeof te};
    if (Thread32First(s, &te)) do {
        if (te.th32OwnerProcessID != GetCurrentProcessId() || te.th32ThreadID == GetCurrentThreadId()) continue;
        HANDLE t = OpenThread(THREAD_GET_CONTEXT | THREAD_SET_CONTEXT | THREAD_SUSPEND_RESUME, FALSE, te.th32ThreadID); if (!t) continue;
        SuspendThread(t);
        CONTEXT c = {}; c.ContextFlags = CONTEXT_DEBUG_REGISTERS;
        if (GetThreadContext(t, &c)) { c.Dr0 = addr; c.Dr6 = 0; c.Dr7 = addr ? (1u | (1u << 16) | (3u << 18)) : 0; SetThreadContext(t, &c); }
        ResumeThread(t); CloseHandle(t);
    } while (Thread32Next(s, &te));
    CloseHandle(s);
}
uint32_t PlayerBody() {
    uint32_t player = *(uint32_t*)GL(0x106f3d3c); if (player == ~0u) return 0;
    typedef uint32_t(__stdcall * Node)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
    typedef uint32_t(__fastcall * Part)(uint32_t, uint32_t, uint32_t);
    uint32_t n = ((Node)0x403030)(player, 0, 0, 0x109, 0, 0);
    if (!n || !(*(uint8_t*)(uintptr_t)(n + 8) & 8)) return 0;
    return ((Part)0x404bf0)(n + 8, 0, 8);
}
void WatchFor(uint32_t addr, int ms) {
    if (!s_veh) s_veh = AddVectoredExceptionHandler(1, Veh);
    s_n = 0; s_addr = addr; Arm(addr); Sleep(ms); Arm(0);
    LONG n = s_n < 4000 ? s_n : 4000; uint32_t g = (uint32_t)(uintptr_t)gl;
    FILE* f = _wfopen((g_modDir + L"watch.txt").c_str(), L"ab"); if (!f) return;
    fprintf(f, "== %08x, %ld writes\n", addr, n);
    auto rel = [&](uint32_t p) { return p >= g && p < g + 0x800000 ? p - g + 0x10000000 : p; };
    for (int i = 0; i < n; ++i) {
        Hit& h = s_hits[i];
        fprintf(f, "%.4f eip %08x (%.3f %.3f %.3f) <", h.t - s_hits[0].t, rel(h.eip), h.v[0], h.v[1], h.v[2]);
        for (uint32_t p : h.st) if (p) fprintf(f, " %x", rel(p));
        fprintf(f, "\n");
    }
    fclose(f);
}
void WatchBody(uint32_t off, bool node, int ms) {
    uint32_t b = PlayerBody(); if (!b) return;
    if (node) b = *(uint32_t*)(uintptr_t)(b + 0x9c);
    if (b) WatchFor(b + off, ms);
}
