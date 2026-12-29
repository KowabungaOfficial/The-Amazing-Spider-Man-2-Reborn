// Settings file (ASM2Reborn\ASM2Reborn.ini) and the engine's registry configuration
#include "common.h"
#include <stdio.h>
#include <math.h>

Settings g_cfg;

struct Field { const char* section; const char* key; char type; size_t off; };
#define FI(sec, name) { sec, #name, 'i', offsetof(Settings, name) }
#define FF(sec, name) { sec, #name, 'f', offsetof(Settings, name) }

static const Field kFields[] = {
    FI("Display", renderer), FI("Display", width), FI("Display", height), FI("Display", refresh),
    FI("Display", displayMode), FI("Display", renderScale), FI("Display", vsync), FI("Display", aspect),
    FI("FrameRate", fpsCap), FI("FrameRate", showFps), FI("FrameRate", highPrioTimer), FI("FrameRate", steadyTime), FI("FrameRate", tickSync), FI("FrameRate", smoothCutscenes), FI("FrameRate", lipSyncMs), FI("Display", aspectFix), FI("Display", fovLockCutscenes),
    FF("Camera", fov), FF("Camera", fovBaseV), FI("Camera", camCenter), FI("Camera", camStandZoom),
    FI("Graphics", preset), FI("Graphics", aa), FI("Graphics", aniso), FI("Graphics", dof),
    FI("Graphics", motionBlur), FI("Graphics", bloom), FI("Graphics", heat), FI("Graphics", halo),
    FI("Graphics", particles), FI("Graphics", lightShafts), FI("Graphics", godRays),
    FI("Graphics", shadowDetail), FI("Graphics", ssao), FI("Graphics", drawDistance),
    FI("Graphics", cityLife), FI("Graphics", shadowNoPCF), FI("Graphics", shadowRes), FI("Graphics", shadowPlus), FI("Graphics", shadowDist), FI("Graphics", fog), FI("Graphics", colorGrade), FI("Graphics", gameGrain), FI("Graphics", cameraShake), FI("Graphics", screenFxFit), FI("Graphics", webRushOverlay), FI("Graphics", hudEdges), FI("Menu", menuHoverTabs), FI("Graphics", lensFlare), FI("Graphics", aaMode), FF("PostFX", taaSharp), FI("PostFX", taaSmaa),
    FI("PostFX", pfxEnabled), FI("PostFX", pfxPreset),
    FF("PostFX", lumaClamp), FF("PostFX", chroma), FI("PostFX", chromaOn), FI("PostFX", vignetteOn), FI("PostFX", bloomFx), FF("PostFX", bloomAmount),
    FF("PostFX", bloomThreshold), FF("PostFX", bloomRadius), FF("PostFX", exposure),
    FF("PostFX", brightness), FF("PostFX", contrast), FF("PostFX", saturation), FF("PostFX", vibrance),
    FF("PostFX", gamma), FF("PostFX", temperature), FF("PostFX", tint), FF("PostFX", shadows),
    FF("PostFX", midtones), FF("PostFX", highlights), FI("PostFX", tonemap), FF("PostFX", vignette),
    FF("PostFX", vignetteRadius), FF("PostFX", vignetteSoft), FF("PostFX", grain), FF("PostFX", grainSize),
    FI("PostFX", dither),
    FI("Controller", padExtra), FF("Controller", deadzoneL), FF("Controller", deadzoneR),
    FF("Controller", stickCurve), FF("Controller", camSensX), FF("Controller", camSensY),
    FI("Controller", invertX), FI("Controller", invertY), FF("Controller", vibration),
    FI("Controller", swapAB), FI("Controller", menuCombo),
    FI("Controller", mapA), FI("Controller", mapB), FI("Controller", mapX), FI("Controller", mapY), FI("Controller", mapLB),
    FI("Controller", mapRB), FI("Controller", mapLT), FI("Controller", mapRT), FI("Controller", mapBack),
    FI("Fixes", skipIntros), FI("Fixes", skipLauncher), FI("Fixes", nativeRows), FI("Fixes", modeFilter), FI("Fixes", cpuThreads), FI("Fixes", dxvkHud),
    FI("Fixes", dxvkAniso), FI("Fixes", gpuNvidia), FF("Fixes", lodBias), FI("Fixes", frameLatency), FI("Fixes", firstRunDone), FI("Updates", updateCheck),
    FI("Debug", dbgVidMem), FI("Debug", dbgUpdateAs), FI("Debug", dbgUpdateBreak), FF("Debug", dbgBoxDown), FI("Debug", dbgNoInput), FI("Debug", dbgNoWindow), FI("Debug", dbgNoMisc), FI("Debug", dbgNoPatches), FI("Debug", dbgNoDiag), FI("Debug", dbgPassthrough), FI("Debug", dbgNoXinput), FI("Debug", dbgXinputDelay), FI("Debug", dbgNoFovWatch), FI("Debug", dbgNoVeh), FI("Debug", dbgNoDiagHooks), FI("Debug", dbgFovAll), FI("Debug", dbgFovMode), FI("Debug", dbgFovWatch), FI("Debug", dbgSpeedProbe), FI("Debug", dbgGfxProbe), FI("Debug", dbgCutsceneProbe), FI("Debug", dbgTaaKeys), FI("Debug", dbgVirtualPad), FI("Debug", dbgStallDump), FI("Debug", dbgShaderDump), FI("Debug", dbgLoadProbe), FI("Debug", dbgFxKeys), FI("Debug", dbgSaveProbe), FI("Debug", dbgPadTest), FI("Debug", dbgPerf), FI("Debug", dbgRemote), FI("Debug", dbgPadStyle), FI("Debug", dbgLanguage),
};

