// Debug (remote command "rec <name> <seconds> [frames per second] [width]"): the game's own sound and small pictures of what
// it shows, both with the time they were made at, to measure how far lips and voices are apart.
//   <name>.wav   48 kHz stereo 16 bit, this process' sound only (Windows' process loopback, Windows 10 2004 and later)
//   <name>.apk   for each sound packet: double time, uint32 first sample, uint32 count
//   <name>.mjp   for each picture: double time, float soundtrack position, float scene position, uint32 bytes, JPEG
#include "common.h"
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <objidl.h>
#include <stdio.h>
#include <vector>
#include <deque>
using std::max; using std::min;
#include <gdiplus.h>

static double Now() { static LARGE_INTEGER f; if (!f.QuadPart) QueryPerformanceFrequency(&f); LARGE_INTEGER t; QueryPerformanceCounter(&t); return (double)t.QuadPart / (double)f.QuadPart; }

struct LoopParams { int type; DWORD pid; int mode; };
static const GUID kAgile = {0x94ea2b94, 0xe9cc, 0x49e0, {0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90}};
static const GUID kHandler = {0x41d949ab, 0x9862, 0x444a, {0x80, 0xf6, 0xc2, 0x61, 0x33, 0x4d, 0xa5, 0xeb}};
static const GUID kClient = {0x1cb9ad4c, 0xdbfa, 0x4c32, {0xb1, 0x78, 0xc2, 0xf5, 0x68, 0xa7, 0x03, 0xb2}};
static const GUID kCapture = {0xc8adbd64, 0xe71e, 0x48a0, {0xa4, 0xde, 0x18, 0x5c, 0x39, 0x5c, 0xd3, 0x17}};
struct IOp : IUnknown { virtual HRESULT WINAPI GetActivateResult(HRESULT* hr, IUnknown** u) = 0; };
struct Done : IUnknown {
    HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HRESULT WINAPI QueryInterface(REFIID id, void** o) override {
        if (IsEqualGUID(id, IID_IUnknown) || IsEqualGUID(id, kAgile) || IsEqualGUID(id, kHandler)) { *o = this; return S_OK; }
        *o = nullptr; return E_NOINTERFACE;
    }
    ULONG WINAPI AddRef() override { return 2; }
    ULONG WINAPI Release() override { return 1; }
    virtual HRESULT WINAPI ActivateCompleted(IOp*) { SetEvent(ev); return S_OK; }
};

static volatile LONG s_on = 0;
static int s_every = 4, s_w = 640, s_h = 360, s_count = 0;
extern float g_trackPos, g_scenePos;
struct Pic { double t; float pos[2]; std::vector<uint8_t> px; };
static std::deque<Pic*> s_q; static CRITICAL_SECTION s_ql; static bool s_qi = false;
static std::wstring s_base;
static volatile LONG s_dropped = 0;

