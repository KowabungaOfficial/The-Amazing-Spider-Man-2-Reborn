// The question about a new version on the main menu (1.12), in the game's own box:
//
//          UPDATE AVAILABLE
//           (1.12 -> 1.13)
//   Would you like to download and install the latest update?
//        YES      NO
//     NEVER SHOW AGAIN
//
// The box (GameLogic: HUDDialogBox, one for the whole game) is asked with 0x104a7240: 13 values, {who asks, a number of the asker's,
// title, text, first button, second button or -1, the one chosen first, 1 when it can't be cancelled, ...}. Its parts hang from +0x13c:
// title and text (+0x140: parts +0x14c, +0x150), one button (+0x144: words +0x154, brush +0x158) or two (+0x148: words +0x164 / +0x168,
// brushes +0x16c / +0x170, each with an animation for chosen and not chosen, +0x174 to +0x190). Chosen button +0x1a0, input cool-down
// +0x1a8, the questions waiting +0x20 / +0x24 (0x34 bytes each), the one shown +0x19c. 0x104a81a0 shows the next question,
// 0x104a7910 sets its words, 0x104a7bf0 takes keys and pad, 0x104a8f80 the mouse (event 0xa8). The answer comes back to who asked as
// event 0x5a923663 {0 the first button, 1 the second, 2 cancelled; the asker's number}.
// The third button is a copy of the single one, made when the box is set up, a row below the two. While it is chosen the two are unlit;
// accepting it goes through the box's own accept.
//
// YES closes the box; a second one shows the download with CANCEL as its button. When the files are in place the game starts again;
// when something went wrong, the box says what, and that nothing was changed.
#include "engine_ui.h"
#include "MinHook.h"
#include <algorithm>
using namespace eui;

template<class T> static T& B(uint8_t* b, uint32_t off) { return *(T*)(b + off); }
static const int kBoxId = 0x41534d33;
static const int kCancel = 0x5a;                         // the box's own action for going back

enum { K_NONE, K_ASK, K_LOAD, K_FAIL };
static int   s_kind = K_NONE;                            // which of the updater's boxes is up, or on its way
static uint8_t* s_b = nullptr;                           // the game's box
static bool  s_worded = false;                           // it has set its words: ours can go on top
static int   s_third = -1, s_tText, s_tMark, s_tTextOn, s_tTextOff, s_tMarkAnim;
static bool  s_never = false;                            // NEVER SHOW AGAIN is chosen
static int   s_hover = -2;
static bool  s_asked = false;                            // once each start
static int   s_openNext = K_NONE;                        // a box to open, from s_openAt on
static DWORD s_openAt = 0, s_idleSince = 0, s_readyAt = 0;
static int   s_percentShown = -1;
static const float kRowDown = 0.93f;                      // the height of a row of buttons

static const wchar_t* Wide(const char* s, wchar_t* out, int n) { int i = 0; for (; s[i] && i < n - 1; ++i) out[i] = (wchar_t)(uint8_t)s[i]; out[i] = 0; return out; }
static void Alpha(int e, float a) { if (e != -1) ((void(__cdecl*)(int, int, float))Fn(kGfx, 0x68))(e, 0, a); }
static bool Current(uint8_t* b) {                        // the question shown is the updater's
    uint32_t i = B<uint32_t>(b, 0x19c), n = B<uint32_t>(b, 0x20); uint8_t* list = B<uint8_t*>(b, 0x24);
    return s_kind != K_NONE && list && i < n && *(int*)(list + i * 0x34 + 4) == kBoxId;
}

