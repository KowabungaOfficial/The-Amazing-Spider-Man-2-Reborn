// The game's shaders, told apart by the constant table (CTAB) in their bytecode: the names of the constants
// say what a shader does (vDOFFocalPlanes: depth of field, bDepthOfField: the switch in the final mix, ...).
// The game ships its shaders compiled, so this is the only description there is.
//
// Depth of field: the game has two. The one its setting (RenderingFlags NO_DOF) switches is an older one
// (bDepthOfField in the final mix) that the game never turns on; the one it really uses is a bokeh depth of
// field (bBokeh, with its own focus pass), which runs every frame whatever the setting says. That is why the
// setting did nothing (PCGamingWiki). With depth of field off, the mod now turns bBokeh off for the final mix's
// draw. That draw also adds the god rays, scaled by what the bokeh left uncovered, so they keep working (they
// stopped when the bokeh pass was removed by force).
//  - always: shaders are catalogued when the game creates them (cheap: once per shader);
//  - [Debug] dbgShaderDump=1: every shader's constants go to ASM2Reborn\shaders.txt and its bytecode to
//    ASM2Reborn\shaders\<ps|vs>_<hash>.bin, and the depth of field passes are counted in the log.
#include "common.h"
#include <cmath>
#include <unordered_map>
#include <vector>
#include <algorithm>
#include <string>

typedef HRESULT (WINAPI* CreatePS_t)(IDirect3DDevice9*, const DWORD*, IDirect3DPixelShader9**);
typedef HRESULT (WINAPI* CreateVS_t)(IDirect3DDevice9*, const DWORD*, IDirect3DVertexShader9**);
typedef HRESULT (WINAPI* SetPS_t)(IDirect3DDevice9*, IDirect3DPixelShader9*);
typedef HRESULT (WINAPI* SetPSB_t)(IDirect3DDevice9*, UINT, const BOOL*, UINT);
typedef HRESULT (WINAPI* SetPSF_t)(IDirect3DDevice9*, UINT, const float*, UINT);
typedef HRESULT (WINAPI* DrawP_t)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT);
typedef HRESULT (WINAPI* DrawIP_t)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
typedef HRESULT (WINAPI* DrawPUP_t)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, const void*, UINT);
static SetPSF_t o_SetPSF;
static DrawP_t o_DrawP;
static DrawIP_t o_DrawIP;
static DrawPUP_t o_DrawPUP;
static CreatePS_t o_CreatePS;
static CreateVS_t o_CreateVS;
static SetPS_t o_SetPS;
static SetPSB_t o_SetPSB;

struct CtabConst { std::string name; int set, reg, count; };
enum { SW_GRAIN = 0, SW_GRADE1, SW_GRADE2, SW_GRADE3, SW_BLUR, SW_COUNT };   // switches of the game's final mix (PostFXMain) the mod can turn off
struct ShaderInfo { uint32_t hash = 0, len = 0; uint32_t tags = 0; int dofBool = -1, bokehBool = -1, godBool = -1, godTex = -1; int8_t sw[SW_COUNT] = {-1, -1, -1, -1, -1}; };
enum : uint32_t { kDofBlur = 1, kDofMix = 2, kLit = 4, kParticleVS = 8, kSkinned = 16, kFxaaPass = 32, kGodRayGen = 64, kGodRayApply = 128,
                  kBokehEarly = 256, kBokehLate = 512, kPlainPass = 1024, kPlaced = 2048, kScatter = 4096,
                  kVelocity = 8192, kVelBlur = 16384 };

static CRITICAL_SECTION s_cs;
static std::unordered_map<void*, ShaderInfo> s_ps;
static FILE* s_index = nullptr;

// Length in DWORDs of SM2/SM3 bytecode (version token .. end token), 0 when it does not look like it.
static uint32_t CodeLength(const DWORD* code) {
    if (!code) return 0;
    DWORD v = code[0];
    if ((v & 0xFFFE0000) != 0xFFFE0000 || ((v >> 8) & 0xFF) < 2) return 0;
    uint32_t i = 1;
    while (i < 1u << 20) {
        DWORD t = code[i];
        if (t == 0x0000FFFF) return i + 1;
        if ((t & 0xFFFF) == 0xFFFE) { i += 1 + (t >> 16); continue; }
        i += 1 + ((t >> 24) & 0xF);
    }
    return 0;
}

static void ParseCtab(const DWORD* code, uint32_t len, std::vector<CtabConst>& out) {
    for (uint32_t i = 1; i < len;) {
        DWORD t = code[i];
        if (t == 0x0000FFFF) break;
        if ((t & 0xFFFF) != 0xFFFE) { i += 1 + ((t >> 24) & 0xF); continue; }
        uint32_t n = t >> 16;
        if (n >= 7 && code[i + 1] == MAKEFOURCC('C', 'T', 'A', 'B')) {
            const uint8_t* base = (const uint8_t*)&code[i + 2];
            uint32_t size = (n - 1) * 4;
            const DWORD* h = (const DWORD*)base;
            uint32_t count = h[3], info = h[4];
            for (uint32_t c = 0; c < count && info + c * 20 + 20 <= size; ++c) {
                const uint8_t* ci = base + info + c * 20;
                uint32_t nameOff = *(const DWORD*)ci;
                CtabConst k;
                k.set = *(const WORD*)(ci + 4); k.reg = *(const WORD*)(ci + 6); k.count = *(const WORD*)(ci + 8);
                if (nameOff < size) k.name.assign((const char*)base + nameOff, strnlen((const char*)base + nameOff, size - nameOff));
                out.push_back(k);
            }
            return;
        }
        i += 1 + n;
    }
}

static uint32_t Fnv(const void* p, size_t n) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; ++i) { h ^= ((const uint8_t*)p)[i]; h *= 16777619u; }
    return h;
}

static ShaderInfo Describe(const DWORD* code, bool ps) {
    ShaderInfo s;
    s.len = CodeLength(code);
    if (!s.len) return s;
    s.hash = Fnv(code, s.len * 4);
    std::vector<CtabConst> k;
    ParseCtab(code, s.len, k);
    bool pixSize = false, texS0 = false, colorT = false, maskT = false, texelOff = false, focal = false, depthT = false, mix = false;
    for (auto& c : k) {
        if (ps) {   // the bokeh depth of field's own passes (PostFXBokehMask, ...MaskExpand, ...Near/FarSource, ...Blur, ...Blend)
            if (c.name == "ColorT") colorT = true;
            if (c.name == "MaskT") maskT = true;
            if (c.name == "vTexelOffset") texelOff = true;
            if (c.name == "vDOFFocalPlanes") focal = true;
            if (c.name == "DepthT") depthT = true;
            if (c.name == "bBokeh") mix = true;
            if (c.name == "kf4CoCConst" || c.name == "FarBokehT" || c.name == "NearBokehT") s.tags |= kBokehLate;
        }
        if (c.name.find("DOF") != std::string::npos) s.tags |= kDofBlur;
        if (c.name == "bDepthOfField" && c.set == 0) { s.tags |= kDofMix; s.dofBool = c.reg; }
        if (c.name == "bBokeh" && c.set == 0) s.bokehBool = c.reg;
        if (c.name == "bGodRays" && c.set == 0 && c.reg < 16) s.godBool = c.reg;
        if (ps && c.set == 0 && c.reg < 16) {
            static const char* kSw[SW_COUNT] = {"bGrain", "bColorization", "bColorizationBlendLUT", "bMonochrome", "bMotionBlur"};
            for (int i = 0; i < SW_COUNT; ++i) if (c.name == kSw[i]) s.sw[i] = (int8_t)c.reg;
        }
        // the god rays' own passes (PostFXGodRayDepthMask, ...Brighten, ...RadialBlur) and their separate apply pass
        if (ps && c.set == 2 && (c.name == "kf4MaskParam" || c.name == "kf4BrightenColor" || c.name == "kf4RadialParam0")) s.tags |= kGodRayGen;
        if (ps && c.set == 3 && c.name == "GodRayT" && c.reg < 16) { s.tags |= kGodRayApply; s.godTex = c.reg; }
        if ((c.name == "kf4ShadowParams" || c.name == "kPS_ShadowParams") && c.set == 2 && c.reg == 69) s.tags |= kLit;
        if (!ps && c.name == "kPTime") s.tags |= kParticleVS;
        if (!ps && c.name == "kf4Bones" && c.set == 2 && c.reg == 72) s.tags |= kSkinned;   // characters
        if (!ps && c.name == "kf4World0" && c.set == 2 && c.reg == 4) s.tags |= kPlaced;     // anything with a place of its own
        if (ps && c.name == "kPS_LightScatteringParameters") s.tags |= kScatter;             // light shafts of lamps
        if (ps && c.name == "kf2VelocityScales") s.tags |= kVelocity;                        // motion blur: how the picture moves,
        if (ps && c.name == "VelocityT") s.tags |= kVelBlur;                                 // and the blurred picture
        if (ps && c.name == "fDPixelSizePS") pixSize = true;
        if (ps && c.name == "Tex" && c.set == 3) texS0 = true;
    }
    if (ps && ((focal && depthT && !mix && k.size() <= 4) || (maskT && texelOff && !colorT))) s.tags |= kBokehEarly;
    if (ps && colorT && maskT && k.size() == 2) s.tags |= kBokehLate;
    // A plain pass with a texture "s0" and nothing else (PostFXDown2x2, PostFXGaussian3x3): the bokeh uses them too.
    if (ps && k.size() == 1 && k[0].name == "s0" && k[0].set == 3) s.tags |= kPlainPass;
    // The game's FXAA pass (PostFXFXAA.hlsl, three versions): the only pixel shaders with just a texture "Tex" and
    // the pixel size "fDPixelSizePS", and long. Its draw is where the game smooths edges, before the HUD.
    if (pixSize && texS0 && k.size() == 2 && s.len > 800) {
        s.tags |= kFxaaPass;
        Log("Anti-aliasing: the game's FXAA shader %08x", s.hash);
    }
    if (g_cfg.dbgShaderDump) {
        static int dumped = 0;
        if (dumped < 6000) {
            ++dumped;
            if (!s_index) {
                s_index = _wfopen((g_modDir + L"shaders.txt").c_str(), L"wb");
                CreateDirectoryW((g_modDir + L"shaders").c_str(), nullptr);
            }
            if (s_index) {
                static const char* sets[] = {"b", "i", "c", "s"};
                fprintf(s_index, "%s_%08x %u words:", ps ? "ps" : "vs", s.hash, s.len);
                for (auto& c : k) fprintf(s_index, " %s=%s%d%s", c.name.c_str(), c.set < 4 ? sets[c.set] : "?", c.reg,
                                          c.count > 1 ? ("+" + std::to_string(c.count)).c_str() : "");
                fprintf(s_index, "\n");
                fflush(s_index);
            }
            wchar_t f[MAX_PATH];
            swprintf(f, MAX_PATH, L"%lsshaders\\%ls_%08x.bin", g_modDir.c_str(), ps ? L"ps" : L"vs", s.hash);
            if (FILE* b = _wfopen(f, L"wb")) { fwrite(code, 4, s.len, b); fclose(b); }
        }
    }
    return s;
}

