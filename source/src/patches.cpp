// Engine patches for The Amazing Spider-Man 2 (Game.exe, retail layout, base 0x400000): frame time, the game world's
// tick, the camera's field of view, the picture's shape, the live graphics switches and the cutscene clock.
#include "common.h"
#include <math.h>
#include <algorithm>
#include <vector>

bool g_patchFps = false, g_patchFov = false;
float g_aspect = 16.f / 9.f;

static volatile float s_fovK = 1.f;      // tan scale applied to the world's cameras

// ------------------------------------------------------------------ the addresses this file knows
// The main loop's timer (0xCE0100; loop at 0x7B6320): +0 the shortest frame time (1 / the registry's or command line's
// maxFPS; 1/30 as soon as the registry says VSync), +4 the longest. Each frame's time is the measured one kept between the
// two, so writing the same number to both is giving the game that frame time.
static volatile float* const kFrameMin = (volatile float*)0xce0100;
static volatile float* const kFrameMax = (volatile float*)0xce0104;
// The game world (0xDB8EA0, update 0x74B5F0): +0x7C4 the length of a logic tick, +0x7C8 at most this many a frame, +0x7CC
// ticks this frame, +0x7D0 the tick counter, +0x7D8 the time waiting for the next tick.
static volatile float* const kTickLen = (volatile float*)0xdb9664;
// The renderer: RenderingFlags (1 no depth of field, 2 no bloom, 4 no heat haze) and QualitySettings, both read by its
// passes every frame.
static volatile DWORD* const kRenderFlags = (volatile DWORD*)0xcd803c;
static volatile DWORD* const kQuality = (volatile DWORD*)0xcd8040;
// The picture: the cameras' shape (cameras with shape -1), and where on the back buffer it goes (x, y, w, h).
static volatile float* const kShape = (volatile float*)0xcf07d4;
static volatile float* const kRect = (volatile float*)0xcf07d8;
// The canvas: the flat screens (the legal screen, the loading screens' hints, the button row under the menus), a second x, y, w, h.
static volatile float* const kCanvas = (volatile float*)0xdb0320;

static LARGE_INTEGER s_qpf;
static int64_t s_nextFrame = 0, s_lastFrame = 0;
static bool s_known = false;              // this is the Game.exe the addresses are for
static float s_maxDt = 0.1f;
static float s_timeDebt = 0.f;            // real time minus the time given to the game (steady frame time)
static volatile float s_dtFed = 1.f / 60.f;
static volatile uint32_t s_frameNo = 0;   // frames presented

int TargetFps() {
    if (g_cfg.fpsCap > 0) return g_cfg.fpsCap;
    return AutoFps();
}

// "Match refresh rate": the display's rate (in exclusive fullscreen, the mode the game switches to).
int AutoFps() {
    static int desktopHz = 0, maxHz = 0;
    if (!desktopHz) {
        DEVMODEW dm = {}; dm.dmSize = sizeof(dm);
        EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm);
        desktopHz = dm.dmDisplayFrequency;
        int w = dm.dmPelsWidth, h = dm.dmPelsHeight;
        if (g_cfg.width > 0) { w = g_cfg.width; h = g_cfg.height; }
        for (DWORD i = 0; EnumDisplaySettingsW(nullptr, i, &dm); ++i)
            if ((int)dm.dmPelsWidth == w && (int)dm.dmPelsHeight == h && (int)dm.dmDisplayFrequency > maxHz) maxHz = dm.dmDisplayFrequency;
        if (desktopHz < 30) desktopHz = 60;
        if (maxHz < 30) maxHz = desktopHz;
    }
    int hz = desktopHz;
    if (RunDisplayMode() == DM_FULLSCREEN) hz = g_cfg.refresh > 0 ? g_cfg.refresh : maxHz;
    return hz < 30 ? 60 : hz;
}

static void PaceFrame() {
    LARGE_INTEGER now; QueryPerformanceCounter(&now);
    int64_t period = s_qpf.QuadPart / TargetFps();
    if (s_nextFrame == 0 || now.QuadPart - s_nextFrame > period * 2) s_nextFrame = now.QuadPart;
    int64_t target = s_nextFrame + period;
    for (;;) {
        QueryPerformanceCounter(&now);
        int64_t left = target - now.QuadPart;
        if (left <= 0) break;
        if (left > s_qpf.QuadPart / 500) Sleep(1);       // > 2 ms left: give the CPU away
        else if (left > s_qpf.QuadPart / 5000) Sleep(0); // > 0.2 ms
        else YieldProcessor();
    }
    s_nextFrame = target;
}

static bool Readable(const void* p, size_t n) {
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery(p, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS))) return false;
    return (const uint8_t*)p + n <= (const uint8_t*)mbi.BaseAddress + mbi.RegionSize;
}


static bool CodeIs(uint32_t at, const void* bytes, size_t n) { return Readable((void*)(uintptr_t)at, n) && !memcmp((void*)(uintptr_t)at, bytes, n); }