// ------------------------------------------------------------------ the words
static void Title(const wchar_t* t) { SetWide(B<int>(s_b, 0x140), B<int>(s_b, 0x14c), t); }
static void Body(const wchar_t* t) { SetWide(B<int>(s_b, 0x140), B<int>(s_b, 0x150), t); }
static void OneButton(const wchar_t* t) { SetWide(B<int>(s_b, 0x144), B<int>(s_b, 0x154), t); }
static void LoadText() {
    wchar_t v[24], t[200];
    int p = UpdatePercent();
    if (p >= 100) _snwprintf(t, 200, Str("ASMR_UPD_INSTALLING"), Wide(UpdateNewVersion(), v, 24));
    else _snwprintf(t, 200, Str("ASMR_UPD_LOADING"), Wide(UpdateNewVersion(), v, 24), p);
    t[199] = 0;
    s_percentShown = p;
    Body(t);
}
static void FailText() {
    wchar_t t[300];
    UpdateError e = UpdateFailure();
    _snwprintf(t, 300, L"%ls\n%ls", Str(e == UPE_CANCEL ? "ASMR_UPD_CANCELLED" : e == UPE_BAD ? "ASMR_UPD_BAD" : e == UPE_WRITE ? "ASMR_UPD_WRITE" : "ASMR_UPD_NET"), Str("ASMR_UPD_NOTHING"));
    t[299] = 0;
    Title(Str("ASMR_UPD_FAIL")); Body(t); OneButton(Str("ASMR_UPD_OK"));
}
static void SetWords() {
    if (s_kind == K_ASK) {
        wchar_t a[24], b[24], t[120];                    // (the game's font has no arrow of its own)
        _snwprintf(t, 120, L"%ls\n(%ls -> %ls)", Str("ASMR_UPD_TITLE"), Wide(UpdateThisVersion(), a, 24), Wide(UpdateNewVersion(), b, 24));   // (two lines: one is too narrow)
        t[119] = 0;
        Title(t); Body(Str("ASMR_UPD_ASK"));
        Words(s_third, s_tText, Str("ASMR_UPD_NEVER"));
    } else if (s_kind == K_LOAD) { Title(Str("ASMR_UPD_LOADTITLE")); LoadText(); OneButton(Str("ASMR_UPD_CANCEL")); }
    else if (s_kind == K_FAIL) FailText();
}
// from saves.cpp, which has the hook on the box's words (0x104a7910); true when the question was the updater's
bool UpdateBoxWords(uint8_t* b) {
    if (b != s_b || !Current(b)) return false;
    s_worded = true;
    SetWords();
    return true;
}

// ------------------------------------------------------------------ the three buttons
static void LightTwo(uint8_t* b, int which, bool on) {   // YES (0) or NO (1), as the box does it (0x104a7e4a, 0x104a7f0f)
    int e = B<int>(b, 0x148);
    if (which == 0) { Play(e, B<int>(b, 0x16c), B<int>(b, on ? 0x174 : 0x178)); Play(e, B<int>(b, 0x164), B<int>(b, on ? 0x184 : 0x188)); }
    else            { Play(e, B<int>(b, 0x170), B<int>(b, on ? 0x17c : 0x180)); Play(e, B<int>(b, 0x168), B<int>(b, on ? 0x18c : 0x190)); }
}
static void LightNever(bool on) {
    SetVis(s_third, s_tMark, on);                        // (the single button is always the chosen one: its brush has no animation for off)
    Play(s_third, s_tText, on ? s_tTextOn : s_tTextOff);
}
static void MoveSound(uint8_t* b) { uint8_t* set = B<uint8_t*>(b, 0x104); if (set) Sound(*(uint32_t*)(set + 0x10)); }
// to NEVER SHOW AGAIN, or back to YES (0) or NO (1)
static void Choose(uint8_t* b, bool never, int which) {
    if (never == s_never && (never || B<int>(b, 0x1a0) == which)) return;
    if (never) { LightTwo(b, B<int>(b, 0x1a0), false); LightNever(true); }
    else { if (s_never) LightNever(false); else LightTwo(b, B<int>(b, 0x1a0), false); B<int>(b, 0x1a0) = which; LightTwo(b, which, true); }
    s_never = never;
    MoveSound(b);
    B<float>(b, 0x1a8) = kCool;
}