// ------------------------------------------------------------------ depth of field (debug counts)
static void* s_curPs = nullptr;
static BOOL s_psB[16];
static float s_psC[160][4];
static std::unordered_map<uint32_t, LONG> s_binds;
static LONG s_mixDraws = 0, s_dofOn = 0, s_bokehOn = 0;
static float s_focal[4], s_zbuf[4];
static void NoteBind(void* ps) {
    if (!g_cfg.dbgShaderDump) return;
    auto it = s_ps.find(ps);
    if (it != s_ps.end() && (it->second.tags & (kDofBlur | kDofMix))) ++s_binds[it->second.hash];
}
static int s_fxTest = 0;                   // debug: 12..14, what the sweep below leaves out
static ShaderInfo s_curInfo;
// Debug sweep (dbgFxKeys + F8): consecutive frames, each with one of these, so the same pose can be compared.
struct SweepStep { int fx; const char* name; };
static const SweepStep kSweep[] = {{0, "normal (HUD at the screen edges)"}, {14, "HUD in the middle 16:9"}, {12, "Web Rush view as the game draws it"}, {0, "normal again"}};
int FxSweepCount() { return (int)(sizeof(kSweep) / sizeof(kSweep[0])); }
const char* FxSweepSet(int i) {
    if (i < 0 || i >= FxSweepCount()) { s_fxTest = 0; return "done"; }
    s_fxTest = kSweep[i].fx;
    return kSweep[i].name;
}
static IDirect3DPixelShader9* s_curMix = nullptr;   // the current pixel shader is a final mix (has bBokeh)
static int s_curBokehReg = -1, s_curGodReg = -1;
static void NoteDraw() {
    if (!g_cfg.dbgShaderDump || !s_curPs) return;
    auto it = s_ps.find(s_curPs);
    if (it == s_ps.end() || !(it->second.tags & kDofMix)) return;
    ++s_mixDraws;
    if (it->second.dofBool >= 0 && s_psB[it->second.dofBool]) ++s_dofOn;
    if (it->second.bokehBool >= 0 && s_psB[it->second.bokehBool]) ++s_bokehOn;
    memcpy(s_focal, s_psC[136], 16); memcpy(s_zbuf, s_psC[137], 16);
}
// ------------------------------------------------------------------ what the game has set
static float s_vsC[256][4];
static IDirect3DBaseTexture9* s_texS[4];     // textures on stages 0..3
typedef HRESULT (WINAPI* SetVSF_t)(IDirect3DDevice9*, UINT, const float*, UINT);
static SetVSF_t o_SetVSF;
// The mod's own passes in the middle of the game's frame (the anti-aliasing that replaces the game's FXAA draw):
// while g_modDraw is set the hooks pass calls straight on and keep nothing, so what they know of the game's state
// is still right once the pass has put the game's state back.
volatile bool g_modDraw = false;
static HRESULT WINAPI Hk_SetVSF(IDirect3DDevice9* d, UINT start, const float* f, UINT n) {
    if (g_modDraw) return o_SetVSF(d, start, f, n);
    if (f) for (UINT i = 0; i < n && start + i < 256; ++i) memcpy(s_vsC[start + i], f + i * 4, 16);
    return o_SetVSF(d, start, f, n);
}
typedef HRESULT (WINAPI* SetDS_t)(IDirect3DDevice9*, IDirect3DSurface9*);
static SetDS_t o_SetDS;
static bool s_dsAtlas = false;            // the bound depth buffer is the shadow map
static HRESULT WINAPI Hk_SetDS(IDirect3DDevice9* d, IDirect3DSurface9* ds) {
    if (g_modDraw) return o_SetDS(d, ds);
    s_dsAtlas = false;
    if (ds) { D3DSURFACE_DESC dd; if (SUCCEEDED(ds->GetDesc(&dd))) { int S = GameShadowSize(); s_dsAtlas = S > 0 && (int)dd.Width == S && (int)dd.Height == S; } }
    return o_SetDS(d, ds);
}

static void FlareKeys();
static void FlareLogFrame();
static void FxKeys() {
    if (!g_cfg.dbgFxKeys || (GetAsyncKeyState(VK_CONTROL) & 0x8000) || (GetAsyncKeyState(VK_SHIFT) & 0x8000)) return;
    static bool f4 = false;
    bool k4 = (GetAsyncKeyState(VK_F4) & 0x8000) != 0;
    if (k4 && !f4) { g_dbgFreeze = !g_dbgFreeze; Log("Debug freeze %s", g_dbgFreeze ? "on" : "off"); }
    f4 = k4;
}
static void HudEdgesPresent();
static void CharFrame();
static void GpuKeys();
static void BokehFrame();
void WorldLogFrame();
void MotionFrame();
void ShadersPresent() { MotionFrame(); WorldLogFrame(); CharFrame(); GpuKeys(); BokehFrame(); if (g_cfg.dbgFxKeys) FlareKeys(); FlareLogFrame(); HudEdgesPresent(); }   // render thread, each Present
void ShadersFrame() {
    FxKeys();
    if (!g_cfg.dbgShaderDump) return;
    static DWORD last = 0;
    if (GetTickCount() - last < 2000) return;
    last = GetTickCount();
    std::string b;
    for (auto& kv : s_binds) { char t[40]; snprintf(t, 40, " %08x:%ld", kv.first, kv.second); b += t; }
    Log("Shaders: %zu pixel shaders; DOF-related binds in 2 s:%s; final mix draws %ld, bDepthOfField on %ld, bBokeh on %ld; focal %.2f %.2f %.2f %.2f zbuf %.3f %.3f (setting %s)",
        s_ps.size(), b.c_str(), s_mixDraws, s_dofOn, s_bokehOn, s_focal[0], s_focal[1], s_focal[2], s_focal[3], s_zbuf[0], s_zbuf[1], g_cfg.dof ? "on" : "off");
    s_binds.clear(); s_mixDraws = s_dofOn = s_bokehOn = 0;
}

// ------------------------------------------------------------------ lens flares
// The lens flares (the blue streak lines and star flares on lights indoors, and the flares in the city) are
// particles the levels place by those lights (VFXPart_FlareInterior...), drawn with the game's ordinary particle
// shaders, so they are told apart by their texture. With lensFlare off, blended draws with a flare texture are
// skipped.
// Debug (dbgFxKeys): Ctrl+F3 lists one frame's blended draws by shader and texture (with the hashes); Ctrl+F5 /
// Ctrl+F6 skip one of those groups at a time (next / previous), Ctrl+F7 skips every particle draw.
typedef HRESULT (WINAPI* SetTex_t)(IDirect3DDevice9*, DWORD, IDirect3DBaseTexture9*);
typedef HRESULT (WINAPI* SetVS_t)(IDirect3DDevice9*, IDirect3DVertexShader9*);
static SetTex_t o_SetTex; static SetVS_t o_SetVS;
static IDirect3DBaseTexture9* s_tex0 = nullptr;
static std::unordered_map<void*, ShaderInfo> s_vs;
static ShaderInfo s_curVsInfo;
static DWORD s_rsBlend = 0, s_rsSrc = 2, s_rsDst = 1, s_rsZWrite = 1;
static std::unordered_map<void*, uint32_t> s_texHash;      // texture -> contents hash (0: not readable)
// The lens flare textures, by the hash of their top level as the game uploads it (the same bytes as the DDS in
// the game's packages, so the list was made from those): for each, the full-size texture and the ones the lower
// texture qualities load (one and two mip levels down), with all its levels or one.
//   VFXFlareBlue_DA and VFXFlareYlw_DA (blue and yellow streak lines), VFXGlowFlare_DA and VFXGlowFlareA_D (star
//   flares), VFXLensFlare_DA (flare with ghosts), and the first game's two in the city, VFXLensFlareHalo_D and
//   VFXGlowFlare2_D. (VFXFlareVertical_D is not one: it is the glow of the Web Rush targets.)
static const uint32_t kFlareTex[] = {
    0x6e533d9d, 0x80e1b8b0, 0xf3c099e9, 0xd717615b, 0x1cc70f54, 0xdc23301f,   // VFXFlareBlue_DA 256x32
    0xa2b06e83, 0x4a91ca8e, 0x6191d366, 0x61cdf8c4, 0xc5ecc325, 0xcbb4698a,   // VFXFlareYlw_DA 256x32
    0x3903c01b, 0xf3acb215, 0x617504ac, 0x0a6e343f, 0x6ae3f3c7, 0x3d509b13,   // VFXGlowFlare_DA 256x256
    0x392049fd, 0x094cff2e, 0x07c0ec91, 0x85fbe1b5, 0xd23f622e, 0xe53d67ff,   // VFXGlowFlareA_D 128x128
    0xc64760c4, 0x65a04d3f, 0x945b2a40, 0x31f5dea4, 0x4d23564f, 0x1f1ed6da,   // VFXLensFlare_DA 256x128
    0x3518777a, 0x2a7161fc, 0xe5c4f567, 0xaaa08f60, 0x7c863d10, 0x01378c04,   // VFXLensFlareHalo_D 256x256
    0xe2109354, 0xdce2d3ee, 0x4eb403bd, 0x417a394e, 0x5f7ee89a, 0x39436526};  // VFXGlowFlare2_D 256x256