static void InstallFrameRate() {
    if (g_patchFps) return;
    // the loop's "movss xmm0,[0xce0104]" and the world update's "comiss/movss ... [0xdb9664]"
    s_known = CodeIs(0x7b650b, "\xF3\x0F\x10\x05\x04\x01\xCE\x00", 8) && *(uint32_t*)0x74b6a4 == 0xdb9664 && *(uint32_t*)0x74b72d == 0xdb9664;
    if (!s_known) { Log("This Game.exe is not the version the mod knows: frame rate, FOV and timing stay as the game has them"); return; }
    if (*kFrameMax > 0.02f && *kFrameMax < 2.f) s_maxDt = *kFrameMax;
    // The loop sleeps until the shortest frame time is over (0x7B6455: "jle" around the Sleep). The mod writes each measured
    // frame's time there, so after one slow frame every next one was held to the same length: the legal screen could crawl at
    // 20 FPS for a minute with nothing left to load. The jump is always taken now; VSync or the mod's limiter set the pace.
    static const uint8_t kJle[6] = {0x0f, 0x8e, 0x8b, 0, 0, 0}, kJmp[6] = {0x90, 0xe9, 0x8b, 0, 0, 0};
    DWORD old;
    if (!CodeIs(0x7b6455, kJle, 6) || !VirtualProtect((void*)0x7b6455, 6, PAGE_EXECUTE_READWRITE, &old)) {
        s_known = false; Log("Frame rate: the loop's sleep is not where it should be; frame rate and timing stay as the game has them"); return; }
    memcpy((void*)0x7b6455, kJmp, 6);
    VirtualProtect((void*)0x7b6455, 6, old, &old); FlushInstructionCache(GetCurrentProcess(), (void*)0x7b6455, 6);
    g_patchFps = true;
    Log("Frame rate: the game had %.2f ms as its shortest frame and %.0f ms as its longest", *kFrameMin * 1000.f, s_maxDt * 1000.f);
}

// Once per presented frame: wait for the frame's time slot, then hand the real frame time to the engine.
static void ProbePresent(float dtFed);
static void ProbeOpen();

// Depth of field, bloom, heat haze and the quality switches apply at once: the renderer reads both words every frame.
// The shadow quality's bits (0x1F) are left as the game started with them (its shadow map is made for them).
DWORD QualityFlags(const Settings& s);
static void RenderFlagsFrame() {
    if (!s_known || g_cfg.dbgNoPatches) return;
    DWORD want = (g_cfg.dof ? 0 : 1) | (g_cfg.bloom ? 0 : 2) | (g_cfg.heat ? 0 : 4);
    if (*kQuality == 0) return;                       // the renderer has not started yet
    if ((*kRenderFlags & 7) != want) {
        Log("Rendering flags 0x%lX -> 0x%lX (depth of field, bloom, heat haze)", (DWORD)*kRenderFlags, want);
        *kRenderFlags = (*kRenderFlags & ~7u) | want;
    }
    const DWORD live = 0xFB1719C0u;                   // light shafts, halo, ambient occlusion, god rays, particles, draw distance
    DWORD q = QualityFlags(g_cfg) & live;
    if ((*kQuality & live) != q) {
        Log("Quality flags 0x%08lX -> 0x%08lX", (DWORD)*kQuality, (*kQuality & ~live) | q);
        *kQuality = (*kQuality & ~live) | q;
    }
}

// Screen shape. The game only knows 16:9: on any other screen it draws a 16:9 picture in the middle and leaves the rest
// black. The real shape and the whole back buffer are written over its picture rectangle instead (data the renderer reads
// every frame), so the world fills an ultrawide or 16:10 screen; menus and the HUD, small 3D scenes with their own
// cameras, keep their proportions.
int g_aspectApplied = 4;
// The game writes 16:9 over the shape again each time it takes its video settings (0x6B0B10 and 0x6B0B1A, two "mov [..],1.7778"):
// at start, on the way into a level, and while the pause menu is up, which stretched that menu over the whole width.
static void ShapeAtStart(float a) {
    static const uint8_t k1[6] = {0xc7, 0x05, 0xa8, 0x7f, 0xcd, 0x00}, k2[6] = {0xc7, 0x05, 0xd4, 0x07, 0xcf, 0x00};
    static float done = 0.f;
    if (done == a || !CodeIs(0x6b0b10, k1, 6) || !CodeIs(0x6b0b1a, k2, 6)) return;
    DWORD old;
    if (!VirtualProtect((void*)0x6b0b10, 20, PAGE_EXECUTE_READWRITE, &old)) return;
    *(volatile float*)0x6b0b16 = a; *(volatile float*)0x6b0b20 = a;
    VirtualProtect((void*)0x6b0b10, 20, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)0x6b0b10, 20);
    done = a;
}
float CameraShape() { float a = s_known ? *kShape : g_aspect; return a > 0.2f && a < 10.f ? a : g_aspect; }
// The canvas keeps a 16:9 rectangle, as large as fits. Four places divide its shape by the cameras' (0x65EB9A, 0x65FC97, 0x66161C
// and 0x6D9218, 1 in the game as it came); they now read this 16:9 instead.
static float s_canvasShape = 16.f / 9.f;
static void CanvasShape() {
    static bool done = false; if (done) return; done = true;
    static const uint32_t at[4] = {0x65eb9a, 0x65fc97, 0x66161c, 0x6d9218};
    static const uint8_t op[4][4] = {{0xf3, 0x0f, 0x5e, 0x15}, {0xf3, 0x0f, 0x5e, 0x05}, {0xf3, 0x0f, 0x5e, 0x0d}, {0xf3, 0x0f, 0x10, 0x25}};
    for (int i = 0; i < 4; ++i) if (!CodeIs(at[i], op[i], 4) || *(uint32_t*)(uintptr_t)(at[i] + 4) != 0xcf07d4) { Log("Flat screens: the code at %06X is not the one known", at[i]); return; }
    for (uint32_t a : at) {
        DWORD old; void* p = (void*)(uintptr_t)(a + 4);
        if (!VirtualProtect(p, 4, PAGE_EXECUTE_READWRITE, &old)) return;
        *(volatile uint32_t*)p = (uint32_t)(uintptr_t)&s_canvasShape;
        VirtualProtect(p, 4, old, &old); FlushInstructionCache(GetCurrentProcess(), p, 4);
    }
}
bool CanvasRect(int* x, int* y, int* w, int* h) {
    if (!s_known || !g_cfg.aspectFix) return false;
    *x = (int)kCanvas[0]; *y = (int)kCanvas[1]; *w = (int)kCanvas[2]; *h = (int)kCanvas[3];
    return *w > 0 && (*w != g_bbW || *h != g_bbH);
}
static void AspectFix() {
    if (!s_known || !g_cfg.aspectFix || g_bbW <= 0 || g_bbH <= 0 || g_cfg.dbgNoPatches) return;
    static const float kShapes[4] = {1.25f, 4.f / 3.f, 1.6f, 16.f / 9.f};
    float real = (float)g_bbW / (float)g_bbH;
    if (!(*kShape > 0.2f && *kShape < 10.f)) return;                       // not set up yet
    if (fabsf(real - 16.f / 9.f) < 0.01f && g_aspectApplied == 4) return;  // a 16:9 screen: the game's own
    float a = g_aspectApplied == 5 ? 64.f / 27.f : g_aspectApplied == 6 ? 32.f / 9.f : g_aspectApplied < 4 ? kShapes[g_aspectApplied] : real;
    ShapeAtStart(a);
    CanvasShape();
    float cw = (float)g_bbW, ch = (float)g_bbH;
    if (cw / ch > 16.f / 9.f) cw = floorf(ch * 16.f / 9.f + 0.5f); else ch = floorf(cw * 9.f / 16.f + 0.5f);
    const float full[4] = {0.f, 0.f, (float)g_bbW, (float)g_bbH}, canvas[4] = {floorf((g_bbW - cw) * 0.5f), floorf((g_bbH - ch) * 0.5f), cw, ch};
    auto same = [](volatile float* p, const float* v) { return p[0] == v[0] && p[1] == v[1] && p[2] == v[2] && p[3] == v[3]; };
    if (fabsf(*kShape - a) < 0.001f * a && same(kRect, full) && same(kCanvas, canvas)) return;
    static int logged = 0;
    if (logged < 6) { ++logged; Log("Screen shape: the game had %.3f in %.0f,%.0f %.0fx%.0f; the picture is %dx%d (%.3f)", (float)*kShape,
                                    (float)kRect[0], (float)kRect[1], (float)kRect[2], (float)kRect[3], g_bbW, g_bbH, a); }
    *kShape = a;
    for (int i = 0; i < 4; ++i) { kRect[i] = full[i]; kCanvas[i] = canvas[i]; }
}

