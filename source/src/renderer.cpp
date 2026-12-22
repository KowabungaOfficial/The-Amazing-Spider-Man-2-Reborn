// Per-frame work at Present: post-processing, the settings menu, the FPS counter
#include "common.h"

static IDirect3DStateBlock9* s_sb = nullptr;
static bool s_menuInit = false;

void RendererInit(IDirect3DDevice9* dev, HWND hwnd) {
    D3DDEVICE_CREATION_PARAMETERS cp;
    if (!hwnd && SUCCEEDED(dev->GetCreationParameters(&cp))) hwnd = cp.hFocusWindow;
    g_hwnd = hwnd;
    if (!s_menuInit) { MenuInit(dev, hwnd); s_menuInit = true; }
}

void RendererLost() {
    if (s_sb) { s_sb->Release(); s_sb = nullptr; }
    PostFxLost();
    MenuLost();
}

void RendererReset(IDirect3DDevice9* dev) {
    (void)dev;
    MenuReset();
}

void RendererFrame(IDirect3DDevice9* dev) {
    InputFrame();
    ShadersPresent();
    if (!g_cfg.dbgNoPatches) ShadowsFrame(dev);
    if (dev->TestCooperativeLevel() != D3D_OK) return;

    if (!s_sb && FAILED(dev->CreateStateBlock(D3DSBT_ALL, &s_sb))) s_sb = nullptr;
    if (s_sb) s_sb->Capture();
    IDirect3DSurface9 *rt = nullptr, *ds = nullptr;
    dev->GetRenderTarget(0, &rt);
    dev->GetDepthStencilSurface(&ds);

    if (SUCCEEDED(dev->BeginScene())) {
        PostFxAaPresent(dev);
        // The mod's own draws are not the game's: up to 1.01 the first one of the mod's effects was taken for the HUD's
        // first draw (the HUD's camera was still set), so TAA and Temporal SMAA ran at the end of the frame, on the
        // picture with the HUD and without their history, instead of before the HUD in the next one.
        const bool was = g_modDraw;
        g_modDraw = true;
        if (g_cfg.pfxEnabled) PostFxRender(dev);
        if (g_cfg.dbgTaaKeys) PostFxCapture(dev);
        MenuDraw(dev);
        g_modDraw = was;
        dev->EndScene();
        if (g_cfg.dbgRemote) RemoteFrame(dev);
    }

    dev->SetRenderTarget(0, rt);
    dev->SetDepthStencilSurface(ds);
    if (rt) rt->Release();
    if (ds) ds->Release();
    if (s_sb) s_sb->Apply();
}