static bool IsFlareTex(uint32_t h) { for (uint32_t f : kFlareTex) if (h && f == h) return true; return false; }
// The contents hash is taken when the game fills a texture's top level (its own lock of the whole level, before
// it unlocks it), so the mod never locks a texture itself. Only managed textures of the flare textures' sizes are
// hashed (256x32, 256x128 and 256x256, and one and two mip levels down): hashing every texture up to 512x512 cost the game
// time on each texture streamed in, which in the city, while swinging, is hundreds a second.
static bool FlareSize(UINT w, UINT h) {
    return (w == 256 && (h == 32 || h == 128 || h == 256)) || (w == 128 && (h == 16 || h == 64 || h == 128)) || (w == 64 && (h == 8 || h == 32 || h == 64)) ||
           (w == 32 && h == 32);
}
static void TexInfo(IDirect3DBaseTexture9* bt, char* info, size_t infoLen) {
    snprintf(info, infoLen, "?");
    if (!bt || bt->GetType() != D3DRTYPE_TEXTURE) return;
    auto* t = (IDirect3DTexture9*)bt;
    D3DSURFACE_DESC d0;
    if (FAILED(t->GetLevelDesc(0, &d0))) return;
    char f[8] = {};
    if ((DWORD)d0.Format > 0xffff) memcpy(f, &d0.Format, 4); else snprintf(f, sizeof(f), "%d", (int)d0.Format);
    snprintf(info, infoLen, "%ux%u %s levels %lu pool %d usage 0x%lx", d0.Width, d0.Height, f, t->GetLevelCount(), (int)d0.Pool, d0.Usage);
}
static bool HashCandidate(IDirect3DTexture9* t, D3DSURFACE_DESC* out) {
    D3DSURFACE_DESC d;
    if (!t || FAILED(t->GetLevelDesc(0, &d))) return false;
    if (d.Pool != D3DPOOL_MANAGED || !(FlareSize(d.Width, d.Height) || ((g_cfg.dbgFxKeys || g_cfg.dbgPerf == 2) && d.Width <= 512 && d.Height <= 512 && d.Width >= 4 && d.Height >= 4))) return false;
    *out = d;
    return true;
}
static uint32_t HashBits(const D3DSURFACE_DESC& d, DWORD levels, const void* bits, INT pitch) {
    uint32_t fmt = (uint32_t)d.Format, rows = d.Height, rowBytes;
    bool dxt1 = fmt == MAKEFOURCC('D', 'X', 'T', '1'), dxt = dxt1 || fmt == MAKEFOURCC('D', 'X', 'T', '2') || fmt == MAKEFOURCC('D', 'X', 'T', '3') ||
               fmt == MAKEFOURCC('D', 'X', 'T', '4') || fmt == MAKEFOURCC('D', 'X', 'T', '5') || fmt == MAKEFOURCC('A', 'T', 'I', '2');
    if (dxt) { rows = (d.Height + 3) / 4; rowBytes = (d.Width + 3) / 4 * (dxt1 ? 8 : 16); }
    else {
        uint32_t bpp = 4;
        switch (d.Format) {
            case D3DFMT_A8: case D3DFMT_L8: case D3DFMT_P8: bpp = 1; break;
            case D3DFMT_A8L8: case D3DFMT_R5G6B5: case D3DFMT_A1R5G5B5: case D3DFMT_X1R5G5B5: case D3DFMT_A4R4G4B4: case D3DFMT_L16: case D3DFMT_R16F: bpp = 2; break;
            case D3DFMT_A16B16G16R16: case D3DFMT_A16B16G16R16F: case D3DFMT_G32R32F: bpp = 8; break;
            case D3DFMT_A32B32G32R32F: bpp = 16; break;
            default: break;
        }
        rowBytes = d.Width * bpp;
    }
    if (pitch > 0 && (uint32_t)pitch < rowBytes) rowBytes = (uint32_t)pitch;
    uint32_t h = 2166136261u;
    auto mix = [&](const void* p, size_t len) { const uint8_t* b = (const uint8_t*)p; for (size_t i = 0; i < len; ++i) { h ^= b[i]; h *= 16777619u; } };
    uint32_t hdr[4] = {d.Width, d.Height, fmt, levels};
    mix(hdr, sizeof(hdr));
    for (uint32_t y = 0; y < rows; ++y) mix((const uint8_t*)bits + (size_t)y * pitch, rowBytes);
    return h ? h : 1;
}
static CRITICAL_SECTION s_texCs;
struct PendLock { IDirect3DTexture9* tex; void* bits; INT pitch; };
static std::unordered_map<void*, PendLock> s_pendLock;   // texture or its top surface -> the game's lock of the top level
static uint32_t CachedTexHash(IDirect3DBaseTexture9* t) {
    EnterCriticalSection(&s_texCs);
    auto it = s_texHash.find(t);
    uint32_t h = it != s_texHash.end() ? it->second : 0;
    LeaveCriticalSection(&s_texCs);
    return h;
}
static bool s_texHooks = false;
void FlareTextureCreated(void* t) {   // a new texture where an old one was: it gets its hash when it is filled
    if (!s_texHooks) return;
    EnterCriticalSection(&s_texCs); s_texHash.erase(t); LeaveCriticalSection(&s_texCs);
}
typedef HRESULT (WINAPI* TexLock_t)(IDirect3DTexture9*, UINT, D3DLOCKED_RECT*, const RECT*, DWORD);
typedef HRESULT (WINAPI* TexUnlock_t)(IDirect3DTexture9*, UINT);
typedef HRESULT (WINAPI* SurfLock_t)(IDirect3DSurface9*, D3DLOCKED_RECT*, const RECT*, DWORD);
typedef HRESULT (WINAPI* SurfUnlock_t)(IDirect3DSurface9*);
static TexLock_t o_TexLock; static TexUnlock_t o_TexUnlock; static SurfLock_t o_SurfLock; static SurfUnlock_t o_SurfUnlock;
static void NotePending(void* key, IDirect3DTexture9* t, const D3DLOCKED_RECT* r) {
    EnterCriticalSection(&s_texCs); s_pendLock[key] = {t, r->pBits, r->Pitch}; LeaveCriticalSection(&s_texCs);
}
static void FinishPending(void* key) {
    PendLock p{};
    EnterCriticalSection(&s_texCs);
    auto it = s_pendLock.find(key);
    if (it != s_pendLock.end()) { p = it->second; s_pendLock.erase(it); }
    LeaveCriticalSection(&s_texCs);
    if (!p.tex || !p.bits) return;
    if (ButtonsCandidate(p.tex)) { ButtonsFilled(p.tex, p.bits, p.pitch); return; }   // the fonts' button pictures
    D3DSURFACE_DESC d;
    if (!HashCandidate(p.tex, &d)) return;
    PerfScope ph(PF_TEXHASH, (int64_t)d.Width * d.Height);
    uint32_t h = HashBits(d, p.tex->GetLevelCount(), p.bits, p.pitch);
    EnterCriticalSection(&s_texCs); s_texHash[p.tex] = h; LeaveCriticalSection(&s_texCs);
}
static HRESULT WINAPI Hk_TexLock(IDirect3DTexture9* t, UINT lv, D3DLOCKED_RECT* r, const RECT* rc, DWORD f) {
    HRESULT hr;
    { PerfScope pl(PF_TEXLOCK); hr = o_TexLock(t, lv, r, rc, f); }
    D3DSURFACE_DESC d;
    if (SUCCEEDED(hr) && lv == 0 && !rc && r && !(f & D3DLOCK_READONLY) && (HashCandidate(t, &d) || ButtonsCandidate(t))) NotePending(t, t, r);
    return hr;
}
static HRESULT WINAPI Hk_TexUnlock(IDirect3DTexture9* t, UINT lv) {
    if (lv == 0) FinishPending(t);
    return o_TexUnlock(t, lv);
}
static const GUID kIID_Tex9 = {0x85c31227, 0x3de5, 0x4f00, {0x9b, 0x3a, 0xf1, 0x1a, 0xc3, 0x8c, 0x18, 0xb5}};
static HRESULT WINAPI Hk_SurfLock(IDirect3DSurface9* s, D3DLOCKED_RECT* r, const RECT* rc, DWORD f) {
    HRESULT hr;
    { PerfScope pl(PF_TEXLOCK); hr = o_SurfLock(s, r, rc, f); }
    if (SUCCEEDED(hr) && !rc && r && !(f & D3DLOCK_READONLY)) {
        IDirect3DTexture9* t = nullptr;
        if (SUCCEEDED(s->GetContainer(kIID_Tex9, (void**)&t)) && t) {
            D3DSURFACE_DESC d, sd;
            IDirect3DSurface9* top = nullptr;
            bool font = ButtonsCandidate(t) && SUCCEEDED(t->GetLevelDesc(0, &d));   // a font: d is its top level
            if ((font || HashCandidate(t, &d)) && SUCCEEDED(s->GetDesc(&sd)) && sd.Width == d.Width && sd.Height == d.Height) NotePending(s, t, r);
            (void)top;
            t->Release();
        }
    }
    return hr;
}
static HRESULT WINAPI Hk_SurfUnlock(IDirect3DSurface9* s) {
    FinishPending(s);
    return o_SurfUnlock(s);
}
static void TexHooksInstall(IDirect3DDevice9* dev) {
    IDirect3DTexture9* t = nullptr;
    if (FAILED(dev->CreateTexture(8, 8, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &t, nullptr)) || !t) { Log("Lens flares: no texture to hook"); return; }
    void* p;
    if ((p = VtableHook(t, 19, (void*)&Hk_TexLock))) o_TexLock = (TexLock_t)p;
    if ((p = VtableHook(t, 20, (void*)&Hk_TexUnlock))) o_TexUnlock = (TexUnlock_t)p;
    IDirect3DSurface9* s = nullptr;
    if (SUCCEEDED(t->GetSurfaceLevel(0, &s)) && s) {
        if ((p = VtableHook(s, 13, (void*)&Hk_SurfLock))) o_SurfLock = (SurfLock_t)p;
        if ((p = VtableHook(s, 14, (void*)&Hk_SurfUnlock))) o_SurfUnlock = (SurfUnlock_t)p;
        s->Release();
    }
    t->Release();
    s_texHooks = o_TexLock && o_TexUnlock && o_SurfLock && o_SurfUnlock;
    Log("Lens flares: texture uploads %s", s_texHooks ? "hashed" : "not hooked");
}
static bool IsParticleDraw() { return (s_curVsInfo.tags & kParticleVS) != 0; }
// census (debug)
// The vertices of the draw being made (set by the draw hooks): which part of the vertex buffer, or the caller's data.
struct DrawVerts { int kind = 0; UINT first = 0, count = 0; const void* up = nullptr; UINT upStride = 0; };
static DrawVerts s_dv;
static UINT PrimVerts(D3DPRIMITIVETYPE t, UINT n) {
    switch (t) { case D3DPT_TRIANGLELIST: return n * 3; case D3DPT_TRIANGLESTRIP: case D3DPT_TRIANGLEFAN: return n + 2;
                 case D3DPT_LINELIST: return n * 2; case D3DPT_LINESTRIP: return n + 1; default: return n; }
}
// The draw's own extent (its vertices' positions, before the world matrix): HUD pieces are drawn from their anchor,
// and a piece can reach far from it (a tutorial box beside the button prompt it hangs from). Read only from vertex
// buffers the CPU may read (managed, system memory, or not write-only) or from the caller's data; static buffers are
// remembered for a while.
struct BoxKey { void* vb; UINT start, size; bool operator==(const BoxKey& o) const { return vb == o.vb && start == o.start && size == o.size; } };
struct BoxKeyHash { size_t operator()(const BoxKey& k) const { return (size_t)k.vb ^ ((size_t)k.start * 2654435761u) ^ ((size_t)k.size << 7); } };
struct Box { bool ok; float lo[3], hi[3]; };
static std::unordered_map<BoxKey, Box, BoxKeyHash> s_boxes;
static DWORD s_boxesAt = 0;
static bool DrawBox(IDirect3DDevice9* d, float lo[3], float hi[3], bool flat = false) {      // flat: places on the screen, worked out by the game
    if (!s_dv.kind || !s_dv.count || s_dv.count > 65536) return false;
    int posOff = -1, posStream = 0, posType = -1;
    IDirect3DVertexDeclaration9* decl = nullptr;
    if (SUCCEEDED(d->GetVertexDeclaration(&decl)) && decl) {
        D3DVERTEXELEMENT9 el[MAXD3DDECLLENGTH]; UINT n = 0;
        if (SUCCEEDED(decl->GetDeclaration(el, &n)))
            for (UINT i = 0; i < n && el[i].Stream != 0xff; ++i)
                if (el[i].Usage == (flat ? D3DDECLUSAGE_POSITIONT : D3DDECLUSAGE_POSITION) && el[i].UsageIndex == 0) { posOff = el[i].Offset; posStream = el[i].Stream; posType = el[i].Type; break; }
        decl->Release();
    } else {
        DWORD fvf = 0;
        if (SUCCEEDED(d->GetFVF(&fvf)) && (fvf & D3DFVF_POSITION_MASK) == (flat ? D3DFVF_XYZRHW : D3DFVF_XYZ)) { posOff = 0; posType = D3DDECLTYPE_FLOAT3; }
    }
    if (posOff < 0 || (posType != D3DDECLTYPE_FLOAT2 && posType != D3DDECLTYPE_FLOAT3 && posType != D3DDECLTYPE_FLOAT4)) return false;
    int comps = posType == D3DDECLTYPE_FLOAT2 ? 2 : 3;
    auto scan = [&](const uint8_t* base, UINT stride) {
        for (int k = 0; k < 3; ++k) { lo[k] = 1e30f; hi[k] = -1e30f; }
        for (UINT i = 0; i < s_dv.count; ++i) {
            const float* v = (const float*)(base + (size_t)i * stride + posOff);
            for (int k = 0; k < 3; ++k) { float x = k < comps ? v[k] : 0.f; if (x < lo[k]) lo[k] = x; if (x > hi[k]) hi[k] = x; }
        }
        return lo[0] <= hi[0] && fabsf(lo[0]) < 1e6f && fabsf(hi[0]) < 1e6f;
    };
    if (s_dv.kind == 3) return posStream == 0 && s_dv.up && s_dv.upStride && scan((const uint8_t*)s_dv.up, s_dv.upStride);
    IDirect3DVertexBuffer9* vb = nullptr; UINT off = 0, stride = 0;
    if (FAILED(d->GetStreamSource(posStream, &vb, &off, &stride)) || !vb) return false;
    D3DVERTEXBUFFER_DESC vd;
    bool ok = false;
    if (SUCCEEDED(vb->GetDesc(&vd)) && stride) {
        UINT start = off + s_dv.first * stride, size = s_dv.count * stride;
        bool readable = vd.Pool == D3DPOOL_MANAGED || vd.Pool == D3DPOOL_SYSTEMMEM || !(vd.Usage & D3DUSAGE_WRITEONLY);
        bool keep = !(vd.Usage & D3DUSAGE_DYNAMIC);
        if (GetTickCount() - s_boxesAt > 10000) { s_boxes.clear(); s_boxesAt = GetTickCount(); }
        BoxKey key{vb, start, size};
        auto it = keep ? s_boxes.find(key) : s_boxes.end();
        if (it != s_boxes.end()) {
            ok = it->second.ok; memcpy(lo, it->second.lo, 12); memcpy(hi, it->second.hi, 12);
        } else if (readable && (UINT64)start + size <= vd.Size) {
            void* p = nullptr;
            if (SUCCEEDED(vb->Lock(start, size, &p, D3DLOCK_READONLY)) && p) { ok = scan((const uint8_t*)p, stride); vb->Unlock(); }
            if (keep) { Box b; b.ok = ok; memcpy(b.lo, lo, 12); memcpy(b.hi, hi, 12); s_boxes[key] = b; }
        }
    }
    vb->Release();
    return ok;
}
struct FlareGroup { uint32_t ps, vs; void* tex; DWORD src, dst; bool particle; int draws; DWORD blend = 0; float dEye = 1e9f; float c[8][4] = {};
                    float zn = 0, zf = 0, oxMin = 9, oxMax = -9, cxMin = 9, cxMax = -9; int boxes = 0; };