// The world's logic (Spider-Man's moves, the web swing, enemies, what the camera follows, physics) runs in ticks of 1/60 s:
// the update adds each frame's time to an accumulator and runs a tick for each whole one in it. Above 60 FPS that is a tick
// on some frames and none on the others, which shows as stutter. The tick becomes the frame's own length (a hair shorter,
// so there is exactly one a frame), never longer than 1/60 s. Only that number changes (data).
static float s_tickStep = 1.f / 60.f;
static void TickFrame(float dt) {
    if (!s_known) return;
    float want = g_cfg.tickSync ? std::min(dt * 0.999999f, 1.f / 60.f) : 1.f / 60.f;
    float cur = *kTickLen;
    if (cur == 1.f / 60.f || cur == s_tickStep) { s_tickStep = want; *kTickLen = want; }
}

void PhysTick();
void PatchesFrame() {
    if (g_cfg.dbgRemote) PhysTick();
    ++s_frameNo;
    ShadersFrame();
    CutsceneFrame();
    AspectFix();
    RenderFlagsFrame();
    if (!g_patchFps) return;
    // With VSync on and the frame rate at the display's (the default), VSync alone paces the frames (see 1.x notes in BUILDING.txt).
    // VSync does not hold back a window nobody sees (minimised): when frames keep coming too fast, the limiter helps out.
    LARGE_INTEGER now; QueryPerformanceCounter(&now);
    static int fast = 0;
    if (s_lastFrame && (now.QuadPart - s_lastFrame) * TargetFps() * 10 < s_qpf.QuadPart * 6) fast = std::min(fast + 1, 60); else fast = std::max(fast - 4, 0);
    if (!(g_cfg.vsync && TargetFps() >= AutoFps()) || fast > 30) { PerfScope pp(PF_PACE); PaceFrame(); }
    QueryPerformanceCounter(&now);
    float dt = s_lastFrame ? (float)((double)(now.QuadPart - s_lastFrame) / (double)s_qpf.QuadPart) : 1.f / TargetFps();
    s_lastFrame = now.QuadPart;
    if (dt < 0.001f) dt = 0.001f;
    if (dt > s_maxDt) dt = s_maxDt;
    // Steady frame time: frames shown at a steady rate are measured a few tenths of a millisecond apart from each other, and
    // the game moves everything by the time it is given. It is given the frame period instead, with the measured difference
    // paid back by at most 1% a frame so the game never drifts from real time. Late frames keep their measured time.
    float period = 1.f / (float)TargetFps();
    if (g_cfg.steadyTime && fabsf(dt - period) < 0.25f * period) {
        s_timeDebt += dt - period;
        float c = std::max(std::min(s_timeDebt, 0.01f * period), -0.01f * period), most = 0.5f * period;
        // Frames that keep coming a little slower than the period (113 FPS on a 120 Hz screen with variable refresh) are not
        // measuring noise: what is owed beyond half a period is handed over at once, or the game would run that much too slow.
        if (s_timeDebt - c > most) c = s_timeDebt - most; else if (s_timeDebt - c < -most) c = s_timeDebt + most;
        s_timeDebt -= c;
        dt = period + c;
    } else {
        dt = std::max(dt + s_timeDebt, 0.001f);
        s_timeDebt = 0.f;
    }
    if (g_dbgFreeze) dt = 1e-5f;               // debug: everything stands still, the picture keeps being drawn
    s_dtFed = dt;
    TickFrame(dt);
    *kFrameMin = dt;
    *kFrameMax = dt;
    ProbePresent(dt);
}

