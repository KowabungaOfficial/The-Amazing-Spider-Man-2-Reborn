// Knowing when a story cutscene plays (for "Lock FOV in cutscenes") and when a loading screen is up.
//
// GameLogic.dll's CutscenePlayer objects start playing in 0x10461370 and end in 0x104634a0; bit 3 of their data's flags
// (+0x88) marks a story cutscene, for which the game changes its music too (kMusicGameplayState_Cutscene), and one with
// a camera of its own (+0x24 and +0x28 are entities) shows the world through it, as the flights over the city that open a
// mission do: both count. Scenery animations that play during gameplay have neither. An object is forgotten when it is
// destroyed (0x10460d30).
// The loading screen (HUDLoadingScreen, events 0x104ac100, destructor 0x104aaad0) is up while its state is 2 (a load
// starts), 3 (loading, and "Press ... To Begin") or 4 (closing).
//
// The hand-over from a flight over the city to play: 0x1034d270 moves Spider-Man towards the camera's place for a few
// seconds, by a share (+0x178, falling with time) of the distance on every frame, whatever the frame's length. At 120 FPS
// he went twice as far as at 60, came down on a roof instead of the street below, and mission 2 waited for ever (its
// web-swing lesson starts in the street). Each step is now scaled to the frame's length, 60 FPS and below as in the game.
#include "engine_ui.h"
#include "MinHook.h"
using namespace eui;
void PhysCutEnd();