static DWORD WINAPI SoundThread(LPVOID p) {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    typedef HRESULT (WINAPI* Act_t)(LPCWSTR, REFIID, PROPVARIANT*, Done*, IOp**);
    auto act = (Act_t)GetProcAddress(LoadLibraryW(L"Mmdevapi.dll"), "ActivateAudioInterfaceAsync");
    LoopParams lp = {1, GetCurrentProcessId(), 0};
    PROPVARIANT pv; memset(&pv, 0, sizeof pv); pv.vt = VT_BLOB; pv.blob.cbSize = sizeof lp; pv.blob.pBlobData = (BYTE*)&lp;
    static Done done; ResetEvent(done.ev); IOp* op = nullptr; IUnknown* u = nullptr; IAudioClient* ac = nullptr; IAudioCaptureClient* cc = nullptr; HRESULT r2 = E_FAIL;
    hr = act ? act(L"VAD\\Process_Loopback", kClient, &pv, &done, &op) : E_NOTIMPL;
    if (SUCCEEDED(hr)) { WaitForSingleObject(done.ev, 5000); hr = op->GetActivateResult(&r2, &u); if (SUCCEEDED(hr)) hr = r2; }
    if (SUCCEEDED(hr)) hr = u->QueryInterface(kClient, (void**)&ac);
    WAVEFORMATEX wf = {WAVE_FORMAT_PCM, 2, 48000, 192000, 4, 16, 0};
    HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (SUCCEEDED(hr)) hr = ac->Initialize(AUDCLNT_SHAREMODE_SHARED, 0x00020000 | 0x00040000 | 0x80000000, 200000, 0, &wf, nullptr);
    if (SUCCEEDED(hr)) hr = ac->SetEventHandle(ev);
    if (SUCCEEDED(hr)) hr = ac->GetService(kCapture, (void**)&cc);
    if (SUCCEEDED(hr)) hr = ac->Start();
    Log("Recorder: sound 0x%08lX", hr);
    if (FAILED(hr)) return 0;
    FILE *w = _wfopen((s_base + L".wav").c_str(), L"wb"), *k = _wfopen((s_base + L".apk").c_str(), L"wb");
    uint32_t n = 0, head[11] = {0x46464952, 0, 0x45564157, 0x20746d66, 16, 0x00020001, 48000, 192000, 0x00100004, 0x61746164, 0};
    fwrite(head, 1, 44, w);
    std::vector<uint8_t> zero;
    while (s_on) {
        WaitForSingleObject(ev, 100);
        UINT32 sz = 0;
        while (SUCCEEDED(cc->GetNextPacketSize(&sz)) && sz) {
            BYTE* d; UINT32 fr; DWORD fl; UINT64 dp = 0, qp = 0;
            if (FAILED(cc->GetBuffer(&d, &fr, &fl, &dp, &qp))) break;
            struct { double t, now; uint32_t at, cnt, flags, pad; } rec = {(double)qp / 1e7, Now(), n, fr, fl, 0};
            fwrite(&rec, 1, sizeof rec, k);
            if (fl & 2) { zero.assign(fr * 4, 0); fwrite(zero.data(), 4, fr, w); } else fwrite(d, 4, fr, w);
            n += fr; cc->ReleaseBuffer(fr);
        }
    }
    ac->Stop();
    head[1] = 36 + n * 4; head[10] = n * 4; fseek(w, 0, SEEK_SET); fwrite(head, 1, 44, w); fclose(w); fclose(k);
    cc->Release(); ac->Release();
    return 0;
}

static DWORD WINAPI PictureThread(LPVOID) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    HMODULE g = LoadLibraryW(L"gdiplus.dll");
    typedef int (WINAPI* Start_t)(ULONG_PTR*, const Gdiplus::GdiplusStartupInput*, void*);
    typedef int (WINAPI* FromScan_t)(int, int, int, int, BYTE*, void**);
    typedef int (WINAPI* Save_t)(void*, IStream*, const CLSID*, const Gdiplus::EncoderParameters*);
    typedef int (WINAPI* Del_t)(void*);
    auto start = (Start_t)GetProcAddress(g, "GdiplusStartup"); auto from = (FromScan_t)GetProcAddress(g, "GdipCreateBitmapFromScan0");
    auto save = (Save_t)GetProcAddress(g, "GdipSaveImageToStream"); auto del = (Del_t)GetProcAddress(g, "GdipDisposeImage");
    static ULONG_PTR tok = 0; if (!tok) { Gdiplus::GdiplusStartupInput in; start(&tok, &in, nullptr); }
    static const CLSID jpg = {0x557cf401, 0x1a04, 0x11d3, {0x9a, 0x73, 0, 0, 0xf8, 0x1e, 0xf3, 0x2e}};
    static const GUID qual = {0x1d5be4b5, 0xfa4a, 0x452d, {0x9c, 0xdd, 0x5d, 0xb3, 0x51, 0x05, 0xe7, 0xeb}};
    ULONG q = 88; Gdiplus::EncoderParameters ep; ep.Count = 1; ep.Parameter[0].Guid = qual; ep.Parameter[0].NumberOfValues = 1; ep.Parameter[0].Type = 4; ep.Parameter[0].Value = &q;
    FILE* f = _wfopen((s_base + L".mjp").c_str(), L"wb");
    for (;;) {
        Pic* p = nullptr;
        EnterCriticalSection(&s_ql); if (!s_q.empty()) { p = s_q.front(); s_q.pop_front(); } LeaveCriticalSection(&s_ql);
        if (!p) { if (!s_on) break; Sleep(2); continue; }
        void* bm = nullptr; IStream* st = nullptr; CreateStreamOnHGlobal(nullptr, TRUE, &st);
        from(s_w, s_h, s_w * 4, 0x00022009 /* 32bppRGB */, p->px.data(), &bm);
        save(bm, st, &jpg, &ep); del(bm);
        HGLOBAL h; GetHGlobalFromStream(st, &h); STATSTG ss; st->Stat(&ss, 1);
        uint32_t n = (uint32_t)ss.cbSize.QuadPart;
        fwrite(&p->t, 8, 1, f); fwrite(p->pos, 4, 2, f); fwrite(&n, 4, 1, f); fwrite(GlobalLock(h), 1, n, f); GlobalUnlock(h);
        st->Release(); delete p;
    }
    fclose(f);
    return 0;
}