// ------------------------------------------------------------------ fades and plain backgrounds
// Game.exe 0x6D8050 draws one plain rectangle of the flat 2D layer: +0xC.. its clip rectangle and +0x1C.. its place, both
// x, y, width, height in pixels. One that covers the layer's whole 16:9 rectangle is a fade to black or the background of
// a screen: it is given the whole picture, sides included. One that runs across the whole width only, such as the band
// behind the answers in a conversation, runs on to the screen's edges.
typedef uint32_t (__fastcall* FlatRect_t)(void* self, void* edx, uint8_t* cmd);
static FlatRect_t o_FlatRect = nullptr;
static uint32_t __fastcall Hk_FlatRect(void* self, void* edx, uint8_t* cmd) {
    float *clip = (float*)(cmd + 0xc), *at = (float*)(cmd + 0x1c);
    int x, y, w, h; IDirect3DDevice9* dev = *(IDirect3DDevice9**)0xcd7fc4; D3DVIEWPORT9 vp;
    auto acrossX = [&](const float* r) { return r[0] <= x + 1.f && r[0] + r[2] >= x + w - 1.f; };
    auto acrossY = [&](const float* r) { return r[1] <= y + 1.f && r[1] + r[3] >= y + h - 1.f; };
    if (!CanvasRect(&x, &y, &w, &h) || !dev || !acrossX(at) || !acrossX(clip) || FAILED(dev->GetViewport(&vp)) || (int)vp.Width != w) return o_FlatRect(self, edx, cmd);
    float kc[4], ka[4]; memcpy(kc, clip, 16); memcpy(ka, at, 16);
    const bool all = acrossY(at) && acrossY(clip);
    for (float* r : {clip, at}) { r[0] = 0.f; r[2] = (float)g_bbW; if (all) { r[1] = 0.f; r[3] = (float)g_bbH; } }
    D3DVIEWPORT9 v = vp; v.X = v.Y = 0; v.Width = g_bbW; v.Height = g_bbH;
    dev->SetViewport(&v);
    uint32_t r = o_FlatRect(self, edx, cmd);
    dev->SetViewport(&vp);
    memcpy(clip, kc, 16); memcpy(at, ka, 16);
    return r;
}

// ------------------------------------------------------------------ field of view
// Game.exe 0x71D0B0 turns a camera object into the view the renderer draws and culls with: camera +4 flags, +0x30 its
// matrix, +0xC4 the vertical field of view (radians), +0xC8 the shape (-1: the screen's), +0xCC / +0xD0 near and far. For
// the world's cameras it is given the wider angle; the camera object itself is put back at once.
const float kGameFovV = 55.f;             // the standard gameplay camera
const float kSwingFovV = 60.f;            // web-swinging
static volatile float s_lastV = 0.f;      // live vertical FOV the game asked for (degrees, before the mod)
static volatile float s_lastOutV = 0.f;   // what we actually rendered
static float BaseV() { return g_cfg.fovBaseV > 1.f ? g_cfg.fovBaseV : kGameFovV; }
float FovLastOut() { return s_lastOutV; }
float FovLastIn() { return s_lastV; }