// The camera a draw uses, from its view-projection rows (c2 = A c3 - A n in D3D's perspective): near and far plane.
// The HUD and loading screens use near 0.01, far 15.3; menus far 100; the world near 0.1, far 800 (log, patches.cpp).
static bool ViewNearFar(float* zn, float* zf) {
    const float* z = s_vsC[2]; const float* w = s_vsC[3];
    float ww = w[0] * w[0] + w[1] * w[1] + w[2] * w[2];
    if (ww < 1e-8f) {                                      // a flat camera: depth runs from near to far along its direction
        float a = sqrtf(z[0] * z[0] + z[1] * z[1] + z[2] * z[2]);
        if (a < 1e-6f || fabsf(w[3] - 1.f) > 1e-4f) return false;
        const float* e = s_vsC[15];
        *zn = -(z[0] * e[0] + z[1] * e[1] + z[2] * e[2] + z[3]) / a; *zf = *zn + 1.f / a;
        return *zn > 0.f;
    }
    float A = (z[0] * w[0] + z[1] * w[1] + z[2] * w[2]) / ww;
    if (!(A > 1.0000001f)) return false;
    float n = (A * w[3] - z[3]) / A;
    *zn = n; *zf = A * n / (A - 1.f);
    return n > 0.f;
}
// Where the draw's world origin lands across the screen (-1 left edge .. 1 right edge).
static bool OriginNdcX(float* x) {
    float p[4] = {s_vsC[4][3], s_vsC[5][3], s_vsC[6][3], 1.f};
    float cx = 0, cw = 0;
    for (int i = 0; i < 4; ++i) { cx += s_vsC[0][i] * p[i]; cw += s_vsC[3][i] * p[i]; }
    if (!(cw > 1e-6f)) return false;
    *x = cx / cw; return true;
}
// Where the middle of the draw's own extent lands across the screen; *box says whether its vertices could be read
// (if not, the anchor is used).
static bool PieceNdcX(IDirect3DDevice9* d, float* x, bool* box) {
    float lo[3], hi[3];
    *box = DrawBox(d, lo, hi);
    if (!*box) return OriginNdcX(x);
    float c[4] = {(lo[0] + hi[0]) * 0.5f, (lo[1] + hi[1]) * 0.5f, (lo[2] + hi[2]) * 0.5f, 1.f}, w[4];
    for (int r = 0; r < 3; ++r) w[r] = s_vsC[4 + r][0] * c[0] + s_vsC[4 + r][1] * c[1] + s_vsC[4 + r][2] * c[2] + s_vsC[4 + r][3];
    w[3] = 1.f;
    float cx = 0, cw = 0;
    for (int i = 0; i < 4; ++i) { cx += s_vsC[0][i] * w[i]; cw += s_vsC[3][i] * w[i]; }
    if (!(cw > 1e-6f)) return OriginNdcX(x);
    *x = cx / cw; return true;
}
// How far the draw's world origin (kf4World / kWorld rows c4..c6, .w) is from the camera (kf4EyePos c15): the
// game keeps its full-screen effects (Web Rush, spider-sense) in front of the camera, at its position.
static float EyeDist() {
    float dx = s_vsC[4][3] - s_vsC[15][0], dy = s_vsC[5][3] - s_vsC[15][1], dz = s_vsC[6][3] - s_vsC[15][2];
    return sqrtf(dx * dx + dy * dy + dz * dz);
}
// Speed probe (debug): the skinned draw nearest the camera this frame (Spider-Man, when the camera follows him).
static float s_charPos[3], s_charEye[3], s_charD = 1e30f;
void ProbeChar(const float* pos, const float* eye);
static void CharNote() {
    if (!g_cfg.dbgSpeedProbe || !(s_curVsInfo.tags & kSkinned)) return;
    float d = EyeDist();
    if (d < s_charD && d > 0.3f) { s_charD = d; s_charPos[0] = s_vsC[4][3]; s_charPos[1] = s_vsC[5][3]; s_charPos[2] = s_vsC[6][3]; memcpy(s_charEye, s_vsC[15], 12); }
}
static void CharFrame() {
    if (!g_cfg.dbgSpeedProbe) return;
    if (s_charD < 1e29f) ProbeChar(s_charPos, s_charEye);
    s_charD = 1e30f;
}
static int s_flLog = 0;                   // 1 armed, 2 this frame
static std::vector<FlareGroup> s_flGroups, s_flLast;
static int s_flSkip = -1;                 // index into s_flLast
static bool s_flSkipAllParticles = false;
static void FlareLogDraw(IDirect3DDevice9* d) {
    if (s_flLog != 2) return;
    if (s_curVsInfo.hash == 0x56e8a170u || s_curVsInfo.hash == 0xcf30affdu) {
        float lo[3] = {}, hi[3] = {}; bool f = DrawBox(d, lo, hi, true), n = !f && DrawBox(d, lo, hi); D3DVIEWPORT9 v = {}; d->GetViewport(&v);
        IDirect3DVertexBuffer9* vb = nullptr; UINT o = 0, st = 0; D3DVERTEXBUFFER_DESC vd = {}; d->GetStreamSource(0, &vb, &o, &st); if (vb) { vb->GetDesc(&vd); vb->Release(); }
        Log("  flat draw ps %08x vs %08x kind %d count %u %s %.3f %.3f .. %.3f %.3f, view %lu %lu %lux%lu, buffer usage %lx pool %d stride %u", s_curInfo.hash, s_curVsInfo.hash, s_dv.kind, s_dv.count,
            f ? "placed" : n ? "in space" : "not readable", lo[0], lo[1], hi[0], hi[1], v.X, v.Y, v.Width, v.Height, vd.Usage, vd.Pool, st);
    }
    float de = EyeDist();
    float zn = 0, zf = 0, ox = 0;
    bool nf = ViewNearFar(&zn, &zf), hud = nf && zn < 0.03f && zf < 1000.f, hasX = OriginNdcX(&ox);
    if (!s_rsBlend && !(de < 1.f) && !hud) return;   // blended draws, anything kept at the camera, the HUD camera's
    for (auto& g : s_flGroups)
        if (g.ps == s_curInfo.hash && g.vs == s_curVsInfo.hash && g.tex == s_tex0 && g.src == s_rsSrc && g.dst == s_rsDst && g.blend == s_rsBlend &&
            fabsf(g.zf - zf) < 0.5f && fabsf(g.zn - zn) < 0.0003f) {
            ++g.draws; if (de < g.dEye) g.dEye = de;
            if (hasX) { if (ox < g.oxMin) g.oxMin = ox; if (ox > g.oxMax) g.oxMax = ox; }
            if (hud) { float cx; bool bx; if (PieceNdcX(d, &cx, &bx)) { if (cx < g.cxMin) g.cxMin = cx; if (cx > g.cxMax) g.cxMax = cx; } g.boxes += bx; }
            return;
        }
    FlareGroup g{s_curInfo.hash, s_curVsInfo.hash, s_tex0, s_rsSrc, s_rsDst, IsParticleDraw(), 1};
    g.blend = s_rsBlend; g.dEye = de; g.zn = zn; g.zf = zf;
    if (hasX) g.oxMin = g.oxMax = ox;
    if (hud) { float cx; bool bx; if (PieceNdcX(d, &cx, &bx)) g.cxMin = g.cxMax = cx; g.boxes = bx; }
    memcpy(g.c, s_vsC, 7 * 16); memcpy(g.c[7], s_vsC[15], 16);
    s_flGroups.push_back(g);
}
static void FlareLogFrame() {
    if (s_flLog == 2) {
        Log("Blended draws: %zu groups", s_flGroups.size());
        void ViewsLog(); ViewsLog();
        int i = 0;
        for (auto& g : s_flGroups) {
            char info[160] = "no texture";
            if (g.tex) TexInfo((IDirect3DBaseTexture9*)g.tex, info, sizeof(info));
            uint32_t h = g.tex ? CachedTexHash((IDirect3DBaseTexture9*)g.tex) : 0;
            Log("  [%d] %d draws: ps %08x vs %08x%s blend %s%lu/%lu tex %p %s hash %08x%s eye %.3f%s view %.4f..%.1f x %.3f..%.3f", i++, g.draws, g.ps, g.vs, g.particle ? " (particle)" : "",
                g.blend ? "" : "OFF ", g.src, g.dst, g.tex, info, h, IsFlareTex(h) ? " LENS FLARE" : "", g.dEye, g.dEye < 0.05f ? " AT CAMERA" : "",
                g.zn, g.zf, g.oxMin, g.oxMax);
            if (g.zf > 0.f && g.zn < 0.03f && g.zf < 1000.f) { auto len = [](const float* v) { return sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }; Log("      shape %.3f, piece x %.3f..%.3f (%d of %d from their vertices), eye %.3f %.3f %.3f", len(g.c[1]) / std::max(1e-6f, len(g.c[0])), g.cxMin, g.cxMax, g.boxes, g.draws, g.c[7][0], g.c[7][1], g.c[7][2]); }
            if (g.dEye < 1.f)
                for (int r = 0; r < 8; ++r) Log("      c%-2d %10.4f %10.4f %10.4f %10.4f", r < 7 ? r : 15, g.c[r][0], g.c[r][1], g.c[r][2], g.c[r][3]);
        }
        s_flLast = s_flGroups; s_flGroups.clear(); s_flLog = 0; s_flSkip = -1;
    } else if (s_flLog == 1) s_flLog = 2;
}
// The sun's flare in the city: sprites the game keeps within 10 m of the camera, on the line from the sun through the middle
// of the picture (ps 3db9e21c, added to the picture): 0 and 1 the ghosts, 2 the red glow, 3 the orange lines, 4 the sun's
// own glow, 5 a haze, 6 the long streak.
static volatile int g_sunSkip = 0;        // debug: which of them to leave out
void SunSkipSet(int m) { g_sunSkip = m; }
static int SunFlare() {
    if (s_curInfo.hash != 0x3db9e21cu || (s_curVsInfo.hash != 0x062bd097u && s_curVsInfo.hash != 0x22b655f8u) || !s_rsBlend || s_rsDst != D3DBLEND_ONE || !s_tex0) return -1;
    float zn, zf, de = EyeDist();
    if (!(de > 1.5f && de < 10.05f) || !ViewNearFar(&zn, &zf) || zn < 0.05f || zf < 1000.f || s_tex0->GetType() != D3DRTYPE_TEXTURE) return -1;
    static const uint32_t kSun[] = {0xf016bc73, 0x4ee8a9a4, 0x366cafdb, 0xb5993fea, 0x4f41180f};
    const uint32_t h = CachedTexHash(s_tex0);
    for (int i = 0; i < 5; ++i) if (h == kSun[i]) return i;
    D3DSURFACE_DESC sd;
    if (SUCCEEDED(((IDirect3DTexture9*)s_tex0)->GetLevelDesc(0, &sd)) && sd.Format == D3DFMT_DXT1) {
        if (sd.Width == 512 && sd.Height == 512) return 5;
        if (sd.Width == 1024 && sd.Height == 128) return 6;
    }
    return -1;
}
static bool FlareSkip() {
    if (g_sunSkip) { int k = SunFlare(); if (k >= 0 && (g_sunSkip >> k & 1)) return true; }
    if (s_flSkipAllParticles && IsParticleDraw()) return true;
    if (s_flSkip >= 0 && s_flSkip < (int)s_flLast.size()) {
        const FlareGroup& g = s_flLast[s_flSkip];
        if (g.ps == s_curInfo.hash && g.tex == s_tex0 && g.vs == s_curVsInfo.hash) return true;
    }
    if (g_cfg.lensFlare || !s_tex0 || !s_rsBlend) return false;
    if (int k = SunFlare(); k >= 0) return k != 4;         // its warm glow stays: that is the sun itself
    return IsFlareTex(CachedTexHash(s_tex0));
}
// Ctrl+F8 (after Ctrl+F3): one frame with nothing skipped, then one frame without each listed group in turn, then
// one with nothing skipped again, each saved whole (960x540, before TAA) as cap_fl<set>_<i>.raw.
static int s_flSweep = -2, s_flSweepSet = 0;
void PostFxCaptureSmall(IDirect3DDevice9* dev, const wchar_t* name);
void FlareSweepCapture(IDirect3DDevice9* dev) {
    if (s_flSweep < -1) return;
    wchar_t nm[64]; swprintf(nm, 64, L"cap_fl%d_%02d.raw", s_flSweepSet, s_flSweep + 1);
    PostFxCaptureSmall(dev, nm);
    int n = (int)s_flLast.size();
    ++s_flSweep;
    if (s_flSweep > n) { s_flSweep = -2; s_flSkip = -1; Log("Flare sweep %d done (%d groups)", s_flSweepSet, n); return; }
    s_flSkip = s_flSweep < n ? s_flSweep : -1;
}
extern std::vector<std::pair<uint32_t, uint32_t>> g_ovDbgSet;
void DrawListNow() { if (!s_flLog) s_flLog = 1; }                      // debug (remote): the blended draw list to the log
void DrawSkipSet(int i) { s_flSkip = i; }
static void FlareKeys() {
    if (!g_cfg.dbgFxKeys || !(GetAsyncKeyState(VK_CONTROL) & 0x8000)) return;
    static bool f10 = false, f11 = false;   // Ctrl+F10: the group chosen with Ctrl+F5/F6 is a screen effect; Ctrl+F11: none
    bool k10 = (GetAsyncKeyState(VK_F10) & 0x8000) != 0, k11 = (GetAsyncKeyState(VK_F11) & 0x8000) != 0;
    if (k10 && !f10 && s_flSkip >= 0 && s_flSkip < (int)s_flLast.size()) {
        g_ovDbgSet.push_back({s_flLast[s_flSkip].ps, s_flLast[s_flSkip].vs});
        Log("Debug screen effect: group [%d] ps %08x vs %08x (%zu marked)", s_flSkip, s_flLast[s_flSkip].ps, s_flLast[s_flSkip].vs, g_ovDbgSet.size());
        s_flSkip = -1;
    }
    if (k11 && !f11) { g_ovDbgSet.clear(); Log("Debug screen effects: none marked"); }
    f10 = k10; f11 = k11;
    static bool f3 = false, f5 = false, f6 = false, f7 = false;
    bool k3 = (GetAsyncKeyState(VK_F3) & 0x8000) != 0, k5 = (GetAsyncKeyState(VK_F5) & 0x8000) != 0;
    bool k6 = (GetAsyncKeyState(VK_F6) & 0x8000) != 0, k7 = (GetAsyncKeyState(VK_F7) & 0x8000) != 0;
    if (k3 && !f3 && !s_flLog) { s_flLog = 1; Log("Blended draw list requested"); }
    if ((k5 && !f5) || (k6 && !f6)) {
        int n = (int)s_flLast.size();
        s_flSkip += k5 ? 1 : -1;
        if (s_flSkip >= n) s_flSkip = -1;
        if (s_flSkip < -1) s_flSkip = n - 1;
        if (s_flSkip >= 0 && s_flSkip < n) Log("Debug skipping group [%d]: ps %08x vs %08x tex %p", s_flSkip, s_flLast[s_flSkip].ps, s_flLast[s_flSkip].vs, s_flLast[s_flSkip].tex);
        else { s_flSkip = -1; Log("Debug skipping no group"); }
    }
    static bool f8 = false;
    bool k8 = (GetAsyncKeyState(VK_F8) & 0x8000) != 0;
    if (k8 && !f8 && s_flSweep < -1 && !s_flLast.empty()) { s_flSweep = -1; s_flSkip = -1; ++s_flSweepSet; Log("Flare sweep %d: %zu groups", s_flSweepSet, s_flLast.size()); }
    f8 = k8;
    static bool f9 = false;
    bool k9 = (GetAsyncKeyState(VK_F9) & 0x8000) != 0;
    if (k9 && !f9) { g_cfg.lensFlare = !g_cfg.lensFlare; Log("Debug lens flare %s", g_cfg.lensFlare ? "on" : "off"); }
    f9 = k9;
    if (k7 && !f7) { s_flSkipAllParticles = !s_flSkipAllParticles; Log("Debug particles %s", s_flSkipAllParticles ? "hidden" : "shown"); }
    f3 = k3; f5 = k5; f6 = k6; f7 = k7;
}