// Debug remote (remote.cpp): one setting by its name in the ini.
bool SettingsSet(const char* key, const char* val) {
    for (auto& f : kFields) if (!_stricmp(f.key, key)) {
        if (f.type == 'i') *(int*)((char*)&g_cfg + f.off) = atoi(val); else *(float*)((char*)&g_cfg + f.off) = (float)atof(val);
        return true;
    }
    return false;
}

static std::wstring IniPath() { return g_modDir + L"ASM2Reborn.ini"; }

static void DesktopMode(int& w, int& h, int& hz) {
    DEVMODEW dm = {}; dm.dmSize = sizeof(dm);
    EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm);
    w = dm.dmPelsWidth; h = dm.dmPelsHeight; hz = dm.dmDisplayFrequency;
}

bool g_freshRun = false;   // debug: started by the remote's "fresh" command
void SettingsLoad() {
    std::wstring ini = IniPath();
    if (GetEnvironmentVariableW(L"ASMR_FRESH", nullptr, 0)) {
        SetEnvironmentVariableW(L"ASMR_FRESH", nullptr); g_freshRun = true; DeleteFileW(ini.c_str());
    }
    bool exists = GetFileAttributesW(ini.c_str()) != INVALID_FILE_ATTRIBUTES;
    Settings s;
    if (!exists) {
        // First run: keep whatever the launcher configured, then fill in modern defaults.
        RegistryImport(s);
        int w, h, hz; DesktopMode(w, h, hz);
        if (s.width < 1024 || s.height < 600) { s.width = w; s.height = h; } // the launcher default is 800x600
        s.refresh = 0;
        s.aspect = 4;
        PostFxApplyPreset(1);
        Settings pf = g_cfg; // PostFxApplyPreset wrote into g_cfg
        #define CP(x) s.x = pf.x;
        CP(pfxPreset) CP(sharpen) CP(chroma) CP(bloomFx) CP(bloomAmount) CP(bloomThreshold)
        CP(bloomRadius) CP(exposure) CP(brightness) CP(contrast) CP(saturation) CP(vibrance) CP(gamma)
        CP(temperature) CP(tint) CP(shadows) CP(midtones) CP(highlights) CP(tonemap) CP(vignette)
        CP(vignetteRadius) CP(vignetteSoft) CP(grain) CP(grainSize) CP(dither)
        #undef CP
        Log("First run: created settings (imported launcher values, %dx%d)", s.width, s.height);
    } else {
        wchar_t sec[64], key[64], buf[64];
        for (auto& f : kFields) {
            MultiByteToWideChar(CP_ACP, 0, f.section, -1, sec, 64);
            MultiByteToWideChar(CP_ACP, 0, f.key, -1, key, 64);
            if (!GetPrivateProfileStringW(sec, key, L"", buf, 64, ini.c_str())) continue;
            if (f.type == 'i') *(int*)((char*)&s + f.off) = _wtoi(buf);
            else *(float*)((char*)&s + f.off) = (float)_wtof(buf);
        }
    }
    if (s.width <= 0 || s.height <= 0) { int hz; DesktopMode(s.width, s.height, hz); }
    // The game's own anti-aliasing stays on (FXAA high), so the game always draws its FXAA pass, before the HUD;
    // the mod's anti-aliasing setting decides what that pass draws (PostFxGameAa), and changing it needs no restart.
    s.aa = 3;
    if (s.aaMode < 0 || s.aaMode > 8) s.aaMode = 8;
    if (!(s.taaSharp >= 0.f && s.taaSharp <= 1.f)) s.taaSharp = 0.5f;
    if (s.shadowRes > 8192) s.shadowRes = 8192;
    g_cfg = s;
    if (!exists) SettingsSave();
}