static bool Readable(const void* p, size_t n) {
    MEMORY_BASIC_INFORMATION mbi;
    if (!p || !VirtualQuery(p, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT) return false;
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    return (const uint8_t*)p + n <= (const uint8_t*)mbi.BaseAddress + mbi.RegionSize;
}

static const int kMax = 16;
static void* volatile s_playing[kMax];
static volatile LONG s_active = 0;
static bool Add(void* o) {
    for (auto& s : s_playing) if (s == o) return false;
    for (auto& s : s_playing) if (!InterlockedCompareExchangePointer((void* volatile*)&s, o, nullptr)) { InterlockedIncrement(&s_active); return true; }
    return false;
}
static bool Remove(void* o) {
    for (auto& s : s_playing) if (s == o && InterlockedCompareExchangePointer((void* volatile*)&s, nullptr, o) == o) { InterlockedDecrement(&s_active); return true; }
    return false;
}

typedef void (__fastcall* Plain_t)(uint8_t* self);
typedef int  (__fastcall* Event_t)(uint8_t* self, void*, uint32_t ev, void* data);
typedef void* (__fastcall* Dtor_t)(uint8_t* self, void*, int flags);
extern "C" { void* g_cutStart; void* g_cutStop; void AsmrCutStart(); void AsmrCutStop(); void __cdecl AsmrOnCut(uint8_t* self, int start); }
// both take the object in ecx, and may take more in registers or on the stack: seen and passed on as they are
__asm__(".intel_syntax noprefix\n.text\n"
        ".globl _AsmrCutStart\n_AsmrCutStart:\n pushad\n push 1\n push ecx\n call _AsmrOnCut\n add esp, 8\n popad\n jmp dword ptr [_g_cutStart]\n"
        ".globl _AsmrCutStop\n_AsmrCutStop:\n pushad\n push 0\n push ecx\n call _AsmrOnCut\n add esp, 8\n popad\n jmp dword ptr [_g_cutStop]\n"
        ".att_syntax prefix\n");
extern "C" void __cdecl AsmrOnCut(uint8_t* self, int start) {
    uint32_t fl = *(uint32_t*)(self + 0x88);
    bool cam = *(int*)(self + 0x24) != -1 && *(int*)(self + 0x28) != -1;    // it has a camera of its own
    bool story = (fl & 8) || cam;
    bool changed = start ? story && Add(self) : Remove(self);
    static int n = 0;
    if (g_cfg.dbgCutsceneProbe && ++n <= 400) Log("Cutscene player %p %s, flags %08X %08X%s", self, start ? "starts" : "ends", fl, *(uint32_t*)(self + 0x13c), cam ? ", own camera" : "");
    if (!start && g_cfg.dbgRemote) PhysCutEnd();
    static int logs = 0;
    if (changed && ++logs <= 100) Log(start ? "Story cutscene starts" : s_active ? "Story cutscene ends (another goes on)" : "Story cutscene ends");
}
static Dtor_t o_CutDtor, o_LsDtor;
static Event_t o_LsEvent;
static void* __fastcall Hk_CutDtor(uint8_t* self, void* edx, int flags) { Remove(self); return o_CutDtor(self, edx, flags); }

static Plain_t o_HandOver;
static void __fastcall Hk_HandOver(uint8_t* self) {
    typedef void(__cdecl* Get_t)(int, int, void*, void*, void*, float*);
    typedef void(__cdecl* Move_t)(int, int, void*, void*, const float*);
    const int me = (int)0x80000001;                        // the engine's name for the object whose turn it is
    float a[3] = {}, b[3] = {}, w = *(float*)(self + 0x178), rate = *(float*)GL(0x1059bf84);
    ((Get_t)Fn(kUi, 0x38))(me, 0, nullptr, nullptr, nullptr, a);
    o_HandOver(self);
    float k = rate > 0.f ? (w - *(float*)(self + 0x178)) / rate * 60.f : 1.f;
    if (!(k > 0.f && k < 0.99f)) return;
    ((Get_t)Fn(kUi, 0x38))(me, 0, nullptr, nullptr, nullptr, b);
    for (int i = 0; i < 3; ++i) b[i] = a[i] + (b[i] - a[i]) * k;
    ((Move_t)Fn(kUi, 0xd8))(me, 0, nullptr, nullptr, b);
}

static uint8_t* volatile s_ls = nullptr;
static int __fastcall Hk_LsEvent(uint8_t* self, void* edx, uint32_t ev, void* data) { s_ls = self; return o_LsEvent(self, edx, ev, data); }
static void* __fastcall Hk_LsDtor(uint8_t* self, void* edx, int flags) { if (s_ls == self) s_ls = nullptr; return o_LsDtor(self, edx, flags); }

void CutsceneInstall(HMODULE gameLogic) {
    if (!gl || !gameLogic) return;
    static bool once = false; if (once) return; once = true;
    auto at = [](uint32_t vt, uint32_t slot, uint32_t fn) { return *(uint32_t*)(GL(vt) + slot * 4) == (uint32_t)(uintptr_t)GL(fn); };
    bool cut = at(0x10594688, 0, 0x10460d30) && at(0x10594688, 7, 0x10465290) &&
               CodeHook(GL(0x10461370), (void*)&AsmrCutStart, &g_cutStart, "cutscene start") &&
               CodeHook(GL(0x104634a0), (void*)&AsmrCutStop, &g_cutStop, "cutscene end") &&
               CodeHook(GL(0x10460d30), (void*)&Hk_CutDtor, (void**)&o_CutDtor, "cutscene player end");
    bool ls = at(0x10595920, 0, 0x104aaad0) && at(0x10595920, 7, 0x104ac100) &&
              CodeHook(GL(0x104ac100), (void*)&Hk_LsEvent, (void**)&o_LsEvent, "loading screen events") &&
              CodeHook(GL(0x104aaad0), (void*)&Hk_LsDtor, (void**)&o_LsDtor, "loading screen end");
    static const uint8_t kHand[] = {0x83, 0xec, 0x28, 0x56, 0x8d, 0x44, 0x24, 0x20};
    if (memcmp(GL(0x1034d270), kHand, sizeof kHand) || !CodeHook(GL(0x1034d270), (void*)&Hk_HandOver, (void**)&o_HandOver, "cutscene hand-over")) Log("The hand-over after flights is left as it is");
    Log("Cutscene detection %s, loading screen detection %s", cut ? "ready" : "not available", ls ? "ready" : "not available");
}

bool LoadingScreenUp() {
    uint8_t* o = s_ls;
    if (!o || !Readable(o, 0x40) || *(uint32_t*)o != (uint32_t)(uintptr_t)GL(0x10595920)) return false;
    const uint8_t* p = o[0xe] == 1 ? o + 0x10 : *(uint8_t**)(o + 0x10) + o[0xf] * 12;
    return Readable(p, 4) && p[1] >= 2 && p[1] <= 5;    // 5: it fades out
}

void CutsceneFrame() {
    if (!g_cfg.dbgCutsceneProbe) return;
    static int was = -1; int st = -1;
    if (uint8_t* o = s_ls; o && Readable(o, 0x40) && *(uint32_t*)o == (uint32_t)(uintptr_t)GL(0x10595920)) { const uint8_t* p = o[0xe] == 1 ? o + 0x10 : *(uint8_t**)(o + 0x10) + o[0xf] * 12; if (Readable(p, 4)) st = p[1]; }
    if (st != was) { was = st; Log("Loading screen state %d", st); }
}
bool CutsceneActive() { return s_active > 0; }
