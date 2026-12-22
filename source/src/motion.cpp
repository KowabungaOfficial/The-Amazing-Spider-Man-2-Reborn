// Real motion for TAA (postfx.cpp): where each point of a character or a moving object was a frame ago.
// The game has no motion vectors. Its world shaders all place a vertex the same way, though: bones (c72 on, characters
// only), the object's place in the world (kf4World, c4 to c6), then the camera (kf4ViewProj, c0 to c3). So every
// object that is not where it was gets drawn a second time after the game's own draw, into a picture of its own, with
// a vertex shader that works its place out twice: with this frame's bones, place and camera, and with those of the
// frame before, which the mod kept (the old bones come from a texture: there are not enough constants for two sets).
// The picture holds the way in pixels, the old depth and the depth now; empty where nothing moved by itself, and there
// the camera's motion is right. Objects are told apart by their mesh, and several with the same mesh (cars, people)
// by the nearest place a frame ago.
#include "common.h"
#include <unordered_map>
#include <vector>
#include <math.h>
#include <string.h>

bool AaMotionTarget(IDirect3DDevice9* dev, IDirect3DSurface9** rt, bool* clear, float* prevVp, float* jitter);
bool VertexShaderCode(const std::string& src, std::vector<uint8_t>& out);
bool PixelShaderCode(const std::string& src, std::vector<uint8_t>& out);

static const int kBones = 174, kRows = 256;            // rows of the bones' texture: characters' draws a frame
struct Obj { uint32_t key; float world[12]; float pos[3]; int row; int next; bool used; };
static std::vector<Obj> s_cur, s_prev;
static std::vector<float> s_curBones, s_prevBones;
static std::unordered_map<uint32_t, int> s_map;          // key -> the first of s_prev with it
static IDirect3DTexture9* s_boneTex = nullptr;
static IDirect3DVertexShader9* s_vs[2] = {};
static IDirect3DPixelShader9* s_psMv = nullptr;
static IDirect3DDevice9* s_dev = nullptr;
static bool s_failed = false, s_bonesUp = false;
int g_motionStat[4] = {};                                // debug: seen, drawn, not found a frame ago, not moved

static const char* kVsHead = R"(
float4 VP[4] : register(c0);
float4 W[3] : register(c4);
float4 B[174] : register(c72);
int N : register(i0);
float4 PW[3] : register(c246);
float4 PV[4] : register(c249);
float4 cJ : register(c253);      // this frame's offset in clip space, the row of the old bones, 1 / 256
sampler2D sB : register(s0);
struct O { float4 pos : POSITION; float4 cur : TEXCOORD0; float4 prev : TEXCOORD1; };
O Place(float4 c, float4 q) {
    O o;
    float4 w = float4(dot(c, W[0]), dot(c, W[1]), dot(c, W[2]), 1.0), pw = float4(dot(q, PW[0]), dot(q, PW[1]), dot(q, PW[2]), 1.0);
    o.pos = float4(dot(w, VP[0]), dot(w, VP[1]), dot(w, VP[2]), dot(w, VP[3]));
    o.cur = float4(o.pos.xy - cJ.xy * o.pos.w, o.pos.zw);
    o.prev = float4(dot(pw, PV[0]), dot(pw, PV[1]), dot(pw, PV[2]), dot(pw, PV[3]));
    return o;
}
)";
static const char* kVsRigid = R"(
O main(float3 p : POSITION) { return Place(float4(p, 1.0), float4(p, 1.0)); }
)";
static const char* kVsBones = R"(
float4 Old(float i) { return tex2Dlod(sB, float4((i + 0.5) * cJ.w, cJ.z, 0, 0)); }
O main(float3 p : POSITION, float4 bi : BLENDINDICES, float4 bw : BLENDWEIGHT) {
    float4 v = float4(p, 1.0);
    float3 c = 0, q = 0;
    for (int k = 0; k < N; ++k) {
        int b = bi.x * 3.0;
        c += float3(dot(v, B[b]), dot(v, B[b + 1]), dot(v, B[b + 2])) * bw.x;
        q += float3(dot(v, Old(bi.x * 3.0)), dot(v, Old(bi.x * 3.0 + 1.0)), dot(v, Old(bi.x * 3.0 + 2.0))) * bw.x;
        bi = bi.yzwx; bw = bw.yzwx;
    }
    return Place(float4(c, 1.0), float4(q, 1.0));
}
)";
static const char* kPs = R"(
float4 cS : register(c0);        // width / 2, -height / 2
float4 main(float4 c : TEXCOORD0, float4 q : TEXCOORD1) : COLOR {
    float2 m = q.w > 0.001 ? (q.xy / q.w - c.xy / c.w) * cS.xy : 1e4;
    return float4(m, 1.0 - q.z / q.w, 1.0 - c.z / c.w);
}
)";

