// Camera options: auto-centering on foot (off, half the game's speed, the game's speed) and the camera's distance when
// Spider-Man stands still. (The fight cameras never center: their blocks have 0 for the speed.)
//
// GameLogic.dll has two kinds of gameplay cameras, both made from the camera blocks in BaseSpiderMan.pkz (each block
// has a number of its own, the first value of its records):
//   the newer ones are built of parts; the one that turns the camera (record 42EA474A) is updated in 0x104BCC40 with its
//   state (+0x0C the turn left or right, +0x10 up or down, in radians), and when the player leaves the stick alone it
//   turns the camera behind Spider-Man in 0x104BD210. Its distance is at +0x14 (record 2C0C4238), and the camera eases
//   to it: CameraGroundNew is used on the move and CameraGroundIdle when he stands, which is the zoom in;
//   the older ones turn back in 0x1022DA10 (left and right, state +0x248) and 0x1022DCB0 (up and down, +0x24C).
// Auto-centering is changed by letting the game turn the camera and then keeping none, half or all of that turn, so
// the game's own delays and limits stay as they are. Nothing in the game's data is changed.
#include "engine_ui.h"
#include "MinHook.h"
#include <unordered_map>
#include <math.h>
using namespace eui;
void RemoteLogicTick();

enum { kOther = 0, kFoot, kFight };
struct CamName { uint32_t tag; const char* name; int kind; };
static const CamName kCams[] = {
    {0x6b2dae5f, "CameraGroundNew", kFoot},       {0x329ace77, "CameraGroundIdle", kFoot},      {0x242c0f24, "CameraGroundPeterParker", kFoot},
    {0xe2877194, "CameraGround", kFoot},          {0x755d973d, "CameraGroundInteraction", kFoot}, {0x65dcc3e0, "CameraWebTemp", kFoot},
    {0xb63c1a41, "CameraCombatNew", kFight},      {0xa24b89da, "CameraCombatMultidodge", kFight}, {0x6a2d9878, "CameraCombatPush", kFight},
    {0x9e5c8ccf, "CameraCombatShortFinisher", kFight}, {0xb850b78d, "CameraCombat", kFight},
    {0x3caeda91, "CameraLedgeRun", kOther},       {0xe6e9543c, "CameraGuidedJump", kOther},     {0x170e56e5, "CameraPerchFar", kOther},
    {0x5dbf6ebb, "CameraWallRun", kOther},        {0x900787fa, "CameraWebSwingIndoors", kOther}, {0x795e3c14, "CameraRealisticWebSwing", kOther},
    {0xccd7c2b0, "CameraWebSwing", kOther},       {0x5c9f80ad, "CameraJump", kOther}};
static const uint32_t kIdleTag = 0x329ace77, kMoveTag = 0x6b2dae5f;
static const CamName* Known(uint32_t tag) { for (const CamName& c : kCams) if (c.tag == tag) return &c; return nullptr; }