static uint32_t s_cams[64]; static float s_camSig[64][3]; static DWORD s_camFl[64];
static int s_camCount = 0, s_camLogs = 0;
static void LogCamera(const uint8_t* cam) {
    const float* f = (const float*)cam; const DWORD* d = (const DWORD*)cam;
    int i = 0;
    for (; i < s_camCount; ++i) if (s_cams[i] == (uint32_t)(uintptr_t)cam) break;
    if (i < s_camCount && fabsf(s_camSig[i][0] - f[0xc4 / 4]) < 0.005f && s_camSig[i][1] == f[0xcc / 4] && s_camSig[i][2] == f[0xd0 / 4] && s_camFl[i] == d[1]) return;
    if (i == s_camCount) { if (i >= 64) return; ++s_camCount; }
    s_cams[i] = (uint32_t)(uintptr_t)cam; s_camSig[i][0] = f[0xc4 / 4]; s_camSig[i][1] = f[0xcc / 4]; s_camSig[i][2] = f[0xd0 / 4]; s_camFl[i] = d[1];
    if (++s_camLogs > 160) return;
    Log("Camera %p: fov %.1f deg, aspect %.3f, near %.3f, far %.1f, vt %08lX flags %08lX +8 %lX +10c %08lX +114 %08lX idx %u", cam,
        f[0xc4 / 4] * 57.29578f, f[0xc8 / 4], f[0xcc / 4], f[0xd0 / 4], d[0], d[1], d[2], d[0x10c / 4], d[0x114 / 4], cam[0x144]);
}
// Menus, loading screens and the HUD are 3D scenes with cameras of their own, near plane 0.01; the world's start further out.
static bool IsWorldCamera(const uint8_t* cam) {
    if (g_cfg.dbgFovAll) return true;
    DWORD flags = *(const DWORD*)(cam + 4);
    return !(flags & 0x02000000) || ((flags & 0x40) && *(const float*)(cam + 0xcc) > 0.03f);   // the HUD's flat camera has 0x40 as well
}
volatile float g_camM[16];                // the world camera's matrix (camera + 0x30), newest
volatile LONG g_camSeq = 0;
static void ProbeCamera(const uint8_t* cam);
// debug: the cameras set up lately, with their flags and places (ViewsLog, the remote's "draws")
struct ViewSeen { const uint8_t* cam; uint32_t f[4]; float zn, zf, fov, pos[3], shape, vp[4], used, wh[2]; DWORD t; };
static ViewSeen s_views[24]; static int s_viewN = 0;
static void NoteView(const uint8_t* cam) {
    ViewSeen v; v.cam = cam; v.f[0] = *(uint32_t*)(cam + 4); v.f[1] = *(uint32_t*)(cam + 8); v.f[2] = *(uint32_t*)(cam + 0x10c); v.f[3] = *(uint32_t*)(cam + 0x114);
    v.fov = *(float*)(cam + 0xc4) * 57.29578f; v.zn = *(float*)(cam + 0xcc); v.zf = *(float*)(cam + 0xd0); memcpy(v.pos, cam + 0x30 + 48, 12); v.t = GetTickCount(); v.shape = *(float*)(cam + 0xc8); memcpy(v.vp, cam + 0xf4, 16); v.used = *kShape; memcpy(v.wh, cam + 0x104, 8);
    int i = 0; while (i < s_viewN && s_views[i].cam != cam) ++i;
    if (i == s_viewN) { if (s_viewN >= 24) return; ++s_viewN; }
    s_views[i] = v;
}
void ViewsLog() {
    for (int i = 0; i < s_viewN; ++i) {
        const ViewSeen& v = s_views[i];
        if (GetTickCount() - v.t < 100) Log("  camera %p flags %08X +8 %X +10c %08X +114 %X fov %.1f view %.3f..%.1f at %.3f %.3f %.3f shape %.3f (screen %.3f) in %.3f %.3f %.3f %.3f size %.3f x %.3f", v.cam, v.f[0], v.f[1], v.f[2], v.f[3], v.fov, v.zn, v.zf, v.pos[0], v.pos[1], v.pos[2], v.shape, v.used, v.vp[0], v.vp[1], v.vp[2], v.vp[3], v.wh[0], v.wh[1]);
    }
}
typedef uint32_t (__fastcall* CamToView_t)(uint8_t* view, void* edx);
static CamToView_t o_CamToView = nullptr;
static CRITICAL_SECTION s_fovCs;
// Which of the HUD's cameras: 0.0125 the flat one (the objective panel), 0.0135 the one of the small map, 0.0145 the one of
// the tips, the prompts and the markers over places in the city.
static float HudNear(const uint8_t* cam) { return (*(uint32_t*)(cam + 0x10c) & 8) ? 0.0125f : (*(uint32_t*)(cam + 8) & 0x100) ? 0.0135f : 0.0145f; }
static uint32_t __fastcall Hk_CamToView(uint8_t* view, void* edx) {
    uint8_t* cam = *(uint8_t**)(view + 4);
    if (!cam) return o_CamToView(view, edx);
    EnterCriticalSection(&s_fovCs);
    if (s_camLogs <= 160) LogCamera(cam);
    volatile float* pf = (volatile float*)(cam + 0xc4);
    float f = *pf, out = f;
    bool world = IsWorldCamera(cam) && f > 0.02f && f < 3.1f;
    if (g_cfg.dbgFxKeys) NoteView(cam);
    if (world) {
        const float* m = (const float*)(cam + 0x30);
        for (int i = 0; i < 16; ++i) g_camM[i] = m[i];
        InterlockedIncrement(&g_camSeq);
        ProbeCamera(cam);
        s_lastV = f * 57.2957795f;
        float k = s_fovK;
        if (g_cfg.fovLockCutscenes && CutsceneActive()) k = 1.f;   // story cutscenes keep the framing they were made with
        if (k != 1.f) out = std::min(2.f * atanf(tanf(f * 0.5f) * k), 2.95f);
        s_lastOutV = out * 57.2957795f;
    }
    // The HUD's cameras are told from the menus' (same place, same near and far planes) by their layers, +0x114: 0xFF in
    // play, 0x10 for menus and loading screens, 0x20 for the picture inside the small map. Theirs get a near plane of
    // 0.0125 instead of 0.01, which nothing on screen shows, so their draws can be told apart too (HudEdges, shaders.cpp).
    volatile float* pn = (volatile float*)(cam + 0xcc);
    float zn = *pn;
    // Menu and HUD cameras. Some (the pause menu's) name 16:9 as their shape instead of the screen's (-1), which stretched
    // that menu over a wider screen. On a narrower screen they look from further out, so the 16:9 layout still fits.
    volatile float* ps = (volatile float*)(cam + 0xc8);
    float shp = *ps, a = s_known ? *kShape : 0.f;
    const bool picture = *(uint32_t*)(cam + 0x114) == 0x20u;   // draws a picture for a 16:9 plane: the pause menu's pages, the small map
    bool ui = !world && !picture && g_cfg.aspectFix && fabsf(zn - 0.01f) < 1e-5f && fabsf(*(float*)(cam + 0xd0) - 100.f) < 0.1f && a > 0.2f && a < 10.f && fabsf(a - 16.f / 9.f) > 0.01f;
    if (ui && fabsf(shp - 16.f / 9.f) < 0.005f) *ps = -1.f;
    if (ui && a < 16.f / 9.f && !(*(uint32_t*)(cam + 8) & 0x400) && f > 0.02f && f < 3.1f) out = 2.f * atanf(tanf(f * 0.5f) * (16.f / 9.f) / a);
    bool hud = !world && *(uint32_t*)(cam + 0x114) == 0xffu && fabsf(zn - 0.01f) < 1e-5f && fabsf(*(float*)(cam + 0xd0) - 100.f) < 0.1f;
    if (hud) *pn = HudNear(cam);
    // Flat cameras (+0x10C bit 3) have a width (+0x104) and height (+0x108) of their own instead of a shape, for 16:9: a wider
    // screen gets more width, a narrower one more height.
    volatile float *pw = (volatile float*)(cam + 0x104), *ph = (volatile float*)(cam + 0x108);
    const float w = *pw, h = *ph; float wide = w, high = h;
    if (!world && s_known && g_cfg.aspectFix && (*(uint32_t*)(cam + 0x10c) & 8) && *(float*)(cam + 0xc8) < 0.f) {
        if (h > 0.f && fabsf(w / h - 16.f / 9.f) < 0.03f && a > 0.2f && a < 10.f) { if (a > 16.f / 9.f) wide = h * a; else high = w / a; }
    }
    *pw = wide; *ph = high;
    if (out != f) *pf = out;
    uint32_t r = o_CamToView(view, edx);
    *pw = w; *ph = h;
    if (hud) *pn = zn;
    *ps = shp;
    if (out != f) *pf = f;
    LeaveCriticalSection(&s_fovCs);
    return r;
}
static void InstallFov() {
    if (g_patchFov || !s_known) return;
    InitializeCriticalSection(&s_fovCs);
    if (!GameCodeHook((void*)0x6d8050, (void*)&Hk_FlatRect, (void**)&o_FlatRect, "flat rectangles")) Log("Flat rectangles not hooked - fades cover the middle on wide screens");
    if (!GameCodeHook((void*)0x71d0b0, (void*)&Hk_CamToView, (void**)&o_CamToView, "camera set-up")) { Log("FOV code not hooked - FOV slider disabled"); return; }
    g_patchFov = true;
    Log("Field of view: camera set-up hooked");
}