void SettingsSave() {
    std::wstring ini = IniPath();
    wchar_t sec[64], key[64], buf[64];
    WritePrivateProfileStringW(L"About", L"Mod", L"" ASMR_NAME " " ASMR_VERSION, ini.c_str());
    WritePrivateProfileStringW(L"About", L"Note", L"Change these in game: press F1 or Back+Start", ini.c_str());
    for (auto& f : kFields) {
        MultiByteToWideChar(CP_ACP, 0, f.section, -1, sec, 64);
        MultiByteToWideChar(CP_ACP, 0, f.key, -1, key, 64);
        // debug switches are only kept in the file while they are on
        if (!strcmp(f.section, "Debug") && f.type == 'i' && *(int*)((char*)&g_cfg + f.off) == 0) {
            WritePrivateProfileStringW(sec, key, nullptr, ini.c_str());
            continue;
        }
        if (f.type == 'i') swprintf(buf, 64, L"%d", *(int*)((char*)&g_cfg + f.off));
        else swprintf(buf, 64, L"%.4f", *(float*)((char*)&g_cfg + f.off));
        WritePrivateProfileStringW(sec, key, buf, ini.c_str());
    }
}

// The whole look at once (the OVERALL LOOK row and F1's button). 0: as the game draws it by itself at the best of its
// launcher's settings, every effect of the game on and nothing of the mod's. 1: with the mod's improvements, as the mod
// comes. Resolution, field of view, camera, controls and the like are left alone.
static void Look(Settings& s, int v) {
    const bool m = v == 1;
    s.preset = 4; s.aniso = 16; s.dxvkAniso = m; s.lodBias = 0.f;
    s.shadowDetail = 4; s.shadowRes = m ? 0 : 4096; s.shadowPlus = m; s.shadowDist = m; s.shadowNoPCF = 0;
    s.ssao = 3; s.lightShafts = 3; s.godRays = 1; s.particles = 3; s.drawDistance = m ? 5 : 3; s.cityLife = 3;
    s.motionBlur = 1; s.dof = 1; s.bloom = 1; s.heat = 1; s.halo = 1; s.lensFlare = 1; s.fog = 1; s.colorGrade = 1; s.gameGrain = 1; s.cameraShake = 1; s.webRushOverlay = 1;
    s.aaMode = m ? 8 : 1; s.taaSmaa = 1; s.taaSharp = 0.5f;
    s.vignetteOn = 0; s.chromaOn = 0; s.pfxEnabled = 1;
}
void SettingsLook(int v) { PostFxApplyPreset(v == 1 ? 1 : 0); Look(g_cfg, v); }
int SettingsLookNow() {
    for (int v = 0; v < 2; ++v) {
        Settings t = g_cfg; Look(t, v);
        bool same = g_cfg.pfxPreset == v;
        for (auto& f : kFields) if (f.type == 'i' ? *(int*)((char*)&t + f.off) != *(int*)((char*)&g_cfg + f.off) : fabsf(*(float*)((char*)&t + f.off) - *(float*)((char*)&g_cfg + f.off)) > 0.001f) same = false;
        if (same) return v;
    }
    return 2;
}