struct Cam { uint32_t tag; int kind; float dist; };
static std::unordered_map<void*, Cam> s_cams;      // the game's camera objects, and which block each was made from
static CRITICAL_SECTION s_cs;
static float s_moveDist = 3.4f;                    // CameraGroundNew's distance, as its block has it
static void Remember(void* o, const uint32_t* rec, float dist) {
    Cam c = {rec ? rec[0] : 0, kOther, dist};
    if (const CamName* n = Known(c.tag)) c.kind = n->kind;
    EnterCriticalSection(&s_cs);
    if (s_cams.size() > 4096) s_cams.clear();
    s_cams[o] = c;
    LeaveCriticalSection(&s_cs);
    if (g_cfg.dbgFxKeys) { static int n = 0; if (++n <= 300) { const CamName* k = Known(c.tag); Log("Camera debug: %s (%08X) at %p, distance %g", k ? k->name : "?", c.tag, o, dist); } }
}
static Cam Find(void* o) {
    Cam c = {0, kOther, 0.f};
    EnterCriticalSection(&s_cs);
    auto it = s_cams.find(o);
    if (it != s_cams.end()) c = it->second;
    LeaveCriticalSection(&s_cs);
    return c;
}
static float Share(int kind) {     // how much of the game's turn is kept
    if (kind == kFoot) return g_cfg.camCenter <= 0 ? 0.f : g_cfg.camCenter == 1 ? 0.5f : 1.f;
    return 1.f;
}
static float KeepTurn(float before, float after, float share) {
    float d = after - before;
    while (d > 3.14159265f) d -= 6.28318531f;
    while (d < -3.14159265f) d += 6.28318531f;
    float v = before + d * share;
    if (v > 3.14159265f) v -= 6.28318531f;
    if (v < -3.14159265f) v += 6.28318531f;
    return v;
}
// debug: which camera is in use, and how far it turned by itself
static void Watch(void* o, const Cam& c, float turned) {
    if (!g_cfg.dbgFxKeys) return;
    static void* last = nullptr; static float sum = 0.f; static DWORD t = 0;
    sum += fabsf(turned);
    if (o == last && GetTickCount() - t < 2000) return;
    static int n = 0;
    if (++n <= 2000) { const CamName* k = Known(c.tag); Log("Camera debug: in use %s (%08X), turned by itself %.1f deg", k ? k->name : "?", c.tag, sum * 57.29578f); }
    last = o; t = GetTickCount(); sum = 0.f;
}

extern "C" {
void* g_camTurnNew; void* g_camTurnOld;
void AsmrCamTurnNew(); void AsmrCamTurnOld();
void __cdecl AsmrCamAfter(void* self, uint8_t* state, float yaw, float pitch, int old);
}
// Both take the frame time in an xmm register as well as their arguments on the stack, so they are called from here
// with every register as it came: the state's angles before the call are kept and handed on after it.
__asm__(".intel_syntax noprefix\n.text\n"
        ".globl _AsmrCamTurnNew\n_AsmrCamTurnNew:\n"
        " push ebp\n mov ebp, esp\n mov eax, dword ptr [ebp+8]\n push 0\n push dword ptr [eax+0x10]\n push dword ptr [eax+0xc]\n push eax\n push ecx\n"
        " push dword ptr [ebp+12]\n push dword ptr [ebp+8]\n call dword ptr [_g_camTurnNew]\n"
        " call _AsmrCamAfter\n mov esp, ebp\n pop ebp\n ret 8\n"
        ".globl _AsmrCamTurnOld\n_AsmrCamTurnOld:\n"
        " push ebp\n mov ebp, esp\n mov eax, dword ptr [ebp+8]\n push 1\n push dword ptr [eax+0x24c]\n push dword ptr [eax+0x248]\n push eax\n push ecx\n"
        " push dword ptr [ebp+8]\n call dword ptr [_g_camTurnOld]\n"
        " call _AsmrCamAfter\n mov esp, ebp\n pop ebp\n ret 4\n"
        ".att_syntax prefix\n");
extern "C" void __cdecl AsmrCamAfter(void* self, uint8_t* state, float yaw, float pitch, int old) {
    Cam c = Find(self);
    float share = Share(c.kind);
    float* y = (float*)(state + (old ? 0x248 : 0xc));
    float* p = (float*)(state + (old ? 0x24c : 0x10));
    float to = *y;
    if (share < 1.f) {
        *y = KeepTurn(yaw, *y, share);
        if (!old) *p = pitch + (*p - pitch) * share;
    }
    Watch(self, c, KeepTurn(0.f, to - yaw, 1.f));
}