static void PutThirdAway();
typedef void (__fastcall* Plain_t)(uint8_t* b);
typedef void (__fastcall* State_t)(uint8_t* b, void* edx, int arg);
typedef int  (__fastcall* Event_t)(uint8_t* b, void* edx, uint32_t ev, void* data);
static Plain_t o_Setup, o_Next;
static State_t o_Choose;
static Event_t o_Event;

static void __fastcall Hk_Setup(uint8_t* b) {
    o_Setup(b);
    s_b = b; s_third = -1; s_worded = false;
    int one = B<int>(b, 0x144), parent = one == -1 ? -1 : ParentOf(one);
    if (parent == -1 || (s_third = Clone(one)) == -1) { Log("Question box: no third button (%08x below %08x)", one, parent); s_third = -1; return; }
    Attach(parent, s_third, ParentBone(one));
    static const float zero[4] = {};
    SetPos(s_third, zero);
    Register(s_third);
    s_tText = Part(s_third, 0xb2b82ecb); s_tMark = Part(s_third, 0x3cf60f82);
    s_tTextOn = Anim(s_third, s_tText, 0x0b1be9cf); s_tTextOff = Anim(s_third, s_tText, 0x30799461);
    s_tMarkAnim = Anim(s_third, s_tMark, 0x18001235);
    Log("Question box: third button %08x (parts %d %d, animations %d %d %d)", s_third, s_tText, s_tMark, s_tTextOn, s_tTextOff, s_tMarkAnim);
    PutThirdAway();
    Show(s_third, false);
}

// The box's parts all hang at its own middle, their places are in their models: the copy is where the single button is, in the row of YES
// and NO, and goes one row down from there.
// For every other question it goes out of the picture as well: the box shows all that hangs from it once more while it opens.
static void PutThirdAway() { static const float at[4] = {0, 0, -100.f, 0}; SetPos(s_third, at); }
static void PlaceThird() { float at[4] = {0, 0, -kRowDown, 0}; if (g_cfg.dbgBoxDown != 0.f) at[2] = -g_cfg.dbgBoxDown; SetPos(s_third, at); }

// 0x104a81a0: the next question comes up, with everything that hangs from the box; what isn't used is hidden again
static void __fastcall Hk_Next(uint8_t* b) {
    o_Next(b);
    if (b != s_b || s_third == -1) return;
    bool ask = Current(b) && s_kind == K_ASK;
    if (ask) {
        PlaceThird();
        Play(s_third, s_tMark, s_tMarkAnim);
        s_never = false; LightNever(false);
    } else PutThirdAway();
    Show(s_third, ask);
}

// a box of the updater is up: the download's progress (the main menu's list does not run then)
static void Progress() {
    if (s_kind == K_ASK && g_cfg.dbgBoxDown != 0.f && s_third != -1) PlaceThird();     // debug: finding the place
    if (s_kind != K_LOAD || !s_worded) return;
    UpdateStatus st = UpdateState(); DWORD now = GetTickCount();
    if (st == UPD_READY) {
        if (!s_readyAt) {
            wchar_t v[24], t[200];
            _snwprintf(t, 200, Str("ASMR_UPD_RESTART"), Wide(UpdateNewVersion(), v, 24)); t[199] = 0;
            Body(t); OneButton(Str("ASMR_UPD_OK"));
            s_readyAt = now | 1;
        } else if (now - s_readyAt > 1500) RestartGame();
    } else if (st == UPD_FAILED) { s_kind = K_FAIL; FailText(); }
    else if (UpdatePercent() != s_percentShown) LoadText();
}