// Same values as GraphicsPreset.xml shipped with the game (0 Very Low .. 4 Amazing).
void SettingsApplyPreset(int p) {
    if (p < 0 || p > 4) return;
    static const int aniso[5] = {0, 2, 4, 8, 16};
    static const int dof[5]   = {0, 0, 0, 1, 1};
    static const int mb[5]    = {0, 0, 1, 1, 1};
    static const int city[5]  = {1, 1, 2, 2, 3};
    static const int dist[5]  = {1, 1, 2, 2, 3};
    static const int halo[5]  = {0, 0, 1, 1, 1};
    static const int bloom[5] = {0, 0, 0, 0, 1};
    static const int heat[5]  = {0, 0, 0, 1, 1};
    static const int part[5]  = {1, 1, 1, 3, 3};
    static const int shaft[5] = {1, 2, 1, 2, 3};
    static const int god[5]   = {0, 0, 1, 1, 1};
    static const int shad[5]  = {1, 2, 3, 4, 4};
    static const int ssao[5]  = {0, 0, 0, 1, 3};
    g_cfg.preset = p; g_cfg.aniso = aniso[p]; g_cfg.dof = dof[p]; g_cfg.motionBlur = mb[p];
    g_cfg.cityLife = city[p]; g_cfg.drawDistance = dist[p]; g_cfg.halo = halo[p]; g_cfg.bloom = bloom[p];
    g_cfg.heat = heat[p]; g_cfg.particles = part[p]; g_cfg.lightShafts = shaft[p]; g_cfg.godRays = god[p];
    g_cfg.shadowDetail = shad[p]; g_cfg.ssao = ssao[p];
}

// ---------------------------------------------------------------- registry (HKCU\Software\Activision\The Amazing Spider-Man 2 (TM))
static const wchar_t* kBase = L"Software\\Activision\\The Amazing Spider-Man 2 (TM)";

static HKEY OpenKey(const wchar_t* sub, bool create) {
    std::wstring p = std::wstring(kBase) + (sub && *sub ? L"\\" : L"") + (sub ? sub : L"");
    HKEY k = nullptr;
    if (create) RegCreateKeyExW(HKEY_CURRENT_USER, p.c_str(), 0, nullptr, 0, KEY_READ | KEY_WRITE, nullptr, &k, nullptr);
    else RegOpenKeyExW(HKEY_CURRENT_USER, p.c_str(), 0, KEY_READ, &k);
    return k;
}
static void SetDw(HKEY k, const wchar_t* name, DWORD v) {
    if (k) RegSetValueExW(k, name, 0, REG_DWORD, (const BYTE*)&v, 4);
}
static bool GetDw(HKEY k, const wchar_t* name, int& out) {
    DWORD v, sz = 4, type;
    if (!k || RegQueryValueExW(k, name, nullptr, &type, (BYTE*)&v, &sz) != ERROR_SUCCESS || type != REG_DWORD) return false;
    out = (int)v; return true;
}

// QualitySettings as this game's launcher writes it (GraphicsPreset.xml's numbers to bits).
DWORD QualityFlags(const Settings& s) {
    DWORD f = 0x200;
    if (s.drawDistance == 1) f |= 0x20000000; else if (s.drawDistance == 2) f |= 0x40000000; else if (s.drawDistance == 3) f |= 0x80000000; else if (s.drawDistance >= 4) f |= 0x100000;
    f |= s.halo ? 0x1000 : 0x800;
    if (s.particles == 1) f |= 0x01000000; else if (s.particles == 2) f |= 0x12000000; else if (s.particles == 3) f |= 0x10000000; else if (s.particles >= 4) f |= 0x18000000;
    if (s.lightShafts == 1) f |= 0x40; else if (s.lightShafts == 2) f |= 0x80; else if (s.lightShafts >= 3) f |= 0x100;
    if (s.godRays) f |= 0x40000;
    static const DWORD sd[5] = {0, 1, 2, 4, 8};
    f |= sd[s.shadowDetail < 0 ? 0 : s.shadowDetail > 4 ? 4 : s.shadowDetail];
    if (s.ssao == 1 || s.ssao == 2) f |= 0x10000; else if (s.ssao >= 3) f |= 0x20000;
    return f;
}
static DWORD RenderingFlags(const Settings& s) {
    DWORD f = 0;
    if (!s.dof) f |= 1;
    if (!s.bloom) f |= 2;
    if (!s.heat) f |= 4;
    return f;
}