// ------------------------------------------------------------------ device hooks
static HRESULT WINAPI Hk_CreatePS(IDirect3DDevice9* d, const DWORD* fn, IDirect3DPixelShader9** out) {
    PerfScope pc(PF_SHADER);
    HRESULT hr = o_CreatePS(d, fn, out);
    if (SUCCEEDED(hr) && out && *out) {
        ShaderInfo s = Describe(fn, true);
        EnterCriticalSection(&s_cs);
        s_ps[*out] = s;
        LeaveCriticalSection(&s_cs);
    }
    return hr;
}
static HRESULT WINAPI Hk_CreateVS(IDirect3DDevice9* d, const DWORD* fn, IDirect3DVertexShader9** out) {
    PerfScope pc(PF_SHADER);
    HRESULT hr = o_CreateVS(d, fn, out);
    if (SUCCEEDED(hr) && out && *out) {
        ShaderInfo s = Describe(fn, false);
        EnterCriticalSection(&s_cs);
        s_vs[*out] = s;
        LeaveCriticalSection(&s_cs);
    }
    return hr;
}
static HRESULT WINAPI Hk_SetVS(IDirect3DDevice9* d, IDirect3DVertexShader9* vs) {
    if (g_modDraw) return o_SetVS(d, vs);
    PerfScope pb(PF_BIND);
    s_curVsInfo = ShaderInfo();
    if (vs) {
        EnterCriticalSection(&s_cs);
        auto it = s_vs.find(vs);
        if (it != s_vs.end()) s_curVsInfo = it->second;
        LeaveCriticalSection(&s_cs);
    }
    return o_SetVS(d, vs);
}
static HRESULT WINAPI Hk_SetTex(IDirect3DDevice9* d, DWORD stage, IDirect3DBaseTexture9* t) {
    if (g_modDraw) return o_SetTex(d, stage, t);
    PerfScope pb(PF_BIND);
    t = ButtonsSwap(d, t);   // the font with the pad's buttons
    if (stage == 0) s_tex0 = t;
    if (stage < 4) s_texS[stage] = t;
    return o_SetTex(d, stage, t);
}
// ps_3_0: the picture in s0 as it is, with alpha 0 (what the game's motion blur writes where nothing moves)
static IDirect3DPixelShader9* PlainPicture(IDirect3DDevice9* d) {
    static const DWORD code[] = {0xFFFF0300, 0x05000051, 0xA00F0000, 0x3F800000, 0x3F800000, 0x3F800000, 0, 0x0200001F, 0x80000005, 0x90030000,
        0x0200001F, 0x90000000, 0xA00F0800, 0x03000042, 0x800F0000, 0x90E40000, 0xA0E40800, 0x03000005, 0x800F0800, 0x80E40000, 0xA0E40000, 0x0000FFFF};
    static IDirect3DPixelShader9* s = nullptr; static bool tried = false;
    if (!tried) {
        tried = true; bool was = g_modDraw; g_modDraw = true;
        if (FAILED(d->CreatePixelShader(code, &s))) { s = nullptr; Log("Motion blur off: the plain picture shader was refused, the blur stays"); }
        g_modDraw = was;
    }
    return s;
}
static HRESULT WINAPI Hk_SetPS(IDirect3DDevice9* d, IDirect3DPixelShader9* ps) {
    if (g_modDraw) return o_SetPS(d, ps);
    PerfScope pb(PF_BIND);
    s_curPs = ps;
    s_curMix = nullptr; s_curBokehReg = -1; s_curGodReg = -1; s_curInfo = ShaderInfo();
    if (ps) {
        EnterCriticalSection(&s_cs);
        auto it = s_ps.find(ps);
        if (it != s_ps.end()) {
            if (it->second.bokehBool >= 0 && it->second.bokehBool < 16) { s_curMix = ps; s_curBokehReg = it->second.bokehBool; }
            s_curGodReg = it->second.godBool;
            s_curInfo = it->second;
        }
        LeaveCriticalSection(&s_cs);
    }
    NoteBind(ps);
    if (ps && !g_cfg.motionBlur && (s_curInfo.tags & kVelBlur)) if (IDirect3DPixelShader9* r = PlainPicture(d)) return o_SetPS(d, r);   // motion blur off
    if (ps) if (IDirect3DPixelShader9* r = ShadowShader(d, s_curInfo.hash)) return o_SetPS(d, r);   // the mod's own shadow filter (shadows.cpp)
    if (s_curInfo.tags & kFxaaPass) { static int n = 0; if (n < 3) { ++n; Log("Anti-aliasing: the game binds its FXAA shader %08x", s_curInfo.hash); } }
    return o_SetPS(d, ps);
}
// Depth of field off: the final mix is drawn with bBokeh off, then the game's value is put back.
struct BokehOff {
    IDirect3DDevice9* d; bool on = false;
    explicit BokehOff(IDirect3DDevice9* dev) : d(dev) {
        if (s_curMix && !g_cfg.dof && s_psB[s_curBokehReg]) { BOOL f = FALSE; o_SetPSB(d, s_curBokehReg, &f, 1); on = true; }
    }
    ~BokehOff() { if (on) { BOOL t = TRUE; o_SetPSB(d, s_curBokehReg, &t, 1); } }
};
// God rays off. The game's flag for them (QualitySettings 0x40000, which the GOD RAYS row writes) is not what the
// renderer goes by: the city's lighting turns them on whatever it says. So with god rays off the final mix is drawn
// with bGodRays off (then the game's value is put back), the three passes that make them (depth mask, brighten,
// radial blur) are skipped, which also saves their time on the graphics card, and the pass that adds them to the
// picture (PostFXGodRayApply: scene + rays x their alpha) reads a clear black picture in place of the rays.
struct GodRaysOff {
    IDirect3DDevice9* d; bool on = false;
    explicit GodRaysOff(IDirect3DDevice9* dev) : d(dev) {
        if (!g_cfg.godRays && s_curGodReg >= 0 && s_psB[s_curGodReg]) { BOOL f = FALSE; o_SetPSB(d, s_curGodReg, &f, 1); on = true; }
    }
    ~GodRaysOff() { if (on) { BOOL t = TRUE; o_SetPSB(d, s_curGodReg, &t, 1); } }
};
// The game's film grain and color grading (its tint tables and its black and white), and motion blur: switches of the final mix too.
struct MixOff {
    IDirect3DDevice9* d; uint32_t was = 0;
    explicit MixOff(IDirect3DDevice9* dev) : d(dev) {
        if (!(s_curInfo.tags & kDofMix)) return;
        const bool off[SW_COUNT] = {!g_cfg.gameGrain, !g_cfg.colorGrade, !g_cfg.colorGrade, !g_cfg.colorGrade, !g_cfg.motionBlur};
        if (g_cfg.dbgPerf) {   // debug: which parts of the final mix the game has on (PostFXMain's switches, b0 to b12)
            static uint32_t had[32]; static int lines = 0; uint32_t m = 0; bool known = lines >= 32;
            for (int i = 0; i < 13; ++i) if (s_psB[i]) m |= 1u << i;
            for (int i = 0; i < lines && !known; ++i) known = had[i] == m;
            if (!known) { had[lines++] = m; Log("Final mix %08x:%s%s%s%s%s%s%s%s%s%s%s%s", s_curInfo.hash, m & 1 ? " motion-blur" : "", m & 2 ? " depth-of-field" : "", m & 4 ? " bloom" : "",
                m & 8 ? " tonemap" : "", m & 16 ? " heat-haze" : "", m & 32 ? " mono" : "", m & 64 ? " grading" : "", m & 128 ? " grading2" : "", m & 256 ? " grain" : "", m & 1024 ? " halo" : "", m & 2048 ? " bokeh" : "", m & 4096 ? " god-rays" : ""); }
        }
        static uint32_t seen = 0;
        for (int i = 0; i < SW_COUNT; ++i) {
            const int r = s_curInfo.sw[i]; if (r < 0 || !s_psB[r]) continue;
            if (!(seen >> i & 1)) { static const char* n[SW_COUNT] = {"film grain", "color grading", "color grading (two tables)", "black and white", "motion blur"}; seen |= 1u << i; Log("The game's final mix uses its %s", n[i]); }
            if (off[i]) { BOOL f = FALSE; o_SetPSB(d, r, &f, 1); was |= 1u << i; }
        }
    }
    ~MixOff() { for (int i = 0; i < SW_COUNT; ++i) if (was >> i & 1) { BOOL t = TRUE; o_SetPSB(d, s_curInfo.sw[i], &t, 1); } }
};
static IDirect3DTexture9* s_clearTex = nullptr;   // 1x1, all zero: no god rays
static IDirect3DTexture9* ClearTex(IDirect3DDevice9* d) {
    if (s_clearTex) return s_clearTex;
    if (FAILED(d->CreateTexture(1, 1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &s_clearTex, nullptr)) || !s_clearTex) { s_clearTex = nullptr; return nullptr; }
    D3DLOCKED_RECT r;
    if (SUCCEEDED(s_clearTex->LockRect(0, &r, nullptr, 0))) { *(DWORD*)r.pBits = 0; s_clearTex->UnlockRect(0); }
    return s_clearTex;
}
struct GodRayApplyOff {
    IDirect3DDevice9* d; int stage = -1;
    explicit GodRayApplyOff(IDirect3DDevice9* dev) : d(dev) {
        if (g_cfg.godRays || !(s_curInfo.tags & kGodRayApply) || s_curInfo.godTex < 0) return;
        if (IDirect3DTexture9* t = ClearTex(d)) { stage = s_curInfo.godTex; o_SetTex(d, stage, t); }
    }
    ~GodRayApplyOff() { if (stage >= 0) o_SetTex(d, stage, stage < 4 ? s_texS[stage] : nullptr); }
};
// Depth of field off: the final mix is drawn with bBokeh off (BokehOff), so nothing the bokeh passes make is ever
// read, yet the game draws them every frame (half and quarter size: about 0.4 ms of a 4K frame). They are left out:
// from the focus mask (PostFXBokehMask) on, every bokeh pass, and the plain downsizing and blurring passes between
// the mask and the bokeh's colour passes; any other pass ends the run.
bool g_keepUnused = false;                 // debug (dbgPerf, F10): draw them anyway (and the game's FXAA under TAA), to compare
static int s_bokehRun = 0;                 // 0 none, 1 after the mask, 2 after the bokeh's colour passes began
static void BokehFrame() { s_bokehRun = 0; }
static bool BokehSkip() {
    uint32_t t = s_curInfo.tags;
    if (g_cfg.dof || g_keepUnused) { s_bokehRun = 0; return false; }
    bool skip = false;
    if (t & kBokehEarly) { if (!s_bokehRun) s_bokehRun = 1; skip = true; }
    else if (t & kBokehLate) { if (s_bokehRun) { s_bokehRun = 2; skip = true; } }
    else if ((t & kPlainPass) && s_bokehRun == 1) skip = true;
    else s_bokehRun = 0;
    if (skip) {
        static uint32_t seen[16]; static int n = 0;
        bool known = false;
        for (int i = 0; i < n; ++i) if (seen[i] == s_curInfo.hash) known = true;
        if (!known && n < 16) { seen[n++] = s_curInfo.hash; Log("Depth of field off: the bokeh pass with shader %08x is left out", s_curInfo.hash); }
    }
    return skip;
}
static bool ShaftSkip() { return !g_cfg.lightShafts && (s_curInfo.tags & kScatter); }   // light shafts off: not drawn at all
// Motion blur off: the game works out how the picture moves, draws the blurred picture and goes on with that one. The first pass is
// left out, and in place of the second the picture goes on as it is (PlainPicture, put in by Hk_SetPS).
static bool MotionBlurSkip() { return !g_cfg.motionBlur && (s_curInfo.tags & kVelocity); }
static bool GodRaySkip() {
    if (!(s_curInfo.tags & (kGodRayGen | kGodRayApply))) return false;
    static uint32_t seen[8]; static int ns = 0;
    bool known = false;
    for (int i = 0; i < ns; ++i) if (seen[i] == s_curInfo.hash) known = true;
    if (!known && ns < 8) {
        seen[ns++] = s_curInfo.hash;
        Log("God rays: the game draws its %s pass (shader %08x)%s", s_curInfo.tags & kGodRayApply ? "apply" : "making", s_curInfo.hash,
            !g_cfg.godRays && (s_curInfo.tags & kGodRayGen) ? ", skipped (god rays off)" : "");
    }
    return !g_cfg.godRays && (s_curInfo.tags & kGodRayGen);
}
typedef HRESULT (WINAPI* SetRS_t)(IDirect3DDevice9*, D3DRENDERSTATETYPE, DWORD);
static SetRS_t o_SetRS;
static HRESULT WINAPI Hk_SetPSF(IDirect3DDevice9* d, UINT start, const float* f, UINT n) {
    if (g_modDraw) return o_SetPSF(d, start, f, n);
    if (f) for (UINT i = 0; i < n && start + i < 160; ++i) memcpy(s_psC[start + i], f + i * 4, 16);
    // The fog's color is c24 in every shader that has fog, with how much of it there is at most in its fourth part.
    if (!g_cfg.fog && f && start <= 24 && start + n > 24 && n <= 224) {
        static float c[224 * 4]; memcpy(c, f, n * 16); c[(24 - start) * 4 + 3] = 0.f;
        return o_SetPSF(d, start, c, n);
    }
    return o_SetPSF(d, start, f, n);
}
// Web Rush view. Holding Web Rush shows the world from inside Spider-Man's mask: a tinted mask with two eye holes
// (ps 6f5afa51, texture 512x256) and the hex-patterned lenses in them, lit by a reflection cube map (ps 87b19355).
// The game keeps that mesh about 1.4 m in front of the camera, sized for the game's own field of view at 16:9. With
// a wider field of view (the FOV setting, up to 120) or a wider screen its edges came into view: hard edges, light
// strips along the sides and bottom where the tint stopped, and the lenses shrunk into the middle of the picture.
// It is drawn with the game's own projection instead (the field of view the camera asked for: clip x and y scaled
// back), and on screens wider than 16:9 stretched across the width, so it covers the picture as it was made to.
// webRushOverlay=0 leaves it out.
int g_overlayDbg = -1;                     // debug: -1 setting, 0 off, 1 on
std::vector<std::pair<uint32_t, uint32_t>> g_ovDbgSet;   // debug: more draws (ps, vs) treated as screen effects
static bool IsOverlayDraw() {
    uint32_t ps = s_curInfo.hash;
    if ((ps == 0x6f5afa51u || ps == 0x87b19355u) && s_curVsInfo.hash == 0xe6e2fc26u && s_rsBlend && EyeDist() < 3.f) return true;
    for (auto& p : g_ovDbgSet) if (p.first == ps && p.second == s_curVsInfo.hash) return true;
    return false;
}
// Temporal SMAA's sub-pixel offset (postfx.cpp): every draw with a world camera (a perspective view near 0.1,
// far 800: the game's world and cutscene cameras; not the HUD's or the menus', not the shadow maps') is moved by a
// fraction of a pixel through its view-projection rows (clip x and y plus that much of clip w). The cameras drawn
// with are counted, so the resolve gets the frame's main camera (the most drawn) without the offset.
struct TsCam { float m[16]; int n; };
static TsCam s_tsCams[4]; static int s_tsCamN = 0;
bool ShadersWorldCamera(float* vp) {
    int best = -1;
    for (int i = 0; i < s_tsCamN; ++i) if (best < 0 || s_tsCams[i].n > s_tsCams[best].n) best = i;
    if (best >= 0) memcpy(vp, s_tsCams[best].m, 64);
    s_tsCamN = 0;
    return best >= 0;
}
struct TsJitter {
    IDirect3DDevice9* d; bool set = false;
    explicit TsJitter(IDirect3DDevice9* dev) : d(dev) {
        if ((g_cfg.aaMode != 7 && g_cfg.aaMode != 8) || s_dsAtlas) return;
        float zn, zf, jx, jy;
        if (!ViewNearFar(&zn, &zf) || zn < 0.03f || zn > 1.f || zf < 150.f || zf > 1e5f) return;
        int i = 0;
        while (i < s_tsCamN && memcmp(s_tsCams[i].m, s_vsC[0], 64)) ++i;
        if (i < s_tsCamN) ++s_tsCams[i].n;
        else if (s_tsCamN < 4) { memcpy(s_tsCams[s_tsCamN].m, s_vsC[0], 64); s_tsCams[s_tsCamN++].n = 1; }
        if (!AaJitter(&jx, &jy)) return;
        float r[8];
        for (int k = 0; k < 4; ++k) { r[k] = s_vsC[0][k] + jx * s_vsC[3][k]; r[4 + k] = s_vsC[1][k] + jy * s_vsC[3][k]; }
        o_SetVSF(d, 0, r, 2); set = true;
    }
    ~TsJitter() { if (set) o_SetVSF(d, 0, s_vsC[0], 2); }
};
// Motion of characters and moving objects for TAA (motion.cpp): draws of the color pass, which goes over a finished
// depth buffer (it writes no depth), by a shader with a place of its own.
void MotionDraw(IDirect3DDevice9* d, const float (*c)[4], bool bones, UINT start, UINT prims, HRESULT (*draw)(void*), void* ctx);
template <class F> static void MotionAfter(IDirect3DDevice9* d, bool jittered, UINT start, UINT prims, F draw) {
    if (!jittered || g_cfg.aaMode != 8 || !(s_curVsInfo.tags & (kSkinned | kPlaced)) || s_rsZWrite || s_rsBlend || !(s_curVsInfo.tags & kPlaced)) return;
    MotionDraw(d, s_vsC, (s_curVsInfo.tags & kSkinned) != 0, start, prims, [](void* p) -> HRESULT { return (*(F*)p)(); }, &draw);
}
// Debug (remote command "world"): the next frame's world draws to the log, with their buffers.
static volatile LONG s_worldLog = 0;
void WorldLogNow() { s_worldLog = 1; }
void WorldLogFrame() { if (s_worldLog == 2) s_worldLog = 0; else if (s_worldLog == 1) s_worldLog = 2; }
static void WorldLogDraw(IDirect3DDevice9* d, bool jittered, UINT start, UINT prims) {
    if (s_worldLog != 2 || !jittered) return;
    IDirect3DVertexBuffer9* vb = nullptr; UINT off = 0, st = 0; D3DVERTEXBUFFER_DESC vd = {};
    d->GetStreamSource(0, &vb, &off, &st); if (vb) { vb->GetDesc(&vd); vb->Release(); }
    IDirect3DVertexDeclaration9* dc = nullptr; d->GetVertexDeclaration(&dc); char ds[160] = ""; int dn = 0;
    if (dc) { D3DVERTEXELEMENT9 e[MAXD3DDECLLENGTH + 1]; UINT n = 0; if (SUCCEEDED(dc->GetDeclaration(e, &n))) for (UINT i = 0; i + 1 < n && dn < 130; ++i) dn += snprintf(ds + dn, sizeof(ds) - dn, " %d:%d+%d/%d", e[i].Stream, e[i].Usage, e[i].Offset, e[i].Type); dc->Release(); }
    DWORD zw = 0; d->GetRenderState(D3DRS_ZWRITEENABLE, &zw); IDirect3DSurface9* rt = nullptr; d->GetRenderTarget(0, &rt); if (rt) rt->Release();
    Log("  W vs %08x ps %08x rt %p zw %lu vb %p usage %lx pool %d size %u off %u stride %u start %u prims %u cam %.4f %.4f %.2f decl%s", s_curVsInfo.hash, s_curInfo.hash, rt, zw, vb, vd.Usage, vd.Pool, vd.Size, off, st, start, prims, s_vsC[0][0], s_vsC[1][1], s_vsC[3][3], ds);
}
struct ScreenOverlay {
    IDirect3DDevice9* d; bool set = false, skip = false;
    explicit ScreenOverlay(IDirect3DDevice9* dev) : d(dev) {
        if (s_fxTest == 12 || !IsOverlayDraw()) return;
        if (s_fxTest == 13 || !g_cfg.webRushOverlay) { skip = true; return; }
        bool on = g_overlayDbg >= 0 ? g_overlayDbg != 0 : g_cfg.screenFxFit != 0;
        if (!on) return;
        float in = FovLastIn(), out = FovLastOut(), k = 1.f;
        if (in > 1.f && out > 1.f && in < 179.f && out < 179.f) k = tanf(out * 0.00872664626f) / tanf(in * 0.00872664626f);
        float a = CameraShape(), sx = a > 16.f / 9.f + 0.01f ? a / (16.f / 9.f) : 1.f;
        if (fabsf(k - 1.f) < 1e-4f && sx == 1.f) return;
        float r[8];
        for (int i = 0; i < 4; ++i) { r[i] = s_vsC[0][i] * k * sx; r[4 + i] = s_vsC[1][i] * k; }
        o_SetVSF(d, 0, r, 2); set = true;
    }
    ~ScreenOverlay() { if (set) o_SetVSF(d, 0, s_vsC[0], 2); }
};
// HUD at the screen's edges (ultrawide). The game lays its HUD out for 16:9 and draws it as a small 3D scene with
// its own cameras (near 0.01, far 100, as the menus'; Hk_CamToView marks them with a near plane of 0.0125); on a wider screen it sits in the middle 16:9 part
// (AspectFix gives the cameras the screen's real shape). Each HUD piece is drawn from its own anchor (the draw's
// world origin): a piece whose anchor lies in the outer part of the 16:9 layout's width is moved out by the room at
// that side of it (clip x plus that much of clip w), so the corner and side pieces sit at the screen's edges and
// the pieces in the middle stay where they are.
int g_hudEdgeDbg = -1;                     // debug: -1 setting, 0 off, 1 on
float g_hudEdgeT = 0.35f;                  // pieces further out than this share of the 16:9 half width move
static bool HudEdgesOn() { return g_hudEdgeDbg >= 0 ? g_hudEdgeDbg != 0 : g_cfg.hudEdges != 0; }
// Text is drawn from vertex buffers the CPU cannot read back; a text draw goes where the last piece drawn from the
// same place (the same world matrix: its box, its icon) went, this frame or the one before.
struct WorldShift { uint32_t key; float sh; };
static std::vector<WorldShift> s_wsNow, s_wsPrev;
// Pieces with a place of their own on the camera that also draws the markers over places in the city: the HUD's own ones stay
// at exactly the same place while the world's camera moves, a marker does not.
// Such a place counts for its piece (the same shaders) while it moves about a little too, as the combo counter does when it
// goes up.
struct Place { float x, z; uint32_t ps, vs; int n; bool operator==(const Place& o) const { return x == o.x && z == o.z && ps == o.ps && vs == o.vs; } };
static std::vector<Place> s_fixed, s_plNow, s_plPrev;      // n: frames it was seen to stay, with the camera moving
static bool s_camMoved = false;
static bool FixedPlace() {
    Place p = {s_vsC[4][3], s_vsC[6][3], s_curInfo.hash, s_curVsInfo.hash, 0};
    if (s_plNow.size() < 256 && std::find(s_plNow.begin(), s_plNow.end(), p) == s_plNow.end()) {
        s_plNow.push_back(p);
        if (s_camMoved && std::find(s_plPrev.begin(), s_plPrev.end(), p) != s_plPrev.end()) {
            auto it = std::find(s_fixed.begin(), s_fixed.end(), p);
            if (it != s_fixed.end()) { if (it->n < 100) ++it->n; }
            else { if (s_fixed.size() >= 400) s_fixed.erase(s_fixed.begin()); s_fixed.push_back(p); s_fixed.back().n = 1; }
        }
    }
    for (const Place& f : s_fixed)
        if (f.n >= 3 && f.ps == p.ps && f.vs == p.vs && fabsf(f.x - p.x) < 0.6f && fabsf(f.z - p.z) < 0.6f) return true;
    return false;
}
extern volatile float g_camM[16];
static void HudEdgesPresent() {
    s_wsPrev.swap(s_wsNow); s_wsNow.clear();
    s_plPrev.swap(s_plNow); s_plNow.clear();
    static float was[16]; float m[16]; for (int i = 0; i < 16; ++i) m[i] = g_camM[i];
    s_camMoved = memcmp(was, m, sizeof m) != 0; memcpy(was, m, sizeof m);
}
static bool WorldShiftFind(const std::vector<WorldShift>& v, uint32_t k, float* sh) {
    for (auto it = v.rbegin(); it != v.rend(); ++it) if (it->key == k) { *sh = it->sh; return true; }
    return false;
}
// The flat screens set the view to their own 16:9 rectangle (kCanvas, patches.cpp) and the menu drawn right after them (the pause
// menu, the loading screens) takes it over. Its cameras have the screen's real shape, so it is drawn into the whole picture.
bool CanvasRect(int* x, int* y, int* w, int* h);      // patches.cpp: false when it is the whole picture
volatile LONG g_photoFrame = 0;                       // it was drawn this frame: the sides are kept black (LoadingBars, d3d.cpp)
extern bool g_photoUp;                                // d3d.cpp
struct UiView {
    IDirect3DDevice9* d; bool set = false, grown = false; D3DVIEWPORT9 vp;
    explicit UiView(IDirect3DDevice9* dev) : d(dev) {
        int x, y, w, h; float zn, zf;
        if (!CanvasRect(&x, &y, &w, &h)) return;
        if (s_curVsInfo.hash == 0xcf30affdu && s_curInfo.hash == 0x57d53983u && s_tex0 && s_tex0->GetType() == D3DRTYPE_TEXTURE) {
            D3DSURFACE_DESC sd;                            // the photo camera's frame (Icon_Photo_Target_DA)
            if (SUCCEEDED(((IDirect3DTexture9*)s_tex0)->GetLevelDesc(0, &sd)) && sd.Width == 640 && sd.Height == 480) InterlockedExchange(&g_photoFrame, 1);
        }
        bool whole = false;                                // a kept picture of the whole screen (behind PAUSE in a cutscene)
        if (!s_rsBlend && s_tex0 && s_tex0->GetType() == D3DRTYPE_TEXTURE) {
            D3DSURFACE_DESC sd;
            whole = SUCCEEDED(((IDirect3DTexture9*)s_tex0)->GetLevelDesc(0, &sd)) && (int)sd.Width == g_bbW && (int)sd.Height == g_bbH;
        }
        if (!ViewNearFar(&zn, &zf) || zn > 0.03f || zf > 200.f) return;
        if (FAILED(d->GetViewport(&vp)) || (int)vp.X != x || (int)vp.Y != y || (int)vp.Width != w || (int)vp.Height != h) return;
        D3DVIEWPORT9 v = vp; v.X = v.Y = 0; v.Width = g_bbW; v.Height = g_bbH;
        d->SetViewport(&v); set = true;
        if (whole) {                                       // its plane is made for 16:9
            const float k = CameraShape() / (16.f / 9.f); float r[8];
            for (int i = 0; i < 4; ++i) { r[i] = s_vsC[0][i] * std::max(1.f, k); r[4 + i] = s_vsC[1][i] * std::max(1.f, 1.f / k); }
            if (k > 0.2f && k < 5.f) { o_SetVSF(d, 0, r, 2); grown = true; }
        }
    }
    ~UiView() { if (set) d->SetViewport(&vp); if (grown) o_SetVSF(d, 0, s_vsC[0], 2); }
};
// The burst behind the combo counter is made of particles, whose places are only in their vertices: told by its textures,
// VFXSplashUp and fVFXFlagIntense, with VFXGlowInMax drawn beside them.
static bool ComboBurst() {
    static const uint32_t kOwn[] = {0x7755db6c, 0x6da974ed, 0x58709e82, 0xdcacd854, 0x6c384c7b, 0xc6a03a40, 0x5d2a711a, 0x8fde02bb, 0x8020bf32, 0xd10af7d8, 0x81129e7c, 0xf72551ef};
    static const uint32_t kGlow[] = {0xc29f76e1, 0x2965cfe7, 0x9c422289, 0xb474e336, 0xe730c539, 0xaa1298ad};
    static DWORD seen = 0;
    if (!s_tex0 || !IsParticleDraw()) return false;
    const uint32_t h = CachedTexHash(s_tex0); const DWORD now = GetTickCount();
    for (uint32_t k : kOwn) if (h == k) { seen = now | 1; return true; }
    if (seen && now - seen < 300) for (uint32_t k : kGlow) if (h == k) return true;
    return false;
}
struct HudEdges {
    IDirect3DDevice9* d; bool set = false;
    explicit HudEdges(IDirect3DDevice9* dev) : d(dev) {
        if (s_fxTest == 14 || !HudEdgesOn()) return;
        float a = CameraShape();
        if (!(a > 16.f / 9.f * 1.005f)) return;
        float zn, zf, ox;
        if (!ViewNearFar(&zn, &zf) || zn < 0.0118f || zn > 0.0152f || zf < 50.f || zf > 200.f) return;   // the HUD's cameras only (Hk_CamToView marks them)
        if (LoadingScreenUp() || g_photoUp) return;        // it is drawn with them too, and stays in the middle; so is the photo camera
        if (zn > 0.014f && OriginNdcX(&ox) && fabsf(ox) > 0.002f && !FixedPlace()) return;   // a marker: the game puts it right
        float s = 16.f / 9.f / a;                          // share of the screen's width the 16:9 layout covers
        if (ComboBurst()) { Shift(s - 1.f); return; }      // at the left edge with the counter
        const float edge = zn < 0.013f ? 0.28f : g_hudEdgeT;   // the objective panel's box slides in from further in
        auto rule = [&](float x) {                         // the middle stays; pieces the game already put at an edge too
            return fabsf(x) <= edge * s || fabsf(x) > s * 1.02f ? 0.f : (x > 0.f ? 1.f : -1.f) * (1.f - s);
        };
        uint32_t wk = Fnv(s_vsC[4], 48);
        bool box; float sh;
        if (!PieceNdcX(d, &ox, &box)) return;
        if (box) { sh = rule(ox); if (s_wsNow.size() < 256) s_wsNow.push_back({wk, sh}); }
        else if (!WorldShiftFind(s_wsNow, wk, &sh) && !WorldShiftFind(s_wsPrev, wk, &sh)) sh = rule(ox);
        if (sh != 0.f) Shift(sh);
    }
    void Shift(float sh) {
        float r[4];
        for (int i = 0; i < 4; ++i) r[i] = s_vsC[0][i] + sh * s_vsC[3][i];
        o_SetVSF(d, 0, r, 1); set = true;
    }
    ~HudEdges() { if (set) o_SetVSF(d, 0, s_vsC[0], 1); }
};
// The darkening behind boxes ("You've just increased...") is a plain plane in front of the HUD's or a menu's camera, a little
// larger than 16:9: on other shapes it is made to cover the whole picture.
struct WideDim {
    IDirect3DDevice9* d; bool set = false;
    explicit WideDim(IDirect3DDevice9* dev) : d(dev) {
        if (s_curInfo.hash != 0x3b938418u || s_curVsInfo.hash != 0xa017cdc9u) return;
        const float k = CameraShape() / (16.f / 9.f), sx = std::min(1.f, 1.f / k), sy = std::min(1.f, k); float zn, zf, lo[3], hi[3];
        if (fabsf(k - 1.f) < 0.005f || !ViewNearFar(&zn, &zf) || zn > 0.03f || zf > 200.f || !DrawBox(d, lo, hi)) return;
        float n0[2] = {9.f, 9.f}, n1[2] = {-9.f, -9.f};
        for (int c = 0; c < 8; ++c) {
            float v[4] = {c & 1 ? hi[0] : lo[0], c & 2 ? hi[1] : lo[1], c & 4 ? hi[2] : lo[2], 1.f}, w[4] = {0, 0, 0, 1.f}, p[4] = {};
            for (int r = 0; r < 3; ++r) for (int i = 0; i < 4; ++i) w[r] += s_vsC[4 + r][i] * v[i];
            for (int r = 0; r < 4; ++r) for (int i = 0; i < 4; ++i) p[r] += s_vsC[r][i] * w[i];
            if (!(p[3] > 1e-6f)) return;
            for (int i = 0; i < 2; ++i) { n0[i] = std::min(n0[i], p[i] / p[3]); n1[i] = std::max(n1[i], p[i] / p[3]); }
        }
        const float ex = std::min(-n0[0], n1[0]), ey = std::min(-n0[1], n1[1]);
        if (ex < sx * 0.97f || ey < sy * 0.97f || (ex >= 1.f && ey >= 1.f)) return;
        float r[8]; const float gx = std::max(1.f, 1.f / ex), gy = std::max(1.f, 1.f / ey);
        for (int i = 0; i < 4; ++i) { r[i] = s_vsC[0][i] * gx; r[4 + i] = s_vsC[1][i] * gy; }
        o_SetVSF(d, 0, r, 2); set = true;
    }
    ~WideDim() { if (set) o_SetVSF(d, 0, s_vsC[0], 2); }
};
// The game's FXAA draw: the anti-aliasing setting decides what is drawn there (PostFxGameAa).
// Otherwise the first draw of a frame with a HUD or menu camera (a near plane under 0.05; the world's is 0.1) has the
// picture smoothed before it (PostFxAaBeforeUi).
static bool GameAaDraw(IDirect3DDevice9* d) {
    if (s_curInfo.tags & kFxaaPass) {
        static int n = 0;
        if (n < 3) { ++n; Log("Anti-aliasing: the game's FXAA draw (shader %08x)", s_curInfo.hash); }
        return PostFxGameAa(d);
    }
    float zn, zf;
    if (!g_aaDone && ViewNearFar(&zn, &zf) && zn < 0.05f && zf < 1000.f) PostFxAaBeforeUi(d);
    return false;
}