static void __fastcall Hk_Choose(uint8_t* b, void* edx, int arg) {
    if (b == s_b && Current(b)) Progress();
    if (b != s_b || s_kind != K_ASK || !Current(b) || s_third == -1) { o_Choose(b, edx, arg); return; }
    bool accept = Pressed(kAccept, 4), cancel = Pressed(kCancel, 4);
    if (B<float>(b, 0x1a8) - Dt() <= 0.f && !accept && !cancel) {
        float x = Axis(kAxisH), y = Axis(kAxisV);
        if (!s_never && (y > kStick || (x > kStick && B<int>(b, 0x1a0) == 1))) Choose(b, true, 0);      // down from YES / NO, right from NO
        else if (s_never && y < -kStick) Choose(b, false, B<int>(b, 0x1a0));                             // up: back to where it was
        else if (s_never && x < -kStick) Choose(b, false, 1);                                            // left: NO
    }
    if (!s_never) { o_Choose(b, edx, arg); return; }
    // NEVER SHOW AGAIN: the box's own accept and cancel, but not its left and right, which it leaves out without a second button
    int* second = (int*)(B<uint8_t*>(b, 0x24) + B<uint32_t>(b, 0x19c) * 0x34 + 0x14), keep = *second;
    *second = -1;
    o_Choose(b, edx, arg);
    *second = keep;
}

// Whether the pointer (0 to 1 over the window) is on the third button's row. The game only finds a part under the mouse that is drawn, and
// the brush is not while another button is chosen, so the place is worked out: the box is in the middle of the picture and grows with its width (seen at 16:9 and 21:9).
static bool OnThird(float x, float y) {
    if (g_bbW <= 0 || g_bbH <= 0) return false;
    float W = (float)g_bbW, H = (float)g_bbH, w = std::min(W, H * CameraShape()), h = w * 9.f / 16.f;
    float u = 0.5f + (x - 0.5f) * W / w, v = 0.5f + (y - 0.5f) * H / h;
    return u > 0.400f && u < 0.600f && v > 0.648f && v < 0.712f;
}

static int __fastcall Hk_Event(uint8_t* b, void* edx, uint32_t ev, void* data) {
    if (ev == 0xa8 && data && b == s_b && s_kind == K_ASK && s_third != -1 && Current(b) && s_worded && State(b) == 2) {
        // the mouse: data[1] the entity under it, data[2] the part of it
        int* d = (int*)data; const int e = d[1], part = d[2]; const float* f = (const float*)data;
        int at = e == s_third || OnThird(f[3], f[4]) ? 2 : e == B<int>(b, 0x148) && part == B<int>(b, 0x16c) ? 0 : e == B<int>(b, 0x148) && part == B<int>(b, 0x170) ? 1 : -1;
        if (g_cfg.dbgUpdateAs > 0) {
            static int le = 0, lp = 0;
            if (e != le || part != lp) { le = e; lp = part; Log("Debug: the mouse is over %08x part %d (two %08x, third %08x): %d at %.3f %.3f", e, part, B<int>(b, 0x148), s_third, at, f[3], f[4]); }
        }
        if (B<float>(b, 0x1a8) <= 0.f) {
            bool moved = at != s_hover;
            s_hover = at;
            if (at == 2 && moved) Choose(b, true, 0);
            else if (at >= 0 && at < 2 && moved && s_never) Choose(b, false, at);
            else if (at == 2 && s_never && Pressed(kClick, -1)) { ((Plain_t)GL(0x104a8d40))(b); return 1; }      // the box's own accept
        }
        if (at == 2 || s_never) return 1;                // the box's own two are not under the mouse
    }
    return o_Event(b, edx, ev, data);
}

// ------------------------------------------------------------------ from the main menu (saves.cpp)
bool UpdateBoxBusy() { return s_kind != K_NONE || s_openNext != K_NONE; }