void RegistryImport(Settings& s) {
    HKEY d = OpenKey(L"Settings\\Display", false);
    HKEY g = OpenKey(L"GameConfig", false);
    int v;
    if (GetDw(d, L"Width", v)) s.width = v;
    if (GetDw(d, L"Height", v)) s.height = v;
    if (GetDw(d, L"AntiAliasing", v)) s.aa = v;
    if (GetDw(d, L"MaxAniso", v)) s.aniso = v;
    if (GetDw(d, L"MotionBlur", v)) s.motionBlur = v;
    if (GetDw(d, L"Fullscreen", v)) s.displayMode = v ? DM_FULLSCREEN : DM_WINDOWED;
    if (GetDw(d, L"ForceShadowMapNoPCF", v)) s.shadowNoPCF = v;
    if (GetDw(d, L"RenderingFlags", v)) { s.dof = !(v & 1); s.bloom = !(v & 2); s.heat = !(v & 4); }
    if (GetDw(d, L"QualitySettings", v) && v) {
        s.drawDistance = (v & 0x20000000) ? 1 : (v & 0x40000000) ? 2 : (v & 0x100000) ? 4 : 3;
        s.halo = (v & 0x1000) != 0;
        s.particles = (v & 0x01000000) ? 1 : (v & 0x02000000) ? 2 : (v & 0x08000000) ? 4 : 3;
        s.lightShafts = (v & 0x40) ? 1 : (v & 0x80) ? 2 : (v & 0x100) ? 3 : 1;
        s.godRays = (v & 0x40000) != 0;
        s.shadowDetail = (v & 8) ? 4 : (v & 4) ? 3 : (v & 2) ? 2 : 1;
        s.ssao = (v & 0x20000) ? 3 : (v & 0x10000) ? 1 : 0;
    }
    if (GetDw(g, L"CityLifeDensity", v)) s.cityLife = v;
    if (GetDw(g, L"GraphicsPreset", v)) s.preset = 5;
    if (d) RegCloseKey(d);
    if (g) RegCloseKey(g);
}

// Render scale: the game renders at the resolution times the scale and the picture is scaled to the screen when
// it is shown (more than 100%: supersampling, sharper and smoother; less: faster). A picture of another size than
// the screen's needs a borderless window, so a scale other than 100% runs borderless for the session.
static int s_runMode = -1;
int g_renderW = 0, g_renderH = 0;
bool g_pictureScaled = false;   // the picture has another size than the window that shows it
void RunDisplayModeLatch() {
    if (g_cfg.renderScale < 50 || g_cfg.renderScale > 200) g_cfg.renderScale = 100;
    s_runMode = g_cfg.renderScale != 100 && g_cfg.displayMode == DM_FULLSCREEN ? DM_BORDERLESS : g_cfg.displayMode;
}
int RunDisplayMode() { if (s_runMode < 0) RunDisplayModeLatch(); return s_runMode; }