static HANDLE s_th[2];
bool RecStart(const char* name, int fps, int width) {
    if (s_on) return false;
    if (!s_qi) { InitializeCriticalSection(&s_ql); s_qi = true; }
    wchar_t w[64]; MultiByteToWideChar(CP_ACP, 0, name, -1, w, 64);
    s_base = g_modDir + L"rec_" + w; s_w = width; s_h = width * 9 / 16; s_every = std::max(1, TargetFps() / std::max(1, fps)); s_count = 0; s_dropped = 0;
    InterlockedExchange(&s_on, 1);
    s_th[0] = CreateThread(nullptr, 0, SoundThread, nullptr, 0, nullptr); s_th[1] = CreateThread(nullptr, 0, PictureThread, nullptr, 0, nullptr);
    return true;
}
int RecStop() { if (!s_on) return -1; InterlockedExchange(&s_on, 0); WaitForMultipleObjects(2, s_th, TRUE, 20000); return s_dropped; }

// Present: every so many frames a small copy of the picture. The time is the present's.
void RecFrame(IDirect3DDevice9* dev) {
    static IDirect3DSurface9 *a = nullptr, *b = nullptr, *sys = nullptr; static int w = 0;
    if (!s_on) { if (a) { a->Release(); b->Release(); sys->Release(); a = b = sys = nullptr; } return; }
    if (s_count++ % s_every) return;
    if (!a || w != s_w) {
        w = s_w;
        if (FAILED(dev->CreateRenderTarget(s_w * 2, s_h * 2, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &a, nullptr)) ||
            FAILED(dev->CreateRenderTarget(s_w, s_h, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &b, nullptr)) ||
            FAILED(dev->CreateOffscreenPlainSurface(s_w, s_h, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, nullptr))) { s_on = 0; return; }
    }
    IDirect3DSurface9* bb = nullptr; D3DLOCKED_RECT r;
    if (FAILED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb))) return;
    dev->StretchRect(bb, nullptr, a, nullptr, D3DTEXF_LINEAR); dev->StretchRect(a, nullptr, b, nullptr, D3DTEXF_LINEAR); bb->Release();
    if (FAILED(dev->GetRenderTargetData(b, sys)) || FAILED(sys->LockRect(&r, nullptr, D3DLOCK_READONLY))) return;
    Pic* p = new Pic; p->t = Now(); p->pos[0] = g_trackPos; p->pos[1] = g_scenePos; p->px.resize(s_w * s_h * 4);
    for (int y = 0; y < s_h; ++y) memcpy(p->px.data() + y * s_w * 4, (uint8_t*)r.pBits + y * r.Pitch, s_w * 4);
    sys->UnlockRect();
    EnterCriticalSection(&s_ql); bool full = s_q.size() > 70; if (!full) s_q.push_back(p); LeaveCriticalSection(&s_ql);
    if (full) { delete p; InterlockedIncrement(&s_dropped); }
}