static float VToH(float v) { return 2.f * atanf(tanf(v * 0.00872664626f) * g_aspect) * 57.2957795f; }
float FovCurrentBaseH() { return VToH(BaseV()); }
float FovSwingH(bool modded) {
    float v = kSwingFovV;
    if (modded) v = 2.f * atanf(tanf(v * 0.00872664626f) * s_fovK) * 57.2957795f;
    return VToH(v);
}
float FovLastV() { return s_lastV; }
float FovLiveH(bool modded) { float v = modded ? s_lastOutV : s_lastV; return v > 0 ? VToH(v) : 0.f; }
void FovUseCurrentAsDefault() {
    if (s_lastV > 5.f) { g_cfg.fovBaseV = s_lastV; Log("FOV default set from the current view: %.2f deg vertical", s_lastV); }
    PatchesUpdate();
}
void FovResetDefault() { g_cfg.fovBaseV = 0.f; PatchesUpdate(); }

// The loop thread (it polls the controller) and its heartbeat, for the stall watch and the probe.
volatile DWORD g_gameThread = 0;
volatile LONG g_gamePolls = 0;

// ------------------------------------------------------------------ speed probe (debug)
// [Debug] dbgSpeedProbe=1 writes ASM2Reborn\speed.bin: one record per presented frame (render thread) and
// one per game frame for the world camera (game thread), to check game speed and smoothness offline.
#pragma pack(push, 1)
struct ProbeRec { uint8_t kind; uint8_t pad[3]; double t; uint32_t frame; float dt; float m[16]; };
#pragma pack(pop)
static FILE* s_probe = nullptr;
static CRITICAL_SECTION s_probeLock;
static void ProbeWrite(const ProbeRec& r) {
    EnterCriticalSection(&s_probeLock);
    if (s_probe) fwrite(&r, sizeof(r), 1, s_probe);
    LeaveCriticalSection(&s_probeLock);
}
static double ProbeNow() { LARGE_INTEGER n; QueryPerformanceCounter(&n); return (double)n.QuadPart / (double)s_qpf.QuadPart; }
static uint8_t ProbeThread() {               // a small number for each thread seen (1, 2, 3...)
    static volatile DWORD tids[8];
    DWORD t = GetCurrentThreadId();
    for (int i = 0; i < 8; ++i) {
        if (tids[i] == t) return (uint8_t)(i + 1);
        if (!tids[i] && InterlockedCompareExchange((volatile LONG*)&tids[i], (LONG)t, 0) == 0) { Log("Probe thread %d = %lu", i + 1, t); return (uint8_t)(i + 1); }
    }
    return 9;
}
void ProbeMark(int kind) {                   // kind 4: the game polled the controller
    if (!s_probe) return;
    ProbeRec r = {};
    r.kind = (uint8_t)kind; r.t = ProbeNow(); r.frame = s_frameNo; r.pad[2] = ProbeThread();
    ProbeWrite(r);
}
static volatile DWORD s_renderThread = 0;
static void ProbeCamera(const uint8_t* cam) {
    if (!s_probe) return;
    DWORD tid = GetCurrentThreadId();
    ProbeRec r = {};
    r.kind = 1; r.t = ProbeNow(); r.frame = s_frameNo; r.dt = s_dtFed;
    memcpy(r.m, cam + 0x30, 64);
    r.pad[0] = tid == g_gameThread ? 0 : tid == s_renderThread ? 1 : 2;
    r.pad[1] = 1;
    ProbeWrite(r);
}
static void ProbePresent(float dtFed) {
    s_renderThread = GetCurrentThreadId();
    if (!s_probe) return;
    ProbeRec r = {};
    r.kind = 2; r.t = ProbeNow(); r.frame = s_frameNo; r.dt = dtFed; r.pad[2] = ProbeThread();
    ProbeWrite(r);
    if (s_known) {   // kind 7: the world's tick counter, tick length, accumulator and ticks this frame
        ProbeRec q = {};
        q.kind = 7; q.t = r.t; q.frame = *(volatile uint32_t*)0xdb9670; q.dt = *kTickLen;
        q.m[0] = *(volatile float*)0xdb9678; q.m[1] = dtFed; q.m[2] = (float)*(volatile int*)0xdb966c;
        ProbeWrite(q);
    }
    static double lastFlush = 0;
    if (r.t - lastFlush > 1.0) { lastFlush = r.t; EnterCriticalSection(&s_probeLock); fflush(s_probe); LeaveCriticalSection(&s_probeLock); }
}
// kind 6 (render thread, once a frame): the character drawn nearest the camera (a skinned draw's world origin,
// m[0..2]) and the camera's position the draws were given (m[4..6]).
void ProbeChar(const float* pos, const float* eye) {
    if (!s_probe) return;
    ProbeRec r = {};
    r.kind = 6; r.t = ProbeNow(); r.frame = s_frameNo;
    memcpy(r.m, pos, 12); memcpy(r.m + 4, eye, 12);
    ProbeWrite(r);
}
static void ProbeOpen() {
    if (!g_cfg.dbgSpeedProbe || s_probe) return;
    InitializeCriticalSection(&s_probeLock);
    s_probe = _wfopen((g_modDir + L"speed.bin").c_str(), L"wb");
    Log("Speed probe %s", s_probe ? "recording to speed.bin" : "could not open speed.bin");
}