typedef void* (__fastcall* Ctor_t)(uint8_t* self, void*, const uint32_t* rec);
typedef uint32_t (__fastcall* Update_t)(uint8_t* self, void*, uint32_t out, uint8_t* state, uint32_t a, float dt);
typedef void (__fastcall* Pitch_t)(uint8_t* self, void*, uint8_t* state, float dt);
static Ctor_t o_CtorNew, o_CtorOld, o_CtorGround;
static Update_t o_Update;
static Pitch_t o_PitchOld;
static void* __fastcall Hk_CtorNew(uint8_t* self, void* edx, const uint32_t* rec) {
    void* r = o_CtorNew(self, edx, rec);
    float d = *(float*)(self + 0x14);
    if (rec && rec[0] == kMoveTag && d > 0.5f && d < 20.f) s_moveDist = d;
    Remember(self, rec, d);
    return r;
}
static void* __fastcall Hk_CtorOld(uint8_t* self, void* edx, const uint32_t* rec) { void* r = o_CtorOld(self, edx, rec); Remember(self, rec, 0.f); return r; }
static void* __fastcall Hk_CtorGround(uint8_t* self, void* edx, const uint32_t* rec) {   // the older on-foot camera: +0x118 standing, +0x138 on the move
    void* r = o_CtorGround(self, edx, rec);
    Remember(self, rec, *(float*)(self + 0x118));
    return r;
}
static uint32_t __fastcall Hk_Update(uint8_t* self, void* edx, uint32_t out, uint8_t* state, uint32_t a, float dt) {
    if (g_cfg.dbgRemote) RemoteLogicTick();
    Cam c = Find(self);
    if (c.tag == kIdleTag && c.dist > 0.f) *(float*)(self + 0x14) = g_cfg.camStandZoom ? c.dist : (s_moveDist > c.dist ? s_moveDist : c.dist);
    if (!g_cfg.dbgFxKeys) return o_Update(self, edx, out, state, a, dt);
    Watch(self, c, 0.f);
    // debug: does the camera turn in its update, or is it turned from outside?
    static float last = 0.f, in = 0.f, between = 0.f; static int forced = 0; static DWORD t = 0; static void* who = nullptr;
    float y0 = *(float*)(state + 0xc);
    if (who == state) between += KeepTurn(0.f, y0 - last, 1.f);
    forced += *(float*)(state + 0x74) < 1e30f;
    uint32_t r = o_Update(self, edx, out, state, a, dt);
    float y1 = *(float*)(state + 0xc);
    in += KeepTurn(0.f, y1 - y0, 1.f); last = y1; who = state;
    if (GetTickCount() - t > 1000) {
        t = GetTickCount();
        Log("Camera debug: %08X yaw %.1f, in 1 s: in its update %.1f, from outside %.1f, with a set target in %d updates", c.tag, y1 * 57.29578f, in * 57.29578f, between * 57.29578f, forced);
        in = between = 0.f; forced = 0;
    }
    return r;
}
static void __fastcall Hk_PitchOld(uint8_t* self, void* edx, uint8_t* state, float dt) {
    if (g_cfg.dbgRemote) RemoteLogicTick();
    Cam c = Find(self);
    if (c.dist > 0.f && c.kind == kFoot) {
        float mv = *(float*)(self + 0x138);
        *(float*)(self + 0x118) = g_cfg.camStandZoom || !(mv > c.dist && mv < 20.f) ? c.dist : mv;
    }
    float before = *(float*)(state + 0x24c), share = Share(c.kind);
    o_PitchOld(self, edx, state, dt);
    if (share < 1.f) *(float*)(state + 0x24c) = before + (*(float*)(state + 0x24c) - before) * share;
}