// ------------------------------------------------------------------ GPU profile of one frame (debug, dbgPerf + F11)
// Each change of render target in that frame gets a timestamp query, so the log shows the graphics card's time for
// every pass (its target, draws and pixel shaders), the mod's own passes included (labelled).
struct GpuSeg { IDirect3DQuery9* q; UINT w, h; int fmt; int draws; uint32_t ps[6]; int nps; const char* label; uint32_t tags; };
static std::vector<GpuSeg> s_gseg;
static std::vector<IDirect3DQuery9*> s_gq;
static IDirect3DQuery9 *s_gDisj = nullptr, *s_gFreq = nullptr;
static int s_gprof = 0;                      // 1 armed, 2 recording this frame
static void* s_gRT = nullptr;
static void GpuMark(IDirect3DDevice9* d, const char* label, IDirect3DSurface9* rt) {
    size_t i = s_gseg.size();
    if (i >= 1500) return;
    if (i >= s_gq.size()) { IDirect3DQuery9* q = nullptr; if (FAILED(d->CreateQuery(D3DQUERYTYPE_TIMESTAMP, &q)) || !q) return; s_gq.push_back(q); }
    GpuSeg g = {}; g.q = s_gq[i]; g.label = label;
    if (rt) { D3DSURFACE_DESC sd; if (SUCCEEDED(rt->GetDesc(&sd))) { g.w = sd.Width; g.h = sd.Height; g.fmt = (int)sd.Format; } }
    g.q->Issue(D3DISSUE_END);
    s_gseg.push_back(g);
}
static void GpuDraw(IDirect3DDevice9* d) {
    if (s_gprof != 2) return;
    IDirect3DSurface9* rt = nullptr;
    d->GetRenderTarget(0, &rt);
    if (rt != s_gRT || s_gseg.empty()) { s_gRT = rt; GpuMark(d, nullptr, rt); }
    if (rt) rt->Release();
    GpuSeg& g = s_gseg.back();
    ++g.draws; g.tags |= s_curInfo.tags;
    bool seen = false;
    for (int k = 0; k < g.nps; ++k) if (g.ps[k] == s_curInfo.hash) seen = true;
    if (!seen && g.nps < 6) g.ps[g.nps++] = s_curInfo.hash;
}
void GpuProfLabel(IDirect3DDevice9* d, const char* label) { if (s_gprof == 2) { GpuMark(d, label, nullptr); s_gRT = (void*)1; } }
void GpuProfPresentStart(IDirect3DDevice9* d) { if (s_gprof == 2) GpuMark(d, "mod: work at Present (post-processing, menus, overlay)", nullptr); }
void GpuProfPresentEnd(IDirect3DDevice9* d) {
    if (s_gprof == 1) {
        if (!s_gDisj) d->CreateQuery(D3DQUERYTYPE_TIMESTAMPDISJOINT, &s_gDisj);
        if (!s_gFreq) d->CreateQuery(D3DQUERYTYPE_TIMESTAMPFREQ, &s_gFreq);
        if (!s_gDisj || !s_gFreq) { Log("GPU profile: no timestamp queries"); s_gprof = 0; return; }
        s_gseg.clear(); s_gRT = nullptr;
        s_gDisj->Issue(D3DISSUE_BEGIN);
        GpuMark(d, "frame start (the Present before)", nullptr);
        s_gprof = 2;
        return;
    }
    if (s_gprof != 2) return;
    GpuMark(d, "end", nullptr);
    s_gDisj->Issue(D3DISSUE_END);
    s_gFreq->Issue(D3DISSUE_END);
    s_gprof = 0;
    UINT64 freq = 0; BOOL disj = FALSE;
    DWORD t0 = GetTickCount();
    while (s_gFreq->GetData(&freq, sizeof(freq), D3DGETDATA_FLUSH) == S_FALSE && GetTickCount() - t0 < 500) {}
    while (s_gDisj->GetData(&disj, sizeof(disj), D3DGETDATA_FLUSH) == S_FALSE && GetTickCount() - t0 < 500) {}
    std::vector<UINT64> ts(s_gseg.size(), 0);
    for (size_t i = 0; i < s_gseg.size(); ++i)
        while (s_gseg[i].q->GetData(&ts[i], sizeof(UINT64), D3DGETDATA_FLUSH) == S_FALSE && GetTickCount() - t0 < 1000) {}
    if (!freq) { Log("GPU profile: no timestamp frequency"); return; }
    double total = (double)(ts.back() - ts.front()) * 1000.0 / (double)freq;
    Log("GPU profile: %zu passes, %.2f ms from the Present before to this one%s", s_gseg.size() - 1, total, disj ? " (disjoint: not reliable)" : "");
    for (size_t i = 0; i + 1 < s_gseg.size(); ++i) {
        const GpuSeg& g = s_gseg[i];
        double ms = (double)(ts[i + 1] - ts[i]) * 1000.0 / (double)freq;
        char b[300]; int n = snprintf(b, sizeof(b), "  %3zu %7.3f ms", i, ms);
        if (g.label) n += snprintf(b + n, sizeof(b) - n, " %s", g.label);
        else n += snprintf(b + n, sizeof(b) - n, " target %ux%u fmt %d, %d draws%s%s%s, ps", g.w, g.h, g.fmt, g.draws,
                           g.tags & kLit ? " [lit]" : "", g.tags & (kGodRayGen | kGodRayApply) ? " [god rays]" : "", g.tags & kDofBlur ? " [dof]" : "");
        if (!g.label) for (int k = 0; k < g.nps; ++k) n += snprintf(b + n, sizeof(b) - n, " %08x", g.ps[k]);
        Log("%s", b);
    }
}
void GpuProfNow() { if (!s_gprof) { s_gprof = 1; Log("GPU profile requested"); } }      // debug (remote)
static void GpuKeys() {
    if (!g_cfg.dbgPerf) return;
    static bool f11 = false;
    bool k = (GetAsyncKeyState(VK_F11) & 0x8000) != 0;
    if (k && !f11 && !s_gprof) { s_gprof = 1; Log("GPU profile requested"); }
    f11 = k;
    static bool f10 = false;
    k = (GetAsyncKeyState(VK_F10) & 0x8000) != 0;
    if (k && !f10) { g_keepUnused = !g_keepUnused; Log("Unused passes (debug): %s", g_keepUnused ? "drawn, as the game does" : "left out"); }
    f10 = k;
}
static HRESULT WINAPI Hk_DrawP(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, UINT a, UINT b) { if (g_modDraw) return o_DrawP(d, t, a, b); PerfScope pm(PF_DRAWMOD); if (GameAaDraw(d)) return D3D_OK; s_dv = {1, a, PrimVerts(t, b), nullptr, 0}; NoteDraw(); CharNote(); FlareLogDraw(d); if (FlareSkip() || GodRaySkip() || BokehSkip() || ShaftSkip() || MotionBlurSkip()) return D3D_OK; GpuDraw(d); TsJitter tj(d); ScreenOverlay so(d); HudEdges he(d); UiView uv(d); WideDim wd(d); BokehOff g(d); GodRaysOff gr(d); GodRayApplyOff ga(d); MixOff mx(d); if (so.skip) return D3D_OK; HRESULT hr; { PerfScope pd(PF_DRAW); hr = o_DrawP(d, t, a, b); } WorldLogDraw(d, tj.set, a, b); MotionAfter(d, tj.set, a, b, [&] { return o_DrawP(d, t, a, b); }); return hr; }
static HRESULT WINAPI Hk_DrawIP(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, INT a, UINT b, UINT c, UINT e, UINT f) { if (g_modDraw) return o_DrawIP(d, t, a, b, c, e, f); PerfScope pm(PF_DRAWMOD); if (GameAaDraw(d)) return D3D_OK; s_dv = {2, (UINT)(a + (INT)b), c, nullptr, 0}; NoteDraw(); CharNote(); FlareLogDraw(d); if (FlareSkip() || GodRaySkip() || BokehSkip() || ShaftSkip() || MotionBlurSkip()) return D3D_OK; GpuDraw(d); TsJitter tj(d); ScreenOverlay so(d); HudEdges he(d); UiView uv(d); WideDim wd(d); BokehOff g(d); GodRaysOff gr(d); GodRayApplyOff ga(d); MixOff mx(d); if (so.skip) return D3D_OK; HRESULT hr; { PerfScope pd(PF_DRAW); hr = o_DrawIP(d, t, a, b, c, e, f); } WorldLogDraw(d, tj.set, e, f); MotionAfter(d, tj.set, e, f, [&] { return o_DrawIP(d, t, a, b, c, e, f); }); return hr; }
static HRESULT WINAPI Hk_DrawPUP(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, UINT a, const void* b, UINT c) { if (g_modDraw) return o_DrawPUP(d, t, a, b, c); PerfScope pm(PF_DRAWMOD); if (GameAaDraw(d)) return D3D_OK; s_dv = {3, 0, PrimVerts(t, a), b, c}; NoteDraw(); CharNote(); FlareLogDraw(d); if (FlareSkip() || GodRaySkip() || BokehSkip() || ShaftSkip() || MotionBlurSkip()) return D3D_OK; GpuDraw(d); TsJitter tj(d); ScreenOverlay so(d); HudEdges he(d); UiView uv(d); WideDim wd(d); BokehOff g(d); GodRaysOff gr(d); GodRayApplyOff ga(d); MixOff mx(d); if (so.skip) return D3D_OK; HRESULT hr; { PerfScope pd(PF_DRAW); hr = o_DrawPUP(d, t, a, b, c); } return hr; }
static HRESULT WINAPI Hk_SetRS(IDirect3DDevice9* d, D3DRENDERSTATETYPE s, DWORD v) {
    if (g_modDraw) return o_SetRS(d, s, v);
    if (s == D3DRS_ALPHABLENDENABLE) s_rsBlend = v;
    else if (s == D3DRS_SRCBLEND) s_rsSrc = v;
    else if (s == D3DRS_DESTBLEND) s_rsDst = v;
    else if (s == D3DRS_ZWRITEENABLE) s_rsZWrite = v;
    return o_SetRS(d, s, v);
}
static HRESULT WINAPI Hk_SetPSB(IDirect3DDevice9* d, UINT start, const BOOL* b, UINT n) {
    if (g_modDraw) return o_SetPSB(d, start, b, n);
    if (b) for (UINT i = 0; i < n && start + i < 16; ++i) s_psB[start + i] = b[i];
    return o_SetPSB(d, start, b, n);
}

