// The engine's interface tables as GameLogic.dll uses them (The Amazing Spider-Man 2), for the mod's menu rows.
// GameLogic keeps a pointer to each table; the addresses below are at its preferred base 0x10000000.
#pragma once
#include "common.h"
#include <math.h>

namespace eui {
extern uint8_t* gl;                       // GameLogic.dll's base
inline uint8_t* GL(uint32_t va) { return gl + (va - 0x10000000u); }
inline void* Fn(uint32_t table, uint32_t off) { return *(void**)(*(uint8_t**)GL(table) + off); }
static const uint32_t kUi = 0x105f7554, kGfx = 0x105f7600, kObj = 0x105f75ac, kInput = 0x105f75b4, kSnd = 0x105f75f8, kTime = 0x105f757c,
                      kEv = 0x105f7578, kPlay = 0x105f7560, kStr = 0x105f75a4;
static const int kSelf = (int)0x80000001;   // the entity whose code runs now

// entities
inline int  GetUi(uint32_t h, int type = 0x102) { return ((int(__cdecl*)(int, uint32_t))Fn(kUi, 0xc4))(type, h); }
inline int  Clone(int e) { return e == -1 ? -1 : ((int(__cdecl*)(int, int, int, int))Fn(kUi, 0x0))(e, 0, 0, 0); }   // without what hangs from it
inline void Destroy(int e) { if (e != -1) ((void(__cdecl*)(int, int))Fn(kUi, 0x18))(e, 0); }
inline int  Bone(int e, uint32_t h) { return e == -1 ? -1 : ((int(__cdecl*)(int, int, uint32_t))Fn(kGfx, 0x120))(e, 0, h); }
inline int  ParentOf(int e) { return ((int(__cdecl*)(int, int))Fn(kUi, 0x20))(e, 0); }
inline int  ParentBone(int e) { return ((int(__cdecl*)(int, int))Fn(kUi, 0x28))(e, 0); }
inline void Attach(int parent, int child, int bone) { ((void(__cdecl*)(int, int, int, int, int))Fn(kGfx, 0x0))(parent, 0, child, 0, bone); }
inline void SetPos(int e, const float* p) { ((void(__cdecl*)(int, int, int, int, const float*))Fn(kUi, 0x40))(e, 0, 0, 0, p); }
inline void WorldPos(int e, float* p) { ((void(__cdecl*)(int, int, int, int, int, float*))Fn(kUi, 0x38))(e, 0, 0, 0, 0, p); }
inline void Register(int e) { if (e != -1) ((void(__cdecl*)(int, int, uint32_t))Fn(kUi, 0xf0))(e, 0, 0x80000000u); }   // animates while the game is paused
// op 1 hides an entity and what hangs from it, op 2 shows it
inline void Show(int e, bool on) {
    struct { uint32_t id, size, mask, z[10], m1, z2; } s = {0x33a60000, 0x38, 0x010000ff, {}, 0xffffffffu, 0};
    if (e != -1) ((void(__cdecl*)(int, void*, int))Fn(kUi, 0x74))(e, &s, on ? 2 : 1);
}
// parts of an entity
inline int  Part(int e, uint32_t h) { return e == -1 ? -1 : ((int(__cdecl*)(int, int, uint32_t))Fn(kGfx, 0x164))(e, 0, h); }
inline int  Anim(int e, int part, uint32_t h) { return e == -1 || part == -1 ? -1 : ((int(__cdecl*)(int, int, int, uint32_t))Fn(kGfx, 0x218))(e, 0, part, h); }
inline void Play(int e, int part, int anim) { if (e != -1 && part != -1 && anim != -1) ((void(__cdecl*)(int, int, int, int, int, int, int))Fn(kGfx, 0x230))(e, 0, part, anim, 0, -1, 0); }
inline void SetText(int e, int part, int str) { if (e != -1 && part != -1 && str != -1) ((void(__cdecl*)(int, int, int, int))Fn(kGfx, 0x180))(e, 0, part, str); }
inline void SetWide(int e, int part, const wchar_t* s) { if (e != -1 && part != -1 && s) ((void(__cdecl*)(int, int, int, const wchar_t*))Fn(kGfx, 0x1b4))(e, 0, part, s); }
// A text made by the mod. A copied entity's text that was hidden comes back empty with only SetWide, so it is first
// given one of the game's own texts (the words GAME), as the game does with its rows each time a screen opens.
void Words(int e, int part, const wchar_t* s);
inline void SetVis(int e, int part, bool v) { if (e != -1 && part != -1) ((void(__cdecl*)(int, int, int, int))Fn(kGfx, 0x170))(e, 0, part, v ? 1 : 0); }
// the game's own texts
inline int  GameString(uint32_t h) { return ((int(__cdecl*)(uint32_t))Fn(kObj, 0x140))(h); }
inline void StringText(wchar_t* out, int n, int str) { out[0] = 0; if (str != -1) ((void(__cdecl*)(wchar_t*, int, int))Fn(kStr, 0x48))(out, n, str); }
// input: actions of the menu map
inline float Axis(int action, int map = 4) { return ((float(__cdecl*)(int, int))Fn(kInput, 0x0))(action, map); }
inline bool  Pressed(int action, int map) { return ((bool(__cdecl*)(int, int))Fn(kInput, 0x4))(action, map); }
inline float Dt() { return ((float(__cdecl*)(int))Fn(kTime, 0x1c))(2); }
static const int kAccept = 0x58, kBack = 0x59, kDefault = 0x62, kAxisV = 0x52, kAxisH = 0x51, kClick = 0xa;
static const float kStick = 0.3f, kCool = 0.2f;     // the menus' stick threshold and input cool-down
// events
inline void Send(int to, uint32_t ev, void* data) { ((void(__cdecl*)(int, int, uint32_t, void*))Fn(kEv, 0x0))(to, 0, ev, data); }
// a menu sound by its name in a menu's sound set
inline void Sound(uint32_t name) {
    int s = ((int(__cdecl*)(int, uint32_t))Fn(kSnd, 0x14))(0x22, name);
    bool busy = ((bool(__cdecl*)(int, int))Fn(kUi, 0x1c))(kSelf, 0);
    if (!busy && s != -1) ((int(__cdecl*)(int, int, int, int, int, int, int))Fn(kPlay, 0x70))(kSelf, 0, 0xff, s, -1, 0, 0);
}
// the current state of an entity's state machine (its class keeps 12-byte entries at +0x10, or a list of them)
inline int State(uint8_t* self) { uint8_t* p = self[0xe] == 1 ? self + 0x10 : *(uint8_t**)(self + 0x10) + self[0xf] * 12; return *p; }
inline void GoState(uint8_t* self, int st) {
    if (self[0xd] <= st) return;
    uint8_t* p = self[0xe] == 1 ? self + 0x10 : *(uint8_t**)(self + 0x10) + self[0xf] * 12;
    p[1] = (uint8_t)st; *(int*)(p + 8) = 0;
    ((void(__cdecl*)())Fn(kEv, 0x28))();
}

// the mod's words in the game's language
int Language();                           // 0 en, 1 fr, 2 de, 3 it, 4 pt, 5 ru, 6 es (from the game's own texts)
const wchar_t* Str(const char* key);
bool Expect(uint32_t va, const char* hex);   // the bytes at a GameLogic address
}