void ProbeStart(bool on) { g_cfg.dbgSpeedProbe = on; if (on) ProbeOpen(); }
volatile bool g_dbgFreeze = false;
void PresentReturned() { ProbeMark(5); }

void PatchesUpdate() {
    float k = 1.f;
    if (g_cfg.fov > 1.f) {
        float targetV = 2.f * atanf(tanf(g_cfg.fov * 0.00872664626f) / g_aspect);
        k = tanf(targetV * 0.5f) / tanf(BaseV() * 0.00872664626f);
        k = std::max(0.3f, std::min(k, 4.f));
    }
    s_fovK = k;
}

// ------------------------------------------------------------------ cutscene clock
// Cutscenes with a soundtrack do not move by the frame time: each frame they ask the soundtrack how far it has played
// (0x670A00: the track's play position in whole milliseconds, kept from going backwards in track +0x78; it returns how far
// that moved). The steps come out uneven, and now and then the scene stands still for a frame. With "smooth cutscenes" the two
// calls (0x66BDE7, 0x66CADE) go through the mod: the soundtrack is read exactly as before, then the scene is handed the
// frame time, steered gently toward the soundtrack's position. Only the two calls' targets change.
struct TrackClock { uint8_t* trk; double S; float quiet; uint32_t frame; DWORD seen; int64_t at; float A; };
static TrackClock s_tclk[16];
float g_trackPos = 0.f, g_scenePos = 0.f;                    // debug recorder: the last soundtrack and scene position
extern "C" float __cdecl AsmrTrackStep(uint8_t* trk, float t, int mode, float raw) {
    if (g_dbgFreeze && raw >= 0.f) return 0.f;
    if (raw >= 0.f) g_trackPos = g_scenePos = *(volatile float*)(trk + 0x78);
    if (s_probe && (!g_cfg.smoothCutscenes || !(raw >= 0.f) || trk[0x94])) {
        ProbeRec r = {}; r.kind = 7; r.t = ProbeNow(); r.frame = s_frameNo; r.dt = raw; r.m[0] = *(volatile float*)(trk + 0x78); r.m[1] = r.m[0]; r.m[2] = raw; r.m[3] = s_dtFed; r.m[4] = t; r.m[5] = (float)mode;
        memcpy(&r.m[7], &trk, 4); r.m[8] = trk[0x94]; ProbeWrite(r);
    }
    if (!(raw >= 0.f)) for (auto& x : s_tclk) if (x.trk == trk) x.trk = nullptr;   // the sound is over: the next one starts anew
    if (!g_cfg.smoothCutscenes || !(raw >= 0.f) || trk[0x94]) return raw;   // -1: no soundtrack; paused
    float A = *(volatile float*)(trk + 0x78);                // the soundtrack's position after this call
    // Lip sync: the position Wwise reports is that of the sound it has mixed, which reaches the speakers later (its
    // DirectSound buffer of about four 21 ms audio frames, plus Windows' own mixing), so faces moved ahead of their
    // voices. The scene follows the soundtrack's position less lipSyncMs (10 ms by default).
    double L = std::min(std::max(g_cfg.lipSyncMs, -300), 500) / 1000.0;
    double At = A - L;
    uint32_t frame = s_frameNo;
    DWORD now = GetTickCount();
    TrackClock* c = nullptr;
    for (auto& x : s_tclk) if (x.trk == trk) { c = &x; break; }
    // A scene's track can hold several sounds one after the other (its spoken lines), each starting at 0 again.
    bool fresh = !c || now - c->seen > 500 || A < c->A - 0.02f;
    if (!c) {
        c = &s_tclk[0];
        for (auto& x : s_tclk) if (!x.trk || now - x.seen > now - c->seen) c = &x;
    }
    float step = raw;
    float dt = s_dtFed;
    if (!(dt > 0.0005f && dt < 0.1f)) dt = 1.f / 60.f;
    LARGE_INTEGER qpc; QueryPerformanceCounter(&qpc);
    double e = 0.0;
    if (fresh) {
        // the game's own step would put the scene at A; one L shorter (not below 0) puts it at A - L, or holds it
        step = (float)std::max(0.0, raw - L);
        c->trk = trk; c->S = (double)A - raw + step; c->quiet = 0.f; c->frame = frame;
    } else if (c->frame == frame && (qpc.QuadPart - c->at) * 1000 < s_qpf.QuadPart * (int64_t)(dt * 300.f)) {
        // A second call right after the first (the scene was restarted or moved): as the game would. The game's logic and
        // its drawing are two threads, so two logic steps can also fall between two presents; those come a frame's time
        // apart and are steps like any other. Whatever is handed out here counts as moved, or the scene runs ahead.
        c->S += raw;
    } else {
        c->frame = frame;
        if (raw > 0.f) c->quiet = 0.f; else c->quiet += dt;
        e = At - (c->S + dt);                                // where the soundtrack is against where we would be
        double s;
        if (e > 0.15) s = At - c->S;                         // far behind (a jump or a long hitch): catch up at once
        else if (c->quiet > 0.05f) s = std::max(0.0, std::min((double)dt, (double)A - c->S));   // the soundtrack stopped: play up to its end, then wait
        else if (e < -0.15) s = 0.0;                         // ahead: wait for it
        else {
            // The soundtrack's position itself wobbles by up to about 15 ms (recorded at 120 FPS in the Oscorp lab:
            // its steps were 0 to 14 ms against 8.3 ms frames), so small differences are paid back over many
            // frames: the scene's steps then vary by about 0.1 ms and it stays on the soundtrack's average.
            double g = fabs(e) > 0.04 ? 0.15 : 0.03;
            s = dt + g * e;
            if (s < 0.0) s = 0.0;
            if (s > 2.0 * dt) s = 2.0 * dt;
        }
        c->S += s;
        step = (float)s;
    }
    c->seen = now; c->at = qpc.QuadPart; c->A = A; g_scenePos = (float)c->S;
    if (s_probe) {
        ProbeRec r = {};
        r.kind = 7; r.t = ProbeNow(); r.frame = frame; r.dt = raw; r.pad[2] = ProbeThread();
        r.m[0] = A; r.m[1] = (float)c->S; r.m[2] = step; r.m[3] = dt; r.m[4] = t; r.m[5] = (float)mode; r.m[6] = (float)e;
        memcpy(&r.m[7], &trk, 4);
        ProbeWrite(r);
    }
    return step;
}
// The calls pass the track in ecx, the time in xmm1 and the mode on the stack, and take the step from xmm0; the callee
// clears the stack. Every other register is kept as the game's own function leaves it.
extern "C" { void* g_trackOrig = (void*)0x670a00; void AsmrTrackThunk(); }
__asm__(
    ".intel_syntax noprefix\n"
    ".text\n"
    ".globl _AsmrTrackThunk\n"
    "_AsmrTrackThunk:\n"
    "    push ecx\n"                       // [esp] track, [esp+4] return, [esp+8] mode
    "    sub esp, 4\n"
    "    movss dword ptr [esp], xmm1\n"    // [esp] time, [esp+4] track, [esp+8] return, [esp+12] mode
    "    push dword ptr [esp+12]\n"
    "    call dword ptr [_g_trackOrig]\n"  // takes its argument off
    "    pushfd\n"
    "    pushad\n"                         // 36 bytes
    "    sub esp, 128\n"
    "    movups [esp], xmm0\n"
    "    movups [esp+16], xmm1\n"
    "    movups [esp+32], xmm2\n"
    "    movups [esp+48], xmm3\n"
    "    movups [esp+64], xmm4\n"
    "    movups [esp+80], xmm5\n"
    "    movups [esp+96], xmm6\n"
    "    movups [esp+112], xmm7\n"
    "    mov eax, dword ptr [esp+164]\n"   // time
    "    mov ecx, dword ptr [esp+168]\n"   // track
    "    mov edx, dword ptr [esp+176]\n"   // mode
    "    sub esp, 16\n"
    "    movss dword ptr [esp+12], xmm0\n"
    "    mov dword ptr [esp+8], edx\n"
    "    mov dword ptr [esp+4], eax\n"
    "    mov dword ptr [esp], ecx\n"
    "    call _AsmrTrackStep\n"
    "    add esp, 16\n"
    "    fstp dword ptr [esp]\n"           // the step, in xmm0's place
    "    movups xmm0, [esp]\n"
    "    movups xmm1, [esp+16]\n"
    "    movups xmm2, [esp+32]\n"
    "    movups xmm3, [esp+48]\n"
    "    movups xmm4, [esp+64]\n"
    "    movups xmm5, [esp+80]\n"
    "    movups xmm6, [esp+96]\n"
    "    movups xmm7, [esp+112]\n"
    "    add esp, 128\n"
    "    popad\n"
    "    popfd\n"
    "    add esp, 8\n"
    "    ret 4\n"
    ".att_syntax prefix\n");
static void InstallCutsceneClock() {
    if (!s_known) return;
    static const uint32_t calls[2] = {0x66bde7, 0x66cade};
    for (uint32_t a : calls)
        if (!Readable((void*)(uintptr_t)a, 5) || *(uint8_t*)(uintptr_t)a != 0xE8 || (uint32_t)(a + 5 + *(const int32_t*)(uintptr_t)(a + 1)) != 0x670a00) {
            Log("Cutscene clock: code not as expected at %08X, left alone", a); return;
        }
    int n = 0;
    for (uint32_t a : calls) {
        int32_t rel = (int32_t)((uint8_t*)&AsmrTrackThunk - (uint8_t*)(uintptr_t)(a + 5));
        if (WriteMem((uint8_t*)(uintptr_t)a + 1, &rel, 4)) ++n;
    }
    Log("Cutscene clock: the soundtrack step goes through the mod (%d of 2 places)", n);
}

int GameShadowSize() { return s_known ? *(volatile int*)0x929b18 : 0; }

void PatchesInstall() {
    QueryPerformanceFrequency(&s_qpf);
    InstallFrameRate();
    InstallCutsceneClock();
    ProbeOpen();
    InstallFov();
    PatchesUpdate();
}