void ShadersInstall(IDirect3DDevice9* dev) {
    static bool once = false;
    if (once) return;
    once = true;
    InitializeCriticalSection(&s_cs);
    InitializeCriticalSection(&s_texCs);
    ButtonsLoad();
    TexHooksInstall(dev);
    void* p;
    if ((p = VtableHook(dev, 106, (void*)&Hk_CreatePS))) o_CreatePS = (CreatePS_t)p;
    if ((p = VtableHook(dev, 107, (void*)&Hk_SetPS))) o_SetPS = (SetPS_t)p;
    if ((p = VtableHook(dev, 113, (void*)&Hk_SetPSB))) o_SetPSB = (SetPSB_t)p;
    if ((p = VtableHook(dev, 81, (void*)&Hk_DrawP))) o_DrawP = (DrawP_t)p;
    if ((p = VtableHook(dev, 82, (void*)&Hk_DrawIP))) o_DrawIP = (DrawIP_t)p;
    if ((p = VtableHook(dev, 83, (void*)&Hk_DrawPUP))) o_DrawPUP = (DrawPUP_t)p;
    if ((p = VtableHook(dev, 109, (void*)&Hk_SetPSF))) o_SetPSF = (SetPSF_t)p;
    if ((p = VtableHook(dev, 57, (void*)&Hk_SetRS))) o_SetRS = (SetRS_t)p;       // blending
    if ((p = VtableHook(dev, 39, (void*)&Hk_SetDS))) o_SetDS = (SetDS_t)p;       // is the shadow map being drawn
    if ((p = VtableHook(dev, 94, (void*)&Hk_SetVSF))) o_SetVSF = (SetVSF_t)p;
    // lens flares: which particle draw uses which texture
    if ((p = VtableHook(dev, 91, (void*)&Hk_CreateVS))) o_CreateVS = (CreateVS_t)p;
    if ((p = VtableHook(dev, 92, (void*)&Hk_SetVS))) o_SetVS = (SetVS_t)p;
    if ((p = VtableHook(dev, 65, (void*)&Hk_SetTex))) o_SetTex = (SetTex_t)p;
    if (g_cfg.dbgShaderDump) Log("Shaders: catalogue and depth of field counts on (dbgShaderDump)");
}
