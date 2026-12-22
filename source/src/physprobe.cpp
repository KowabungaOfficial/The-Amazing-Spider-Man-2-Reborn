// Debug only: every call GameLogic makes through the engine's physics interface, for a while (remote: "phys <ms>", or
// "phys <ms> cut" from the end of the next cutscene), to ASM2Reborn\phys.txt: frame, time, offset in the table, caller, arguments.
#include "engine_ui.h"
#include <stdio.h>
#include <vector>
using namespace eui;
static const int kN = 144;
extern "C" { void* g_physOrig[kN]; void __cdecl AsmrPhys(int idx, uint32_t* esp); }
static uint8_t* s_thunks = nullptr;
static volatile DWORD s_until = 0; static volatile bool s_armed = false; static DWORD s_len = 0;
struct Rec { double t; int idx; uint32_t ret, a[6]; float f[3], g[3]; bool hf, hg; float dt; };
static std::vector<Rec> s_recs; static CRITICAL_SECTION s_c;
static bool Rd(uint32_t p, float* f) { SIZE_T g = 0; return p > 0x10000 && ReadProcessMemory(GetCurrentProcess(), (void*)(uintptr_t)p, f, 12, &g) && g == 12; }
void __cdecl AsmrPhys(int idx, uint32_t* sp) {
    if (!s_until || (int)(s_until - GetTickCount()) < 0) return;
    int off = idx * 4;
    if (sp[1] != 0x80000001 || !(off == 0x108 || off == 0xb0 || off == 0xa0 || off == 0xa8 || off == 0x64 || off == 0xf4 || off == 0xfc || off == 0x100 || off == 0x104 || off == 0x110 || off == 0xe4 || off == 0xf0)) return;
    if (off == 0x108 && (sp[0] - (uint32_t)(uintptr_t)gl) < 0x300000 ) return;
    Rec r = {}; LARGE_INTEGER q, f; QueryPerformanceCounter(&q); QueryPerformanceFrequency(&f); r.t = (double)q.QuadPart / f.QuadPart;
    r.idx = idx; r.ret = sp[0] - (uint32_t)(uintptr_t)gl + 0x10000000;
    for (int i = 0; i < 6; ++i) r.a[i] = sp[1 + i];
    r.hf = Rd(r.a[2], r.f); r.hg = Rd(r.a[3], r.g); r.dt = *(volatile float*)0xce017c;
    EnterCriticalSection(&s_c); if (s_recs.size() < 60000) s_recs.push_back(r); LeaveCriticalSection(&s_c);
}
static void Install() {
    if (s_thunks || !gl) return;
    InitializeCriticalSection(&s_c);
    s_thunks = (uint8_t*)VirtualAlloc(nullptr, kN * 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    uint32_t* tab = *(uint32_t**)GL(0x105f75a8);
    DWORD old; VirtualProtect(tab, kN * 4, PAGE_READWRITE, &old);
    for (int i = 0; i < kN; ++i) {
        if (tab[i] < 0x401000 || tab[i] > 0x8f0000) continue;
        g_physOrig[i] = (void*)(uintptr_t)tab[i];
        uint8_t* p = s_thunks + i * 32; int n = 0;
        p[n++] = 0x60;                                                        // pushad
        p[n++] = 0x8d; p[n++] = 0x44; p[n++] = 0x24; p[n++] = 0x20;           // lea eax,[esp+0x20]
        p[n++] = 0x50;                                                        // push eax
        p[n++] = 0x68; *(int*)(p + n) = i; n += 4;                            // push i
        p[n++] = 0xe8; *(int32_t*)(p + n) = (int32_t)((uint8_t*)&AsmrPhys - (p + n + 4)); n += 4;
        p[n++] = 0x83; p[n++] = 0xc4; p[n++] = 8;                             // add esp,8
        p[n++] = 0x61;                                                        // popad
        p[n++] = 0xe9; *(int32_t*)(p + n) = (int32_t)((uint8_t*)g_physOrig[i] - (p + n + 4)); n += 4;
        tab[i] = (uint32_t)(uintptr_t)p;
    }
    Log("Physics probe installed");
}
// The player's place and speed, once per logic tick.
void PhysTick() {
    if (!s_until || (int)(s_until - GetTickCount()) < 0 || !g_physOrig[0x10c / 4]) return;
    Rec r = {}; LARGE_INTEGER q, f; QueryPerformanceCounter(&q); QueryPerformanceFrequency(&f); r.t = (double)q.QuadPart / f.QuadPart;
    r.idx = 0xfff; r.hf = r.hg = true;
    typedef void(__cdecl * Get)(uint32_t, int, float*);
    uint32_t player = *(uint32_t*)GL(0x106f3d3c); if (player == ~0u) return;
    memcpy(r.f, GL(0x106f3e00), 12); ((Get)g_physOrig[0x10c / 4])(player, 0, r.g); r.dt = *(volatile float*)0xce017c;
    EnterCriticalSection(&s_c); if (s_recs.size() < 60000) s_recs.push_back(r); LeaveCriticalSection(&s_c);
}
void PhysProbe(int ms, bool cut) { Install(); s_len = ms; if (cut) s_armed = true; else s_until = GetTickCount() + ms; }
void PhysCutEnd() { if (s_armed) { s_armed = false; s_until = GetTickCount() + s_len; } }
void PhysWrite() {
    FILE* f = _wfopen((g_modDir + L"phys.txt").c_str(), L"wb"); if (!f) return;
    EnterCriticalSection(&s_c);
    double t0 = s_recs.empty() ? 0 : s_recs[0].t;
    for (auto& r : s_recs) {
        fprintf(f, "%.4f dt %.4f +%03x from %08x  %x %x %x %x %x %x", r.t - t0, r.dt, r.idx * 4, r.ret, r.a[0], r.a[1], r.a[2], r.a[3], r.a[4], r.a[5]);
        if (r.hf) fprintf(f, "  2:(%.3f %.3f %.3f)", r.f[0], r.f[1], r.f[2]);
        if (r.hg) fprintf(f, "  3:(%.3f %.3f %.3f)", r.g[0], r.g[1], r.g[2]);
        fprintf(f, "\n");
    }
    s_recs.clear(); LeaveCriticalSection(&s_c); fclose(f);
}
