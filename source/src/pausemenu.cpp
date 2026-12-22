// Pause menu: QUIT GAME below QUIT, on the UTILITIES page of the phone menu (HUDUtilitiesMenu).
//
// The game builds that list while it runs: it copies its first row as often as the menu's data says (four: RESUME,
// SETTINGS, RESTART, QUIT) and then asks for each row's words by number, tells the menu which row is chosen, and tells
// it when the row is accepted. The mod has it build one row more, gives the fifth its words, and does for it what the
// main menu's QUIT GAME does: the game's own "Are you sure you want to quit?" box (QuitGameManager).
#include "engine_ui.h"
#include "MinHook.h"
using namespace eui;

typedef void (__fastcall* Setup_t)(uint8_t* self, void*);
typedef int  (__fastcall* Event_t)(uint8_t* self, void*, uint32_t ev, void* data);
static Setup_t o_Setup;
static Event_t o_Event;
static uint8_t* s_pause = nullptr;
static bool s_sel = false;                 // QUIT GAME is the chosen row
static const int kRow = 4;

static void __fastcall Hk_Setup(uint8_t* self, void* edx) {
    // the menu's data: the number of rows at +0x12 (+0x10 a list: offset, count, stride)
    uint8_t* cfg = *(uint8_t**)(self + 0x1c);
    uint16_t* n = cfg ? (uint16_t*)(cfg + 0x12) : nullptr;
    bool ours = n && *n == kRow;
    DWORD old = 0;
    if (ours && VirtualProtect(n, 2, PAGE_READWRITE, &old)) *n = kRow + 1; else ours = false;
    o_Setup(self, edx);
    if (ours) { *n = kRow; VirtualProtect(n, 2, old, &old); }
    s_pause = ours ? self : nullptr;
    s_sel = false;
    Log(ours ? "Pause menu: QUIT GAME row added" : "Pause menu: its list is not the known one; no QUIT GAME row");
}

static int __fastcall Hk_Event(uint8_t* self, void* edx, uint32_t ev, void* data) {
    if (self != s_pause) return o_Event(self, edx, ev, data);
    if (ev == 0x3944711c && data && ((int*)data)[1] == kRow) {           // the words of a row: {entity, row}
        uint8_t* cfg = *(uint8_t**)(self + 0x1c);
        int e = ((int*)data)[0];
        int part = Part(e, *(uint32_t*)(cfg + *(uint16_t*)(cfg + 0xc) + 0x3c));
        Words(e, part, Str("ASMR_QUIT_GAME"));
        if (!s_sel) Play(e, part, Anim(e, part, 0x375df838));            // the plain look the other rows have
        return 1;
    }
    if (ev == 0x25990bcf && data) {                                      // the chosen row: [2]
        int d[8]; memcpy(d, data, 12);
        s_sel = d[2] == kRow;
        if (s_sel) { ((int*)data)[2] = kRow - 1; int r = o_Event(self, edx, ev, data); ((int*)data)[2] = kRow; return r; }
    }
    if (ev == 0x705598e1) s_sel = false;                                 // the page opens
    if (ev == 0x7c40fc59 && s_sel) {                                     // the row is accepted
        Log("Pause menu: QUIT GAME");
        Send(GetUi(0x14fac293, 0x101), 0x87f99e29, nullptr);
        return 1;
    }
    return o_Event(self, edx, ev, data);
}

void PauseMenuInstall(HMODULE gameLogic) {
    if (!gl || !gameLogic) return;
    static bool once = false; if (once) return; once = true;
    if (!Expect(0x102232b0, "83 EC") && !Expect(0x102232b0, "55 8B EC")) Log("Pause menu: set-up starts with %02X %02X %02X", GL(0x102232b0)[0], GL(0x102232b0)[1], GL(0x102232b0)[2]);
    bool known = *(uint32_t*)(GL(0x10588fcc) + 8) == (uint32_t)(uintptr_t)GL(0x102232b0) && *(uint32_t*)(GL(0x10588fcc) + 0x1c) == (uint32_t)(uintptr_t)GL(0x10223f60);
    if (!known) { Log("Pause menu: this GameLogic.dll is not the known version; no QUIT GAME row"); return; }
    bool ok = CodeHook(GL(0x102232b0), (void*)&Hk_Setup, (void**)&o_Setup, "pause menu set-up") &&
              CodeHook(GL(0x10223f60), (void*)&Hk_Event, (void**)&o_Event, "pause menu events");
    Log(ok ? "Pause menu: ready for QUIT GAME below QUIT" : "Pause menu: hooking failed");
}