void RegistryApply() {
    if (g_cfg.dbgLanguage) {   // debug: the game's text language, set here before the engine reads it
        HKEY ins = OpenKey(L"Install", true);
        int lang = 0;
        bool had = GetDw(ins, L"Language", lang);
        if (g_cfg.dbgLanguage > 0) SetDw(ins, L"Language", (DWORD)g_cfg.dbgLanguage);
        else if (ins) RegDeleteValueW(ins, L"Language");
        Log("Debug language: Install\\Language was %s%d, now %d", had ? "" : "not set, ", lang, g_cfg.dbgLanguage);
        if (ins) RegCloseKey(ins);
    }
    HKEY d = OpenKey(L"Settings\\Display", true);
    HKEY g = OpenKey(L"GameConfig", true);
    HKEY sg = OpenKey(L"Settings\\Game", true);
    const Settings& s = g_cfg;
    int w = s.width, h = s.height;
    int mode = RunDisplayMode();
    if (mode == DM_BORDERLESS) {
        // Borderless renders at the chosen resolution and is scaled to the whole monitor.
        if (w <= 0 || h <= 0) { DEVMODEW dm = {}; dm.dmSize = sizeof(dm); EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm); w = dm.dmPelsWidth; h = dm.dmPelsHeight; }
        if (s.renderScale != 100 && w > 0 && h > 0) {
            int sw = (w * s.renderScale / 100) & ~1, sh = (h * s.renderScale / 100) & ~1;
            if (sw > 16384) { sh = sh * 16384 / sw & ~1; sw = 16384; }
            if (sh > 16384) { sw = sw * 16384 / sh & ~1; sh = 16384; }
            Log("Render scale %d%%: the game renders at %dx%d (shown at %dx%d)", s.renderScale, sw, sh, w, h);
            w = sw; h = sh;
        }
    }
    int hz = s.refresh;
    if (hz <= 0) {
        DEVMODEW dm = {}; dm.dmSize = sizeof(dm);
        hz = 60;
        for (DWORD i = 0; EnumDisplaySettingsW(nullptr, i, &dm); ++i)
            if ((int)dm.dmPelsWidth == w && (int)dm.dmPelsHeight == h && (int)dm.dmDisplayFrequency > hz) hz = dm.dmDisplayFrequency;
    }
    SetDw(d, L"Width", w);
    SetDw(d, L"Height", h);
    g_renderW = w; g_renderH = h;
    g_pictureScaled = s.renderScale != 100;
    if (mode == DM_BORDERLESS) {
        int dw, dh, dhz; DesktopMode(dw, dh, dhz);
        if (w != dw || h != dh) g_pictureScaled = true;
    }
    SetDw(d, L"RefreshRate", mode == DM_FULLSCREEN ? hz : 0);
    SetDw(d, L"Fullscreen", mode == DM_FULLSCREEN ? 1 : 0);
    // With VSync 1 in the registry this game holds itself to 30 FPS, so it is always told 0; the mod sets VSync itself (d3d.cpp).
    SetDw(d, L"VSync", 0);
    int ar = s.aspect < 0 || s.aspect > 6 ? 4 : s.aspect;
    g_aspectApplied = ar;                   // the picture's shape is set by AspectFix (patches.cpp); the game itself only knows 16:9
    ar = 3;
    SetDw(d, L"AspectRatio", ar);
    SetDw(d, L"AntiAliasing", s.aa);
    SetDw(d, L"TextureQuality", 3);
    SetDw(d, L"MaxAniso", s.aniso);
    SetDw(d, L"MotionBlur", 1);   // always there for the game: the mod's switch leaves its passes out at once (MotionBlurSkip)
    SetDw(d, L"QualitySettings", QualityFlags(s));
    SetDw(d, L"RenderingFlags", RenderingFlags(s));
    SetDw(d, L"ForceShadowMapNoPCF", s.shadowNoPCF ? 1 : 0);
    int p = s.preset > 4 ? 2 : s.preset;
    SetDw(g, L"GraphicsPreset", p);
    SetDw(g, L"FxPreset", p);
    SetDw(g, L"LightningPreset", p);
    SetDw(g, L"ShadowsPreset", p);
    SetDw(g, L"CityLifeDensity", s.cityLife);
    SetDw(g, L"AlreadyRun", 1);
    int safe = 0;
    if (sg && GetDw(sg, L"SafeMode", safe) && safe) { SetDw(sg, L"SafeMode", 0); Log("The game's safe mode (800x600) was switched on: off again"); }
    SetDw(sg, L"CleanQuit", 1);   // no "safe mode" fallback after a crash or a restart from the menu
    if (d) RegCloseKey(d);
    if (g) RegCloseKey(g);
    if (sg) RegCloseKey(sg);
    Log("Registry written: %dx%d @%d fullscreen=%d aspect=%d quality=0x%X rendering=0x%X", w, h, hz,
        mode == DM_FULLSCREEN, ar, QualityFlags(s), RenderingFlags(s));
}

void WriteDxvkConf() {
    std::wstring p = g_modDir + L"dxvk.conf";
    FILE* f = _wfopen(p.c_str(), L"w");
    if (!f) return;
    fprintf(f, "# Written by %s on every launch. Change these in game (F1 / Back+Start).\n", ASMR_NAME);
    fprintf(f, "# The game treats video memory as a signed 32-bit number, so report under 2 GB.\n");
    fprintf(f, "d3d9.maxAvailableMemory = 2048\n");
    fprintf(f, "d3d9.samplerAnisotropy = %d\n", g_cfg.dxvkAniso ? 16 : -1);
    fprintf(f, "d3d9.samplerLodBias = %.2f\n", g_cfg.lodBias);
    fprintf(f, "d3d9.maxFrameLatency = %d\n", g_cfg.frameLatency < 1 ? 1 : g_cfg.frameLatency > 3 ? 3 : g_cfg.frameLatency);
    fprintf(f, "d3d9.deferSurfaceCreation = False\n");
    if (g_cfg.gpuNvidia) {
        // The game has separate code for AMD cards (depth formats, shadow sampling) and tunes itself for the
        // GeForce cards it was made on; DXVK reports AMD for AMD and Intel GPUs. Report a GeForce GTX 680.
        fprintf(f, "# The game was tuned on GeForce cards; it is told it runs on one.\n");
        fprintf(f, "d3d9.customVendorId = 10de\n");
        fprintf(f, "d3d9.customDeviceId = 1180\n");
        fprintf(f, "d3d9.customDeviceDesc = \"NVIDIA GeForce GTX 680\"\n");
    }
    fclose(f);
}