void MotionLost() {
    if (s_boneTex) { s_boneTex->Release(); s_boneTex = nullptr; }
    s_cur.clear(); s_prev.clear(); s_map.clear(); s_curBones.clear(); s_prevBones.clear(); s_bonesUp = false;
}
static bool Ready(IDirect3DDevice9* d) {
    if (s_dev != d) { s_dev = d; s_boneTex = nullptr; s_vs[0] = s_vs[1] = nullptr; s_psMv = nullptr; s_failed = false; }
    if (s_failed) return false;
    if (!s_psMv) {
        std::vector<uint8_t> c;
        bool ok = PixelShaderCode(kPs, c) && SUCCEEDED(d->CreatePixelShader((const DWORD*)c.data(), &s_psMv));
        for (int k = 0; k < 2 && ok; ++k) ok = VertexShaderCode(std::string(kVsHead) + (k ? kVsBones : kVsRigid), c) && SUCCEEDED(d->CreateVertexShader((const DWORD*)c.data(), &s_vs[k]));
        if (!ok) { s_failed = true; Log("Motion for TAA: its shaders failed, so moving things go by the camera's motion"); return false; }
        Log("Motion for TAA: characters and moving objects have motion of their own");
    }
    if (!s_boneTex) {
        if (FAILED(d->CreateTexture(256, kRows, 1, D3DUSAGE_DYNAMIC, D3DFMT_A32B32G32R32F, D3DPOOL_DEFAULT, &s_boneTex, nullptr))) { s_boneTex = nullptr; s_failed = true; Log("Motion for TAA: no texture for the bones"); return false; }
        s_bonesUp = false;
    }
    return true;
}
// Each Present: this frame's objects become the ones of the frame before.
void MotionFrame() {
    s_prev.swap(s_cur); s_prevBones.swap(s_curBones);
    s_cur.clear(); s_curBones.clear(); s_map.clear(); s_bonesUp = false;
    for (size_t i = 0; i < s_prev.size(); ++i) {
        auto r = s_map.emplace(s_prev[i].key, (int)i);
        s_prev[i].used = false; s_prev[i].next = -1;
        if (!r.second) { s_prev[i].next = r.first->second; r.first->second = (int)i; }
    }
}
// After a draw of the world's color pass by a shader with a place of its own (bones: and with bones). c: the vertex
// shader's constants as the game set them; draw: the same draw again.
void MotionDraw(IDirect3DDevice9* d, const float (*c)[4], bool bones, UINT start, UINT prims, HRESULT (*draw)(void*), void* ctx) {
    if (!Ready(d) || s_cur.size() > 6000) return;
    IDirect3DVertexBuffer9* vb = nullptr; UINT off = 0, stride = 0;
    d->GetStreamSource(0, &vb, &off, &stride);
    if (!vb) return;
    vb->Release();
    uint32_t h = 2166136261u;
    for (uint32_t v : {(uint32_t)(uintptr_t)vb, (uint32_t)off, (uint32_t)start, (uint32_t)prims}) { h ^= v; h *= 16777619u; h ^= h >> 15; }
    Obj o; o.key = h; o.row = -1; o.next = -1; o.used = false;
    memcpy(o.world, c[4], 48);
    float p[4] = {0, 0, 0, 1};
    if (bones) { p[0] = c[72][3]; p[1] = c[73][3]; p[2] = c[74][3]; }
    for (int k = 0; k < 3; ++k) o.pos[k] = c[4 + k][0] * p[0] + c[4 + k][1] * p[1] + c[4 + k][2] * p[2] + c[4 + k][3];
    if (bones && s_curBones.size() / (kBones * 4) < (size_t)kRows) {
        o.row = (int)(s_curBones.size() / (kBones * 4));
        s_curBones.insert(s_curBones.end(), &c[72][0], &c[72][0] + kBones * 4);
    }
    s_cur.push_back(o);
    ++g_motionStat[0];
    // the same one a frame ago
    auto it = s_map.find(h);
    int best = -1; float bd = 25.f;                       // at most 5 m away
    for (int i = it == s_map.end() ? -1 : it->second; i >= 0; i = s_prev[i].next) {
        const Obj& q = s_prev[i];
        if (q.used || (bones && q.row < 0)) continue;
        float dx = q.pos[0] - o.pos[0], dy = q.pos[1] - o.pos[1], dz = q.pos[2] - o.pos[2], dd = dx * dx + dy * dy + dz * dz;
        if (dd < bd) { bd = dd; best = i; }
    }
    if (best < 0) { ++g_motionStat[2]; return; }
    Obj& q = s_prev[best];
    q.used = true;
    if (!memcmp(q.world, o.world, 48) && (!bones || (o.row >= 0 && !memcmp(&s_prevBones[q.row * kBones * 4], &s_curBones[o.row * kBones * 4], kBones * 16)))) { ++g_motionStat[3]; return; }

    IDirect3DSurface9* rt = nullptr; bool clear = false; float pvp[16], jit[2];
    if (!AaMotionTarget(d, &rt, &clear, pvp, jit)) return;
    if (bones && !s_bonesUp) {                            // the old bones, once a frame
        D3DLOCKED_RECT r;
        if (FAILED(s_boneTex->LockRect(0, &r, nullptr, D3DLOCK_DISCARD))) return;
        const int rows = (int)(s_prevBones.size() / (kBones * 4));
        for (int y = 0; y < rows; ++y) memcpy((uint8_t*)r.pBits + y * r.Pitch, &s_prevBones[y * kBones * 4], kBones * 16);
        s_boneTex->UnlockRect(0);
        s_bonesUp = true;
    }
    D3DSURFACE_DESC dd = {}, md = {}; IDirect3DSurface9* ds = nullptr;
    d->GetDepthStencilSurface(&ds);
    const bool ok = ds && SUCCEEDED(ds->GetDesc(&dd)) && SUCCEEDED(rt->GetDesc(&md)) && dd.Width == md.Width && dd.Height == md.Height;
    if (ds) ds->Release();
    if (!ok) return;
    const bool was = g_modDraw; g_modDraw = true;
    IDirect3DSurface9* old[4] = {};
    for (DWORD i = 0; i < 4; ++i) d->GetRenderTarget(i, &old[i]);
    D3DVIEWPORT9 vp; d->GetViewport(&vp);
    RECT sr; d->GetScissorRect(&sr);
    IDirect3DPixelShader9* ps = nullptr; d->GetPixelShader(&ps);
    IDirect3DVertexShader9* vs = nullptr; d->GetVertexShader(&vs);
    float ps0[4]; d->GetPixelShaderConstantF(0, ps0, 1);
    static const struct { D3DRENDERSTATETYPE s; DWORD v; } kRs[] = {{D3DRS_COLORWRITEENABLE, 0xF}, {D3DRS_ALPHABLENDENABLE, FALSE}, {D3DRS_SEPARATEALPHABLENDENABLE, FALSE}, {D3DRS_ALPHATESTENABLE, FALSE},
        {D3DRS_ZENABLE, TRUE}, {D3DRS_ZWRITEENABLE, FALSE}, {D3DRS_ZFUNC, D3DCMP_LESSEQUAL}, {D3DRS_STENCILENABLE, FALSE}, {D3DRS_SRGBWRITEENABLE, FALSE}, {D3DRS_FOGENABLE, FALSE}, {D3DRS_DEPTHBIAS, 0}, {D3DRS_SLOPESCALEDEPTHBIAS, 0}};
    const int nRs = sizeof(kRs) / sizeof(kRs[0]);
    DWORD oldRs[nRs];
    for (int i = 0; i < nRs; ++i) d->GetRenderState(kRs[i].s, &oldRs[i]);
    for (DWORD i = 1; i < 4; ++i) d->SetRenderTarget(i, nullptr);
    d->SetRenderTarget(0, rt);
    if (clear) {
        D3DVIEWPORT9 full = {0, 0, md.Width, md.Height, 0.f, 1.f};
        DWORD sc; d->GetRenderState(D3DRS_SCISSORTESTENABLE, &sc);
        d->SetViewport(&full); d->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE); d->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
        d->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.f, 0);
        d->SetRenderState(D3DRS_SCISSORTESTENABLE, sc);
    }
    d->SetViewport(&vp); d->SetScissorRect(&sr);
    for (int i = 0; i < nRs; ++i) d->SetRenderState(kRs[i].s, kRs[i].v);
    // a hair nearer than the game's own draw: the two shaders' sums can round differently
    const float bias = -2e-7f; DWORD bv; memcpy(&bv, &bias, 4); d->SetRenderState(D3DRS_DEPTHBIAS, bv);
    float k[8][4]; memcpy(k[0], q.world, 48); memcpy(k[3], pvp, 64);
    k[7][0] = jit[0]; k[7][1] = jit[1]; k[7][2] = (q.row + 0.5f) / kRows; k[7][3] = 1.f / 256.f;
    d->SetVertexShaderConstantF(246, k[0], 8);
    const float pk[4] = {md.Width * 0.5f, md.Height * -0.5f, 0, 0}; d->SetPixelShaderConstantF(0, pk, 1);
    if (bones) {
        d->SetTexture(D3DVERTEXTEXTURESAMPLER0, s_boneTex);
        d->SetSamplerState(D3DVERTEXTEXTURESAMPLER0, D3DSAMP_MINFILTER, D3DTEXF_POINT); d->SetSamplerState(D3DVERTEXTEXTURESAMPLER0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
        d->SetSamplerState(D3DVERTEXTEXTURESAMPLER0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    }
    d->SetVertexShader(s_vs[bones]); d->SetPixelShader(s_psMv);
    draw(ctx);
    ++g_motionStat[1];
    if (bones) d->SetTexture(D3DVERTEXTEXTURESAMPLER0, nullptr);
    d->SetVertexShader(vs); if (vs) vs->Release();
    d->SetPixelShader(ps); if (ps) ps->Release();
    d->SetPixelShaderConstantF(0, ps0, 1);
    d->SetVertexShaderConstantF(246, c[246], 8);
    for (DWORD i = 0; i < 4; ++i) { d->SetRenderTarget(i, old[i]); if (old[i]) old[i]->Release(); }
    d->SetViewport(&vp); d->SetScissorRect(&sr);
    for (int i = 0; i < nRs; ++i) d->SetRenderState(kRs[i].s, oldRs[i]);
    g_modDraw = was;
}