// Camera shake (blows, crashes, explosions). Whatever starts one, the camera's own object is told through 0x104541b0
// with {kind, mode, seconds, blend, layer}; the kinds pick the clips cam_mov_camerashake_additives_*, and kind 0 is the
// game's own "noshake" clip. With CAMERA SHAKE off every kind becomes that one.
typedef void (__fastcall* Shake_t)(uint8_t* self, void*, int* p);
static Shake_t o_Shake;
int g_shakes = 0;                                         // debug: how many the game asked for
static void __fastcall Hk_Shake(uint8_t* self, void* edx, int* p) {
    if (p && p[0]) { ++g_shakes; if (g_cfg.dbgRemote) Log("Camera shake: kind %d mode %d, %.2f s, layer %d%s", p[0], p[1], *(float*)&p[2], p[4], g_cfg.cameraShake ? "" : " (off)"); }
    if (p && p[0] && !g_cfg.cameraShake) {
        int q[64]; memcpy(q, p, 20); q[0] = 0;
        o_Shake(self, edx, q);
        return;
    }
    o_Shake(self, edx, p);
}
// Debug (remote command "shake"): one of the game's own shakes, sent the way the game does.
void ShakeTest(int kind, float seconds) {
    struct { int kind, mode; float s, blend; int layer; } p = {kind, 0, seconds, 0.01f, 0};
    uint32_t* t = *(uint32_t**)GL(0x105f7578);
    ((void (__cdecl*)(int, int, uint32_t, void*, int, int, int))(uintptr_t)t[9])(*(int*)GL(0x106f3d40), 0, 0x1d0534a4, &p, 0x14, -1, 0);
}

void CameraInstall(HMODULE gameLogic) {
    if (!gl || !gameLogic) return;
    static bool once = false; if (once) return; once = true;
    InitializeCriticalSection(&s_cs);
    auto starts = [](uint32_t fn, std::initializer_list<uint8_t> b) { return !memcmp(GL(fn), b.begin(), b.size()); };
    bool parts = starts(0x104bca70, {0x56, 0x8b, 0x74, 0x24, 0x08, 0x57, 0x56}) && starts(0x104bcc40, {0x55, 0x8b, 0xec, 0x83, 0xe4, 0xf8, 0x83, 0xec, 0x28}) &&
                 starts(0x104bd210, {0x55, 0x8b, 0xec, 0x83, 0xe4, 0xf8, 0x83, 0xec, 0x38}) &&
                 CodeHook(GL(0x104bca70), (void*)&Hk_CtorNew, (void**)&o_CtorNew, "camera made") &&
                 CodeHook(GL(0x104bcc40), (void*)&Hk_Update, (void**)&o_Update, "camera turning") &&
                 CodeHook(GL(0x104bd210), (void*)&AsmrCamTurnNew, &g_camTurnNew, "camera auto-centering");
    bool older = starts(0x1022ba40, {0x55, 0x8b, 0xec, 0x83, 0xe4, 0xf8, 0x56, 0x8b, 0x75, 0x08}) && starts(0x102e3f70, {0x53, 0x56, 0x8b, 0x74, 0x24, 0x0c, 0x57, 0x56}) &&
                 starts(0x1022da10, {0x55, 0x8b, 0xec, 0x83, 0xe4, 0xf8, 0x83, 0xec, 0x18}) && starts(0x1022dcb0, {0x55, 0x8b, 0xec, 0x83, 0xe4, 0xf8, 0x83, 0xec, 0x10}) &&
                 CodeHook(GL(0x1022ba40), (void*)&Hk_CtorOld, (void**)&o_CtorOld, "older camera made") &&
                 CodeHook(GL(0x102e3f70), (void*)&Hk_CtorGround, (void**)&o_CtorGround, "older ground camera made") &&
                 CodeHook(GL(0x1022da10), (void*)&AsmrCamTurnOld, &g_camTurnOld, "older camera auto-centering") &&
                 CodeHook(GL(0x1022dcb0), (void*)&Hk_PitchOld, (void**)&o_PitchOld, "older camera auto-centering, up and down");
    bool shake = starts(0x104541b0, {0x55, 0x8b, 0xec, 0x83, 0xe4, 0xf8, 0x51, 0x53}) && CodeHook(GL(0x104541b0), (void*)&Hk_Shake, (void**)&o_Shake, "camera shake");
    Log("Camera options: cameras in parts %s, older cameras %s, shake %s", parts ? "ready" : "not available", older ? "ready" : "not available", shake ? "ready" : "not available");
}
