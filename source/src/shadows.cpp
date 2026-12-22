// Shadows and draw distances.
// The sun's shadow is four shadow maps ("cascades"), one behind the other from the camera on. They and up to four shadowed lights share
// one square shadow map, a quarter each: 0x716A70 lays them out each frame, 0x6F0360 draws into them, and a full-screen pass per cascade
// (DeferredShadowmapDir) or a box or cone per lamp (DeferredShadowmapBox and the like) turns them into the picture's shadow mask.
#include "common.h"
#include "engine_ui.h"
#include <cmath>
#include <string>
#include <vector>
#include <algorithm>
#include <unordered_map>

static bool Readable(const void* p, size_t n) {
    MEMORY_BASIC_INFORMATION m;
    if (!p || !VirtualQuery(p, &m, sizeof(m)) || m.State != MEM_COMMIT || (m.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return false;
    return (const uint8_t*)p + n <= (const uint8_t*)m.BaseAddress + m.RegionSize;
}
volatile float g_shDbg[16] = {};            // debug (remote "shd"): 0 the mod's layout off, 1 slope bias x, 2 bias x, 3 the mod's filters off, 4 draw distance x, 5-8 smallest caster x

// ------------------------------------------------------------------ the size of the shadow map
// 0x6B051D (start) and 0x6B24D7 (new display settings) pick it by the shadow quality: 1024, 1024, 2048, 4096, and 8192 for a level the
// launcher never offers. The mod's size takes the place of all of them.
int ShadowMapAuto() {
    static const int kAuto[5] = {1024, 1024, 2048, 4096, 8192};       // twice the game's: the filter below is as soft as the game's at half of it
    return kAuto[g_cfg.shadowDetail < 0 ? 0 : g_cfg.shadowDetail > 4 ? 4 : g_cfg.shadowDetail];
}
int ShadowMapWanted() { return g_cfg.shadowRes ? g_cfg.shadowRes : ShadowMapAuto(); }
static bool ShadowSizeInstall() {
    const int sz = ShadowMapWanted();
    if (sz != 1024 && sz != 2048 && sz != 4096 && sz != 8192) return false;
    static const uint32_t at[8] = {0x6b0535, 0x6b053c, 0x6b0543, 0x6b054a, 0x6b24ef, 0x6b24f6, 0x6b24fd, 0x6b2504};
    static const uint32_t was[4] = {0x400, 0x800, 0x1000, 0x2000};
    for (int i = 0; i < 8; ++i) {
        const uint8_t* p = (const uint8_t*)(uintptr_t)at[i];
        uint32_t v = 0; memcpy(&v, p + 1, 4);
        if (p[0] != 0xB9 || v != was[i & 3]) { Log("Shadow map size: the code at %08X is not the one known, left alone", at[i]); return false; }
    }
    int n = 0;
    for (uint32_t a : at) { uint32_t v = (uint32_t)sz; if (WriteMem((uint8_t*)(uintptr_t)a + 1, &v, 4)) ++n; }
    Log("Shadow map size: %d x %d (%d of 8 places), each cascade %d x %d", sz, sz, n, sz / 2, sz / 2);
    return true;
}

// ------------------------------------------------------------------ how far
// The scene's settings for the sun's shadow, 34 values: 1 where it ends, 2 bias, 3 slope bias, 4 how many cascades, 5 flags, then for each
// cascade (from 7, five each) from where, to where, and the smallest thing that is drawn into it, three times. 0x406960 has scaled the
// distances by the camera's field of view before. In the city that is 5, 25, 175 and 499 m: at 25 m the shadows get seven times coarser at
// a stroke, and from there on nothing smaller than 2 m (5 m in the last) has a shadow. With the bigger map the first two reach twice as far
// at the same detail, the third is placed between its neighbours, the last goes further, and much smaller things are drawn.
typedef void (__fastcall* Cascades_t)(uint8_t* self, void*, uint8_t* view, float* cfg);
static Cascades_t o_Cascades;
static void CfgLog(const char* what, const float* c) {
    const uint32_t* u = (const uint32_t*)c; char b[700]; int n = 0;
    n += snprintf(b + n, sizeof(b) - n, "%s: end %.2f bias %.6g slope %.6g cascades %u flags %08X on %u |", what, c[1], c[2], c[3], u[4], u[5], u[6] & 0xff);
    for (int i = 0; i < 4; ++i) n += snprintf(b + n, sizeof(b) - n, " [%.2f..%.2f %.4g %.4g %.4g]", c[7 + i * 5], c[8 + i * 5], c[9 + i * 5], c[10 + i * 5], c[11 + i * 5]);
    Log("%s", b);
}
// Seen from close by, the game's windows lie in the shade of their frames and sills throw shadows; beyond 25 m its map was too coarse for that and
// the same windows turned bright. With this layout they keep their shade to 50 or 60 m.
static bool Layout(float* c) {
    const uint32_t n = ((const uint32_t*)c)[4];
    if (n != 4 || !(c[8] > 0.f) || !(c[13] > c[8]) || !(c[18] > c[13]) || !(c[23] > c[18])) return false;       // not the four cascades known
    const float f = std::max(1.f, std::min(2.f, GameShadowSize() / 4096.f)), far3 = g_cfg.shadowDist <= 0 ? 1.f : g_cfg.shadowDist == 1 ? 1.25f : 2.f;
    const float fade = c[1] / c[23];
    float e[4] = {c[8] * f, c[13] * f, c[18], c[23] * far3};
    e[2] = std::max(c[18] * 0.9f, std::min(c[18] * 1.35f, sqrtf(e[1] * e[3])));
    for (int i = 2; i >= 0; --i) e[i] = std::min(e[i], e[i + 1] * 0.7f);
    for (int i = 0; i < 4; ++i) {
        if (i) c[7 + i * 5] = e[i - 1] * 0.92f;             // they overlap a little and fade into each other
        c[8 + i * 5] = e[i];
        static const float kSmall[4] = {1.f, 0.35f, 0.2f, 0.3f};
        for (int k = 9; k < 12; ++k) c[k + i * 5] *= g_shDbg[5 + i] > 0.f ? g_shDbg[5 + i] : kSmall[i];
    }
    c[1] = e[3] * (fade > 0.3f && fade < 1.f ? fade : 0.85f);
    return true;
}
static void __fastcall Hk_Cascades(uint8_t* self, void* edx, uint8_t* view, float* cfg) {
    if (cfg) {
        static float last[34]; static int logs = 0;
        const float* orig = (const float*)(*(uint8_t**)(view + 4) + 0x2e4);
        const bool log = logs < 40 && memcmp(last, orig, sizeof last);
        if (log) { ++logs; memcpy(last, orig, sizeof last); CfgLog("Shadows, the scene's settings", orig); CfgLog("  for this view", cfg); }
        if (g_cfg.shadowPlus && g_shDbg[0] == 0.f) Layout(cfg);
        if (g_shDbg[1] != 0.f) cfg[3] *= g_shDbg[1];
        if (g_shDbg[2] != 0.f) cfg[2] *= g_shDbg[2];
        if (log) CfgLog("  the mod's", cfg);
    }
    o_Cascades(self, edx, view, cfg);
}

// ------------------------------------------------------------------ the mod's shadow filters
// The game's filter is four reads half a shadow map pixel apart, which leaves steps along every edge. These weigh their reads by where the
// point lies between the map's pixels (Castano's, used in The Witness), so an edge moves smoothly: 3x3 of the map's pixels in 4 reads for
// the sun, 5x5 in 9 for lamps. With the map at twice the size they are as soft as the game's was.
static const char* kFilter = R"(
sampler2D ShadowMap : register(s0);
sampler2D DepthTexture : register(s1);
float4 kOff[4] : register(c65);
float4 kSm : register(c69);          // x: the shadow map's size
float4 kZ : register(c152);
float4 kUn : register(c153);
float4 kHalf : register(c154);
float4 kM0 : register(c155); float4 kM1 : register(c156); float4 kM2 : register(c157); float4 kM3 : register(c158);
float4 kSection : register(c159);
float4 kFade : register(c160);
float4 kBorder : register(c161);
float S(float2 uv, float z) {
#ifdef BORDER
    uv = clamp(uv, kBorder.xy, kBorder.zw);
#endif
    return tex2Dproj(ShadowMap, float4(uv, z, 1)).x;
}
#ifdef SUN
float4 main(float2 at : TEXCOORD0) : COLOR {
    float2 ndc = at * 2 - 1, uv = at + kHalf.xy;
#else
float4 main(float4 at : TEXCOORD0) : COLOR {
    float2 ndc = at.xy / at.w, uv = ndc * 0.5 + 0.5 + kHalf.xy;
#endif
    float z = kZ.z / ((tex2D(DepthTexture, uv).x - kZ.x) * kZ.y - kZ.w);
    float4 v = float4((ndc - kUn.zw) * z * kUn.xy, z, 1);
    float3 s = float3(dot(v, kM0), dot(v, kM1), dot(v, kM2)) / dot(v, kM3);
    int i = (int)(kSection.x + 0.01);
    float4 off = i == 0 ? kOff[0] : i == 1 ? kOff[1] : i == 2 ? kOff[2] : kOff[3];
    float2 t = (s.xy * off.xy + off.zw) * kSm.x + 0.5, b = floor(t + 0.5), f = t + 0.5 - b;
    float px = 1 / kSm.x, lit = 0;
    b = (b - 0.5) * px;
#ifdef SUN
    float2 wu = float2(3 - 2 * f.x, 1 + 2 * f.x), wv = float2(3 - 2 * f.y, 1 + 2 * f.y);
    float2 ou = float2((2 - f.x) / wu.x - 1, f.x / wu.y + 1) * px, ov = float2((2 - f.y) / wv.x - 1, f.y / wv.y + 1) * px;
    lit = (wu.x * wv.x * S(b + float2(ou.x, ov.x), s.z) + wu.y * wv.x * S(b + float2(ou.y, ov.x), s.z) +
           wu.x * wv.y * S(b + float2(ou.x, ov.y), s.z) + wu.y * wv.y * S(b + float2(ou.y, ov.y), s.z)) / 16;
    float2 fd = saturate(float2(z - kFade.x, z - kFade.w) / float2(kFade.y - kFade.x + 0.0001, kFade.z - kFade.w - 0.0001));
    return float4((fd.x * fd.y * (1 - lit)).xxx, 1);
#else
    float3 wu = float3(4 - 3 * f.x, 7, 1 + 3 * f.x), wv = float3(4 - 3 * f.y, 7, 1 + 3 * f.y);
    float3 ou = float3((3 - 2 * f.x) / wu.x - 2, (3 + f.x) / 7, f.x / wu.z + 2) * px, ov = float3((3 - 2 * f.y) / wv.x - 2, (3 + f.y) / 7, f.y / wv.z + 2) * px;
    [unroll] for (int y = 0; y < 3; ++y) [unroll] for (int x = 0; x < 3; ++x) lit += wu[x] * wv[y] * S(b + float2(ou[x], ov[y]), s.z);
    return (1 - lit / 144).xxxx;
#endif
}
)";
// The game's shaders they take the place of (the ones that let the graphics card compare: "compatible shadow filtering" uses others).
struct Filter { uint32_t hash; const char* defs; const char* what; IDirect3DPixelShader9* ps; bool tried; };
static Filter s_filter[] = {{0xc3e61f07, "#define SUN\n", "the sun's", nullptr, false}, {0xe98453fc, "", "lamps'", nullptr, false}, {0x90fd887e, "#define BORDER\n", "point lights'", nullptr, false}};
static IDirect3DDevice9* s_dev = nullptr;
static std::unordered_map<uint32_t, IDirect3DPixelShader9*> s_test;    // debug: the game's shader's hash -> the one in its place
static volatile LONG s_testWanted = 0; static uint32_t s_testHash = 0; static std::string s_testFile;
void ShadowTestShader(uint32_t hash, const std::string& file) { s_testHash = hash; s_testFile = file; InterlockedExchange(&s_testWanted, 1); }
bool PixelShaderCode(const std::string& src, std::vector<uint8_t>& out);
IDirect3DPixelShader9* ShadowShader(IDirect3DDevice9* dev, uint32_t hash) {
    if (!s_test.empty()) { auto it = s_test.find(hash); if (it != s_test.end()) return it->second; }
    if (!g_cfg.shadowPlus || g_shDbg[3] != 0.f) return nullptr;
    for (Filter& f : s_filter) if (f.hash == hash) {
        if (s_dev != dev) { s_dev = dev; for (Filter& g : s_filter) { g.ps = nullptr; g.tried = false; } }
        if (!f.tried) for (Filter& g : s_filter) {     // all of them at once, so none has to be made in the middle of a fight
            if (g.tried) continue;
            g.tried = true; std::vector<uint8_t> code;
            if (!PixelShaderCode(std::string(g.defs) + kFilter, code) || FAILED(dev->CreatePixelShader((const DWORD*)code.data(), &g.ps))) g.ps = nullptr;
            Log("Shadow filter for %s shadows: %s", g.what, g.ps ? "on" : "could not be made, the game's stays");
        }
        return f.ps;
    }
    return nullptr;
}

// ------------------------------------------------------------------ draw distances
// The world's pieces belong to a layer with three distances: where the full model gives way to the medium one, the medium to the low one,
// and where the piece ends. The draw distance setting multiplies them by 0.15 to 1 when a layer is loaded (0x798EB6) and when a script
// changes one (0x799870). ULTRA and MAXIMUM put 2 and 4 in place of that 1, and the layers already loaded are worked out anew.
static volatile float s_lodTop = 1.f;
static float LodFactor() { static const float k[7] = {0.15f, 0.25f, 0.5f, 0.75f, 1.f, 2.f, 4.f}; int d = g_cfg.drawDistance; return k[d < 0 ? 0 : d > 6 ? 6 : d]; }
static bool s_lodPatched = false;
static void LodInstall() {
    static const uint32_t at[2] = {0x798eb6, 0x799870}; static const uint8_t k[8] = {0xf3, 0x0f, 0x10, 0x0d, 0xc8, 0x1a, 0x90, 0x00};
    for (uint32_t a : at) if (!Readable((void*)(uintptr_t)a, 8) || memcmp((void*)(uintptr_t)a, k, 8)) { Log("Draw distance: the code at %08X is not the one known; ULTRA and MAXIMUM are the game's highest", a); return; }
    uint32_t p = (uint32_t)(uintptr_t)&s_lodTop; int n = 0;
    s_lodTop = std::max(1.f, LodFactor());
    for (uint32_t a : at) if (WriteMem((uint8_t*)(uintptr_t)a + 4, &p, 4)) ++n;
    s_lodPatched = n == 2;
    Log("Draw distance: x%.2f (%d of 2 places)", LodFactor(), n);
}
static void LodFrame() {
    if (!s_lodPatched) return;
    static float was = -1.f; static uint32_t nWas = 0;
    const float k = g_shDbg[4] > 0.f ? g_shDbg[4] : LodFactor(); const uint32_t n = *(volatile uint32_t*)0xce6a14;
    if (k == was && n == nWas) return;
    const bool first = was < 0.f; was = k; nWas = n; s_lodTop = std::max(1.f, k);
    if (n > 2) return;
    for (uint32_t i = 0; i < n; ++i) {
        uint8_t* a = ((uint8_t**)0xce6a0c)[i]; if (!Readable(a, 0x20)) continue;
        uint8_t* o = *(uint8_t**)(a + 0x18); if (!Readable(o, 0x1d0)) continue;
        const float* raw = (const float*)(o + 0x1c4); float* pf = *(float**)(o + 0x14);
        if (!Readable(pf, 24) || !(raw[0] > 0.f && raw[0] < 1e5f)) continue;
        const float d0 = raw[0] * k, d1 = raw[1] * k, d2 = raw[2] * k;
        pf[0] = d0; pf[2] = d0 * d0; pf[1] = d1; pf[3] = d1 * d1; pf[4] = d2; pf[5] = d2 * d2;
        if (!first) Log("Draw distance x%.2f: full models to %.0f m, medium to %.0f m, the end at %.0f m", k, d0, d2, d1);
    }
}

void ShadowsFrame(IDirect3DDevice9* dev) {
    LodFrame();
    if (InterlockedExchange(&s_testWanted, 0)) {            // debug
        auto it = s_test.find(s_testHash);
        if (it != s_test.end()) { if (it->second) it->second->Release(); s_test.erase(it); }
        if (s_testFile != "off" && !s_testFile.empty()) {
            std::wstring w(s_testFile.begin(), s_testFile.end()); std::string src; char b[4096]; size_t n;
            if (FILE* f = _wfopen((g_modDir + w).c_str(), L"rb")) { while ((n = fread(b, 1, sizeof b, f)) > 0) src.append(b, n); fclose(f); }
            std::vector<uint8_t> code; IDirect3DPixelShader9* ps = nullptr;
            if (!src.empty() && PixelShaderCode(src, code) && SUCCEEDED(dev->CreatePixelShader((const DWORD*)code.data(), &ps)) && ps) { s_test[s_testHash] = ps; Log("Test shader %s in place of %08x (%zu words)", s_testFile.c_str(), s_testHash, code.size() / 4); }
            else Log("Test shader %s: not made", s_testFile.c_str());
        }
    }
}
void ShadowsInstall() {
    ShadowSizeInstall();
    LodInstall();
    static const uint8_t k[10] = {0x81, 0xec, 0xfc, 0x00, 0x00, 0x00, 0x80, 0x79, 0x20, 0x00};
    if (memcmp((void*)0x716a70, k, 10)) { Log("Shadows: the code at 716A70 is not the one known, left alone"); return; }
    if (!GameCodeHook((void*)0x716a70, (void*)&Hk_Cascades, (void**)&o_Cascades, "shadow layout")) o_Cascades = nullptr;
}