static void Open(int kind) {
    // the box wants the game's own texts; the mod's replace them (SetWords)
    int any = GameString(0x63785fa6);
    int box[13] = {((int(__cdecl*)(int, int))Fn(kUi, 0x4))(kSelf, 0), kBoxId, any, any, kind == K_ASK ? GameString(0xd58829f1) : any, kind == K_ASK ? GameString(0x25408df) : -1,
                   kind == K_ASK ? 1 : 0, 0, -1, 0xff, 0, -1, -1};
    s_kind = kind; s_worded = false; s_never = false; s_hover = -2; s_percentShown = -1;
    if (kind == K_ASK) Log("Update question: %s -> %s", UpdateThisVersion(), UpdateNewVersion());
    ((void(__fastcall*)(int*))GL(0x104a7240))(box);
}

bool UpdateBoxAnswer(int answer, int id) {
    if (id != kBoxId || s_kind == K_NONE) return false;
    int kind = s_kind;
    bool never = s_never && answer != 2;
    s_kind = K_NONE; s_worded = false; s_never = false;
    DWORD now = GetTickCount();
    if (kind == K_ASK) {
        Log("Update question: %s", never ? "never show again" : answer == 0 ? "yes" : "no");
        if (never) { UpdateCheckSet(false); SettingsSave(); }
        else if (answer == 0) { UpdateGet(); s_openNext = K_LOAD; s_openAt = now + 350; s_readyAt = 0; }
    } else if (kind == K_LOAD && UpdateState() == UPD_READY) {
        RestartGame();                                   // it is in place: no waiting for the text to be read
    } else if (kind == K_LOAD) {
        // CANCEL: say how it ended once the download has stopped
        if (UpdateCancel()) Log("Update: cancelled by the player");
        s_openNext = K_FAIL; s_openAt = now + 350;
    }
    return true;
}

// The main menu, every frame; idle: its list is up and nothing else is. True while a box of the updater is up.
bool UpdateBoxFrame(bool idle, bool boxUp) {
    if (!o_Choose) return false;
    DWORD now = GetTickCount();
    UpdateStatus st = UpdateState();
    if (s_openNext != K_NONE) {
        if ((int)(now - s_openAt) < 0 || boxUp) return true;
        if (s_openNext == K_FAIL && st == UPD_LOADING) return true;              // it stops, or it was too late to stop it
        int k = st == UPD_FAILED ? K_FAIL : K_LOAD;
        s_openNext = K_NONE;
        Open(k);
        return true;
    }
    if (s_kind != K_NONE) return true;
    if (st == UPD_FOUND && !s_asked && g_cfg.updateCheck && idle && !boxUp) {
        if (!s_idleSince) s_idleSince = now | 1;
        if (now - s_idleSince > 500) { s_asked = true; Open(K_ASK); return true; }
    } else s_idleSince = 0;
    return false;
}

void UpdateBoxInstall(HMODULE gameLogic) {
    if (!gl || !gameLogic) return;
    static bool once = false; if (once) return; once = true;
    bool known = Expect(0x104a7bf0, "55 8B EC 83 E4 F8 83 EC 10 A1") && Expect(0x104a81a0, "55 8B EC 83 E4 F8 A1") && Expect(0x104a8d40, "A1") &&
                 *(uint32_t*)(GL(0x10595888) + 8) == (uint32_t)(uintptr_t)GL(0x104a7360) && *(uint32_t*)(GL(0x10595888) + 0x1c) == (uint32_t)(uintptr_t)GL(0x104a8f80);
    if (!known || !CodeHook(GL(0x104a7360), (void*)&Hk_Setup, (void**)&o_Setup, "question box set-up") ||
        !CodeHook(GL(0x104a81a0), (void*)&Hk_Next, (void**)&o_Next, "next question") ||
        !CodeHook(GL(0x104a8f80), (void*)&Hk_Event, (void**)&o_Event, "question box events") ||
        !CodeHook(GL(0x104a7bf0), (void*)&Hk_Choose, (void**)&o_Choose, "question box choice")) {
        o_Choose = nullptr;
        Log("Update question: this GameLogic.dll is not the known version (F1 > About shows new versions)");
    }
}
