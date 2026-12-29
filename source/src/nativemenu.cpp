// The game's own Settings screen gets three more tabs, CONTROLLER, VIDEO and GRAPHICS, below GAME / CONTROLS / AUDIO.
//
// Nothing in the game's files is changed. The engine can copy an entity while it runs (it builds the rows of the
// pause menu that way), so the new parts are copies made when the screen is built: three tab titles (of AUDIO), three
// row labels (of ADJUST BRIGHTNESS) and four option boxes (of MAP ORIENTATION), each hung from the one above it at
// the same place the game's own rows use. Their words are given to the engine as text, in the game's language.
// CONTROLLER, VIDEO and GRAPHICS are pages shown on the GAME tab's panel: when one of them is opened the panel's
// three rows and the three added ones show that page's settings, and the page scrolls when it has more than six.
#include "engine_ui.h"
#include "MinHook.h"
#include <string>
using namespace eui;

void PatchesUpdate();
bool g_nativeTabs = false;

// ------------------------------------------------------------------ settings shown on the pages
// Every setting is a list of choices: a value and the text that names it.
struct Choice { int v; char key[24]; };
struct Item {
    const char* label;
    int  (*choices)(Choice* out);      // fills at most 32, returns the count
    int  (*get)();
    bool (*set)(int v);                // true when the change applies the next time the game starts
    bool round = false;                // choices without an order: the arrows go round. The others stop at their first and last one, so the
                                       // right arrow never leads from the highest to the lowest
};
static void C(Choice& c, int v, const char* key) { c.v = v; snprintf(c.key, sizeof(c.key), "%s", key); }
static int OnOff(Choice* c) { C(c[0], 0, "ASMR_OFF"); C(c[1], 1, "ASMR_ON"); return 2; }
static int LowMedHigh(Choice* c) { C(c[0], 1, "ASMR_LOW"); C(c[1], 2, "ASMR_MEDIUM"); C(c[2], 3, "ASMR_HIGH"); return 3; }
static int FourSteps(Choice* c) { LowMedHigh(c); C(c[3], 4, "ASMR_VERY_HIGH"); return 4; }
static bool Custom() { g_cfg.preset = 5; return true; }

// frame rate and field of view: the numbers ascending, with the automatic choice (0: the display's refresh
// rate, or the game's own field of view) placed where its value falls, so one step from it is a small change
static const int kFovVals[] = {50, 55, 60, 65, 70, 75, 80, 85, 90, 95, 100, 105, 110, 115, 120};
static const int kFpsVals[] = {30, 60, 75, 90, 100, 120, 144, 165, 175, 180, 200, 240, 280, 300, 360, 500};
static int NumberChoices(bool fps, Choice* c) {
    const int* v = fps ? kFpsVals : kFovVals;
    int n = fps ? (int)(sizeof(kFpsVals) / sizeof(int)) : (int)(sizeof(kFovVals) / sizeof(int));
    int autoVal = fps ? AutoFps() : (int)lroundf(FovCurrentBaseH());
    int m = 0; bool placed = false;
    for (int i = 0; i < n; ++i) {
        if (!placed && v[i] > autoVal) { C(c[m++], 0, fps ? "ASMR_AUTO" : "ASMR_DEFAULT"); placed = true; }
        char k[24];
        if (fps && v[i] >= 500) snprintf(k, 24, "ASMR_UNLIMITED"); else snprintf(k, 24, "ASMR_N_%d", v[i]);
        C(c[m++], v[i], k);
    }
    if (!placed) C(c[m++], 0, fps ? "ASMR_AUTO" : "ASMR_DEFAULT");
    return m;
}

// resolutions: the desktop's, or a common size the display supports
static const int kRes[][2] = {{1280, 720}, {1280, 800}, {1280, 1024}, {1366, 768}, {1440, 900}, {1600, 900}, {1680, 1050}, {1920, 1080},
    {1920, 1200}, {2560, 1080}, {2560, 1440}, {2560, 1600}, {3440, 1440}, {3840, 1600}, {3840, 2160}, {5120, 1440}, {5120, 2160}, {7680, 2160}};
static int ResChoices(Choice* c) {
    int m = 0; bool placed = false;           // DESKTOP comes beside the size it stands for, as AUTO does in the other lists
    static bool have[32]; static bool listed = false; static int deskW = 0, deskH = 0;
    if (!listed) {
        listed = true;
        DEVMODEW dm = {}; dm.dmSize = sizeof(dm);
        for (DWORD i = 0; EnumDisplaySettingsW(nullptr, i, &dm); ++i)
            for (int r = 0; r < (int)(sizeof(kRes) / sizeof(kRes[0])); ++r)
                if ((int)dm.dmPelsWidth == kRes[r][0] && (int)dm.dmPelsHeight == kRes[r][1]) have[r] = true;
        memset(&dm, 0, sizeof(dm)); dm.dmSize = sizeof(dm);
        if (EnumDisplaySettingsW(nullptr, ENUM_REGISTRY_SETTINGS, &dm)) { deskW = (int)dm.dmPelsWidth; deskH = (int)dm.dmPelsHeight; }
    }
    for (int r = 0; r < (int)(sizeof(kRes) / sizeof(kRes[0])) && m < 31; ++r) {
        if (!placed && (kRes[r][0] > deskW || (kRes[r][0] == deskW && kRes[r][1] > deskH))) { C(c[m++], 0, "ASMR_DESKTOP"); placed = true; }
        if (!have[r] && !(g_cfg.width == kRes[r][0] && g_cfg.height == kRes[r][1])) continue;
        char k[24]; snprintf(k, 24, "ASMR_R_%dX%d", kRes[r][0], kRes[r][1]);
        C(c[m++], kRes[r][0] << 16 | kRes[r][1], k);
    }
    if (!placed) C(c[m++], 0, "ASMR_DESKTOP");
    return m;
}

static const Item kVideo[] = {
    {"ASMR_RESOLUTION", ResChoices, [] { return g_cfg.width > 0 ? g_cfg.width << 16 | g_cfg.height : 0; },
        [](int v) { g_cfg.width = v >> 16; g_cfg.height = v & 0xffff; return true; }},
    {"ASMR_ASPECT_RATIO", [](Choice* c) { C(c[0], 4, "ASMR_AUTO"); C(c[1], 0, "ASMR_AR_5_4"); C(c[2], 1, "ASMR_AR_4_3"); C(c[3], 2, "ASMR_AR_16_10");
                                          C(c[4], 3, "ASMR_AR_16_9"); C(c[5], 5, "ASMR_AR_21_9"); C(c[6], 6, "ASMR_AR_32_9"); return 7; },
     [] { return g_cfg.aspect; }, [](int v) { g_cfg.aspect = v; return true; }, true},
    {"ASMR_RENDER_SCALE", [](Choice* c) { int m = 0; for (int p = 50; p <= 200; p += 10) { char k[24]; snprintf(k, 24, "ASMR_P_%d", p); C(c[m++], p, k); } return m; },
        [] { return g_cfg.renderScale; }, [](int v) { g_cfg.renderScale = v; return true; }},
    {"ASMR_DISPLAY_MODE", [](Choice* c) { C(c[0], DM_FULLSCREEN, "ASMR_FULLSCREEN"); C(c[1], DM_BORDERLESS, "ASMR_BORDERLESS"); C(c[2], DM_WINDOWED, "ASMR_WINDOWED"); return 3; },
        [] { return g_cfg.displayMode; }, [](int v) { g_cfg.displayMode = v; return true; }, true},
    {"ASMR_VSYNC", OnOff, [] { return g_cfg.vsync; }, [](int v) { g_cfg.vsync = v; return true; }},
    {"ASMR_FRAME_RATE", [](Choice* c) { return NumberChoices(true, c); }, [] { return g_cfg.fpsCap > 0 ? g_cfg.fpsCap : 0; },
        [](int v) { g_cfg.fpsCap = v; PatchesUpdate(); return false; }},
    {"ASMR_FIELD_OF_VIEW", [](Choice* c) { return NumberChoices(false, c); }, [] { return g_cfg.fov > 1.f ? (int)lroundf(g_cfg.fov) : 0; },
        [](int v) { g_cfg.fov = (float)v; PatchesUpdate(); return false; }},
    {"ASMR_CUTSCENE_FOV", OnOff, [] { return g_cfg.fovLockCutscenes; }, [](int v) { g_cfg.fovLockCutscenes = v; return false; }},
    {"ASMR_CAM_CENTER", [](Choice* c) { C(c[0], 0, "ASMR_OFF"); C(c[1], 1, "ASMR_SLOW"); C(c[2], 2, "ASMR_NORMAL"); return 3; },
        [] { return g_cfg.camCenter; }, [](int v) { g_cfg.camCenter = v; return false; }},
    {"ASMR_CAM_STAND_ZOOM", OnOff, [] { return g_cfg.camStandZoom; }, [](int v) { g_cfg.camStandZoom = v; return false; }},
    // -60 to 200 ms in steps of 20, and 10 ms (the default) between 0 and 20; the row shows the nearest choice
    {"ASMR_LIP_SYNC", [](Choice* c) { int m = 0; for (int v = -60; v <= 200; v += v == 0 ? 10 : v == 10 ? 10 : 20) { char k[24];
                                       if (v < 0) snprintf(k, 24, "ASMR_MS_M%d", -v); else snprintf(k, 24, "ASMR_MS_%d", v); C(c[m++], v, k); } return m; },
        [] { return g_cfg.lipSyncMs; }, [](int v) { g_cfg.lipSyncMs = v; return false; }},
    // Anti-aliasing: what the game's FXAA pass draws, and with SMAA Ultra two supersampling steps (the render
    // scale: 140% is about twice the pixels, 200% four times). Leaving a supersampling step puts the scale back.
    {"ASMR_ANTI_ALIASING", [](Choice* c) { C(c[0], 0, "ASMR_OFF"); C(c[1], 1, "ASMR_FXAA"); C(c[2], 6, "ASMR_FXAA_ULTRA"); C(c[3], 2, "ASMR_SMAA_LOW");
                                           C(c[4], 3, "ASMR_SMAA_MEDIUM"); C(c[5], 4, "ASMR_SMAA_HIGH"); C(c[6], 5, "ASMR_SMAA_ULTRA");
                                           C(c[7], 7, "ASMR_TSMAA"); C(c[8], 8, "ASMR_TAA"); C(c[9], 102, "ASMR_SMAA_SSAA_2X");
                                           C(c[10], 104, "ASMR_SMAA_SSAA_4X"); return 11; },
        [] { return g_cfg.aaMode == 5 && g_cfg.renderScale == 200 ? 104 : g_cfg.aaMode == 5 && g_cfg.renderScale == 140 ? 102 : g_cfg.aaMode; },
        [](int v) {
            int scale = v == 104 ? 200 : v == 102 ? 140 : (g_cfg.renderScale == 140 || g_cfg.renderScale == 200) ? 100 : g_cfg.renderScale;
            g_cfg.aaMode = v >= 100 ? 5 : v;
            bool restart = scale != g_cfg.renderScale;
            g_cfg.renderScale = scale;
            return restart; }},
    // TAA's sharpness, 0 to 100% (shown with every choice; it only does something with TAA)
    {"ASMR_TAA_SHARPNESS", [](Choice* c) { for (int i = 0; i <= 10; ++i) { char k[24]; snprintf(k, 24, "ASMR_P_%d", i * 10); C(c[i], i * 10, k); } return 11; },
        [] { return (int)lroundf(g_cfg.taaSharp * 10.f) * 10; }, [](int v) { g_cfg.taaSharp = v / 100.f; return false; }},
    {"ASMR_TAA_SMAA", OnOff, [] { return g_cfg.taaSmaa; }, [](int v) { g_cfg.taaSmaa = v; return false; }},
    {"ASMR_MOTION_BLUR", OnOff, [] { return g_cfg.motionBlur; }, [](int v) { g_cfg.motionBlur = v; return false; }},
    {"ASMR_DOF", OnOff, [] { return g_cfg.dof; }, [](int v) { g_cfg.dof = v; return false; }},
    {"ASMR_BLOOM", OnOff, [] { return g_cfg.bloom; }, [](int v) { g_cfg.bloom = v; return false; }},
    {"ASMR_VIGNETTE", OnOff, [] { return (int)(g_cfg.vignetteOn && g_cfg.vignette > 0.001f); },
        [](int v) { g_cfg.vignetteOn = v; if (v && g_cfg.vignette <= 0.001f) g_cfg.vignette = 0.35f; return false; }},
    {"ASMR_CHROMA", OnOff, [] { return (int)(g_cfg.chromaOn && g_cfg.chroma > 0.001f); },
        [](int v) { g_cfg.chromaOn = v; if (v && g_cfg.chroma <= 0.001f) g_cfg.chroma = 0.25f; return false; }},
    // the question about a new version on the main menu (update.cpp); its NEVER SHOW AGAIN turns this off
    {"ASMR_UPDATES", OnOff, [] { return g_cfg.updateCheck; }, [](int v) { UpdateCheckSet(v != 0); return v && !UpdateCanLook(); }},
};
// The whole look at once: as the game draws it by itself, or with the mod's improvements (SettingsLook).
static const Item kGraphics[] = {
    {"ASMR_LOOK", [](Choice* c) { C(c[0], 0, "ASMR_ORIGINAL"); C(c[1], 1, "ASMR_IMPROVED"); C(c[2], 2, "ASMR_CUSTOM"); return SettingsLookNow() == 2 ? 3 : 2; },   // CUSTOM is only there while it is the case
        [] { return SettingsLookNow(); }, [](int v) { if (v < 2) { SettingsLook(v); PatchesUpdate(); } return v < 2; }},
    {"ASMR_PRESET", [](Choice* c) { C(c[0], 0, "ASMR_VERY_LOW"); C(c[1], 1, "ASMR_LOW"); C(c[2], 2, "ASMR_MEDIUM"); C(c[3], 3, "ASMR_HIGH");
                                     C(c[4], 4, "ASMR_AMAZING"); C(c[5], 5, "ASMR_CUSTOM"); return 6; },
        [] { return g_cfg.preset; }, [](int v) { if (v <= 4) SettingsApplyPreset(v); else g_cfg.preset = 5; return true; }},
    {"ASMR_TEXTURE_FILTERING", [](Choice* c) { C(c[0], 0, "ASMR_OFF"); C(c[1], 2, "ASMR_X_2"); C(c[2], 4, "ASMR_X_4"); C(c[3], 8, "ASMR_X_8"); C(c[4], 16, "ASMR_X_16"); return 5; },
        [] { return g_cfg.dxvkAniso && g_cfg.renderer == R_VULKAN ? 16 : g_cfg.aniso; },
        [](int v) { g_cfg.aniso = v; g_cfg.dxvkAniso = v == 16; return Custom(); }},
    {"ASMR_SHADOW_QUALITY", [](Choice* c) { C(c[0], 1, "ASMR_LOW"); C(c[1], 2, "ASMR_MEDIUM"); C(c[2], 3, "ASMR_HIGH"); C(c[3], 4, "ASMR_VERY_HIGH"); return 4; },
        [] { return g_cfg.shadowDetail; }, [](int v) { g_cfg.shadowDetail = v; return Custom(); }},
    {"ASMR_SHADOW_RES", [](Choice* c) { int m = 0; for (int v = 1024; v <= 8192; v *= 2) { char k[24]; snprintf(k, 24, "ASMR_N_%d", v); C(c[m++], v, k);
                                                                                                          if (v == ShadowMapAuto()) C(c[m++], 0, "ASMR_AUTO"); } return m; },
        [] { return g_cfg.shadowRes; }, [](int v) { g_cfg.shadowRes = v; return true; }},
    {"ASMR_SHADOW_DIST", [](Choice* c) { C(c[0], 0, "ASMR_NORMAL"); C(c[1], 1, "ASMR_FAR"); C(c[2], 2, "ASMR_MAXIMUM"); return 3; },
        [] { return g_cfg.shadowDist; }, [](int v) { g_cfg.shadowDist = v; return false; }},
    {"ASMR_SHADOW_PLUS", OnOff, [] { return g_cfg.shadowPlus; }, [](int v) { g_cfg.shadowPlus = v; return false; }},
    {"ASMR_AO", [](Choice* c) { C(c[0], 0, "ASMR_OFF"); C(c[1], 1, "ASMR_LOW"); C(c[2], 3, "ASMR_HIGH"); return 3; },
        [] { return g_cfg.ssao; }, [](int v) { g_cfg.ssao = v; Custom(); return false; }},
    {"ASMR_LIGHT_SHAFTS", [](Choice* c) { C(c[0], 0, "ASMR_OFF"); C(c[1], 1, "ASMR_LOW"); C(c[2], 2, "ASMR_MEDIUM"); C(c[3], 3, "ASMR_HIGH"); return 4; }, [] { return g_cfg.lightShafts; }, [](int v) { g_cfg.lightShafts = v; Custom(); return false; }},
    {"ASMR_GOD_RAYS", OnOff, [] { return g_cfg.godRays; }, [](int v) { g_cfg.godRays = v; Custom(); return false; }},   // applies at once (shaders.cpp)
    {"ASMR_PARTICLES", FourSteps, [] { return g_cfg.particles; }, [](int v) { g_cfg.particles = v; Custom(); return false; }},
    // how far objects are drawn: 25, 50, 75 and 100% of the game's full distance (its best preset uses 75%), and past
    // it 200 and 400% (shadows.cpp)
    {"ASMR_DRAW_DISTANCE", [](Choice* c) { C(c[0], 1, "ASMR_LOW"); C(c[1], 2, "ASMR_MEDIUM"); C(c[2], 3, "ASMR_HIGH"); C(c[3], 4, "ASMR_VERY_HIGH");
                                           C(c[4], 5, "ASMR_ULTRA"); C(c[5], 6, "ASMR_MAXIMUM"); return 6; }, [] { return g_cfg.drawDistance; }, [](int v) { g_cfg.drawDistance = v; Custom(); return false; }},
    {"ASMR_LOD", [](Choice* c) { C(c[0], 0, "ASMR_NORMAL"); C(c[1], 1, "ASMR_HIGH"); C(c[2], 2, "ASMR_ULTRA"); return 3; },
        [] { return g_cfg.lodBias <= -0.9f ? 2 : g_cfg.lodBias <= -0.4f ? 1 : 0; },
        [](int v) { g_cfg.lodBias = v == 2 ? -1.f : v == 1 ? -0.5f : 0.f; return true; }},
    {"ASMR_CITY_LIFE", LowMedHigh, [] { return g_cfg.cityLife; }, [](int v) { g_cfg.cityLife = v; return Custom(); }},
    {"ASMR_HEAT", OnOff, [] { return g_cfg.heat; }, [](int v) { g_cfg.heat = v; return false; }},
    {"ASMR_HALO", OnOff, [] { return g_cfg.halo; }, [](int v) { g_cfg.halo = v; Custom(); return false; }},
    {"ASMR_LENS_FLARE", OnOff, [] { return g_cfg.lensFlare; }, [](int v) { g_cfg.lensFlare = v; return false; }},
    {"ASMR_FOG", OnOff, [] { return g_cfg.fog; }, [](int v) { g_cfg.fog = v; return false; }},
    {"ASMR_COLOR_GRADE", OnOff, [] { return g_cfg.colorGrade; }, [](int v) { g_cfg.colorGrade = v; return false; }},
    {"ASMR_GRAIN", OnOff, [] { return (int)(g_cfg.gameGrain || (g_cfg.pfxEnabled && g_cfg.grain > 0.001f)); },
        [](int v) { g_cfg.gameGrain = v; if (!v) g_cfg.grain = 0.f; return false; }},
    {"ASMR_CAM_SHAKE", OnOff, [] { return g_cfg.cameraShake; }, [](int v) { g_cfg.cameraShake = v; return false; }},
    {"ASMR_WEB_RUSH_OVERLAY", OnOff, [] { return g_cfg.webRushOverlay; }, [](int v) { g_cfg.webRushOverlay = v; return false; }},
    {"ASMR_HUD_EDGES", OnOff, [] { return g_cfg.hudEdges; }, [](int v) { g_cfg.hudEdges = v; return false; }},
};
// CONTROLLER: each row is one of the game's buttons (by what it does in the game) and the pad's button that does
// that job now. The row always shows the glyph of the game's button: the mod draws that glyph as the picture of
// the pad's button doing its job (buttons.cpp), so the row shows the pad's button, in the pad's style. Giving a job
// to a button that had another one gives that other job the button this row had (input.cpp, PadMapSet).
template<int B> static int PadChoices(Choice* c) {
    static const char* const kGlyph[PAD_MAPPED] = {"ASMR_PAD_A", "ASMR_PAD_B", "ASMR_PAD_X", "ASMR_PAD_Y", "ASMR_PAD_LB",
                                                   "ASMR_PAD_RB", "ASMR_PAD_LT", "ASMR_PAD_RT", "ASMR_PAD_BACK"};
    for (int p = 0; p < PAD_MAPPED; ++p) C(c[p], p, kGlyph[B]);
    return PAD_MAPPED;
}
template<int B> static int PadGet() { int m[PAD_MAPPED]; PadMap(m); return m[B]; }
template<int B> static bool PadSet(int v) { PadMapSet(B, v); return false; }
#define PAD_ROW(label, b) {label, PadChoices<b>, PadGet<b>, PadSet<b>, true}
static const Item kController[] = {
    PAD_ROW("ASMR_BTN_JUMP", 0), PAD_ROW("ASMR_BTN_ATTACK", 2), PAD_ROW("ASMR_BTN_WEB_SHOOT", 1), PAD_ROW("ASMR_BTN_DODGE", 3),
    PAD_ROW("ASMR_BTN_SWING_R", 7), PAD_ROW("ASMR_BTN_SWING_L", 6), PAD_ROW("ASMR_BTN_WEB_RUSH", 5), PAD_ROW("ASMR_BTN_WEB_PULL", 4),
    PAD_ROW("ASMR_BTN_PHONE", 8),
};
#undef PAD_ROW
static const int kPages = 3;                // VIDEO, GRAPHICS, CONTROLLER
static const Item* PageItems(int pg, int* n) {
    if (pg == 0) { *n = (int)(sizeof(kVideo) / sizeof(kVideo[0])); return kVideo; }
    if (pg == 2) { *n = (int)(sizeof(kController) / sizeof(kController[0])); return kController; }
    *n = (int)(sizeof(kGraphics) / sizeof(kGraphics[0])); return kGraphics;
}
static int CurrentIndex(const Item& it, const Choice* c, int m) {
    int cur = it.get(), best = 0;
    for (int i = 0; i < m; ++i) {
        if (c[i].v == cur) return i;
        if (abs(c[i].v - cur) < abs(c[best].v - cur)) best = i;
    }
    return best;
}
static const wchar_t* ValueText(const Item& it) {
    Choice c[32]; int m = it.choices(c);
    return m ? Str(c[CurrentIndex(it, c, m)].key) : nullptr;
}
static void Defaults(int pg) {
    if (pg == 2) {
        PadMapReset();
        SettingsSave();
        MenuNote("Every button does its own job again.");
        return;
    }
    if (pg == 0) {
        g_cfg.vsync = 1; g_cfg.fpsCap = 0; g_cfg.fov = 0.f; g_cfg.aaMode = 8; g_cfg.taaSharp = 0.5f; g_cfg.taaSmaa = 1; g_cfg.fovLockCutscenes = 1; g_cfg.lipSyncMs = 10;
        g_cfg.camCenter = 1; g_cfg.camStandZoom = 1;
        g_cfg.motionBlur = 1; g_cfg.dof = 1; g_cfg.bloom = 1; g_cfg.vignetteOn = 0; g_cfg.chromaOn = 0;
    } else {
        SettingsLook(1);
    }
    PatchesUpdate();
    SettingsSave();
    MenuNote("Defaults restored. Some of them take effect the next time the game starts.");
}

// ------------------------------------------------------------------ the GAME tab's rows
// The GAME tab object ("self", HUDDisplayMenu) keeps three 0x3c-byte rows from +0x28: label entity +0, callback
// +0x10, option box +0x14. Selected row +0x1b0, the Settings screen +0x1b4, input cool-down +0x1c0 (seconds), active
// flag +0x1c4, the tab's sound set +0x20.
struct Row {
    int ent = -1, opt = -1;
    int lText = -1, lTextOn = -1, lTextOff = -1, lMark = -1, lMarkOn = -1, lMarkOff = -1;
    int oText = -1, oTextOn = -1, oTextOff = -1, oMark = -1, oMarkOn = -1, oMarkOff = -1, oLeft = -1, oRight = -1, oLeftAnim = -1, oRightAnim = -1;
};
static const int kSlots = 6;               // rows a page shows: the GAME tab's three and three more
static Row s_slot[kSlots];
static const uint32_t kNext = 0xecd70fdb;  // the place on a row or title where the next one hangs ("Helper_Next")
static void Resolve(Row& r) {
    r.lText = Part(r.ent, 0x3ded0030); r.lTextOn = Anim(r.ent, r.lText, 0xca1ca029); r.lTextOff = Anim(r.ent, r.lText, 0x375df838);
    r.lMark = Part(r.ent, 0x891c1008); r.lMarkOn = Anim(r.ent, r.lMark, 0xfa035ff3); r.lMarkOff = Anim(r.ent, r.lMark, 0x61880a3f);
    r.oText = Part(r.opt, 0x9f47b0c8); r.oTextOn = Anim(r.opt, r.oText, 0x6a5a95da); r.oTextOff = Anim(r.opt, r.oText, 0x5e7f2e23);
    r.oMark = Part(r.opt, 0x891c1008); r.oMarkOn = Anim(r.opt, r.oMark, 0xfa035ff3); r.oMarkOff = Anim(r.opt, r.oMark, 0x61880a3f);
    r.oLeft = Part(r.opt, 0xdff8ae6f); r.oRight = Part(r.opt, 0xaa72e2e0);
    r.oLeftAnim = Anim(r.opt, r.oLeft, 0xe01ace3); r.oRightAnim = Anim(r.opt, r.oRight, 0x5d0268e2);
}
static uint8_t* s_self = nullptr;
template<class T> static T& F(uint32_t off) { return *(T*)(s_self + off); }

// Which tab is chosen: 0 GAME, 1 CONTROLS, 2 AUDIO (the game's own, in its order), 3 VIDEO, 4 GRAPHICS, 5 CONTROLLER;
// they are listed, and stepped through, in the order of kOrder. s_open: the page on the GAME tab's panel now, or -1.
static int s_vtab = 0, s_open = -1;
static const int kOrder[6] = {0, 1, 2, 5, 3, 4};
static int Page() { return s_vtab >= 3 && s_vtab < 3 + kPages ? s_vtab - 3 : -1; }
static int s_sel[kPages], s_off[kPages];    // selected setting and first row shown, per page
static int s_lastHover = -1;                // row the mouse was over
static int s_wheel = 0;                     // mouse wheel not yet turned into whole notches
static int s_tintIn = 0;                    // CONTROLLER: frames until the selected value gets its colours back
static bool s_laid = false;                 // the added option boxes are at their rows' heights

static void TabSound(uint32_t off) { uint8_t* set = F<uint8_t*>(0x20); if (set) Sound(*(uint32_t*)(set + off)); }

// The parts the GAME tab itself never shows: row 2's option box and rows 3 to 5.
static void ShowRow(int s, bool label, bool opt) {
    Row& r = s_slot[s];
    SetVis(r.ent, r.lText, label); SetVis(r.ent, r.lMark, label);
    SetVis(r.opt, r.oText, opt); SetVis(r.opt, r.oMark, opt); SetVis(r.opt, r.oLeft, opt); SetVis(r.opt, r.oRight, opt);
}
static void ShowRows(int pg) {
    int n = 0; if (pg >= 0) PageItems(pg, &n);
    for (int s = 0; s < kSlots; ++s) ShowRow(s, pg < 0 ? s < 3 : s_off[pg] + s < n, pg < 0 ? s < 2 : s_off[pg] + s < n);
}

static void Highlight(int slot, bool on) {
    if (slot < 0 || slot >= kSlots) return;
    Row& r = s_slot[slot];
    Play(r.ent, r.lText, on ? r.lTextOn : r.lTextOff); Play(r.ent, r.lMark, on ? r.lMarkOn : r.lMarkOff);
    // CONTROLLER: the selected row's value keeps the unselected (white) text colour, so its button picture keeps
    // its own colours
    Play(r.opt, r.oText, on && s_open != 2 ? r.oTextOn : r.oTextOff); Play(r.opt, r.oMark, on ? r.oMarkOn : r.oMarkOff);
}

static void PageTexts(int pg) {
    int n; const Item* it = PageItems(pg, &n);
    for (int s = 0; s < kSlots; ++s) {
        int i = s_off[pg] + s;
        if (i >= n) continue;
        Words(s_slot[s].ent, s_slot[s].lText, Str(it[i].label));
        Words(s_slot[s].opt, s_slot[s].oText, ValueText(it[i]));
    }
}

// The added option boxes hang from the same point as MAP ORIENTATION's; each is moved down to its row's height.
static void LayRows() {
    if (s_laid) return;
    float a[4] = {}, b[4] = {};
    WorldPos(s_slot[0].opt, a); WorldPos(s_slot[1].opt, b);
    float d = a[2] - b[2];
    if (!(fabsf(d) > 1e-4f && fabsf(d) < 100.f)) { Log("Settings menu: row heights not known yet (%.4f %.4f)", a[2], b[2]); return; }
    // the panel's points are scaled: how far one unit of a box's own place moves it
    float p1[4] = {0, 0, -d, 0}, w[4] = {};
    SetPos(s_slot[2].opt, p1);
    WorldPos(s_slot[2].opt, w);
    float k = (b[2] - w[2]) / d;
    if (!(k > 0.3f && k < 3.f)) k = 0.8087f;
    for (int s = 2; s < kSlots; ++s) { float p[4] = {0, 0, -d * (s - 1) / k, 0}; SetPos(s_slot[s].opt, p); }
    s_laid = true;
    Log("Settings menu: rows %.4f apart (scale %.4f)", d, k);
}

static void SetHeader(int pg) {
    static const char* const kName[kPages] = {"ASMR_TAB_VIDEO", "ASMR_TAB_GRAPHICS", "ASMR_TAB_CONTROLLER"};
    int bg = GetUi(0x6074c15c);             // the panel's frame, with the header (the game sets GAME each time it opens)
    if (pg >= 0) Words(bg, Part(bg, 0xdc62badb), Str(kName[pg]));
}

// ------------------------------------------------------------------ input on a page
static void Move(int pg, int d) {
    int n; PageItems(pg, &n);
    int oldSlot = s_sel[pg] - s_off[pg], oldOff = s_off[pg];
    s_sel[pg] = (s_sel[pg] + d + n) % n;
    if (s_sel[pg] < s_off[pg]) s_off[pg] = s_sel[pg];
    if (s_sel[pg] > s_off[pg] + kSlots - 1) s_off[pg] = s_sel[pg] - (kSlots - 1);
    int newSlot = s_sel[pg] - s_off[pg];
    PadMapCommit();
    if (s_off[pg] != oldOff) { PageTexts(pg); ShowRows(pg); }
    if (newSlot != oldSlot) { Highlight(oldSlot, false); Highlight(newSlot, true); }
    TabSound(d > 0 ? 0x20 : 0x1c);
    F<float>(0x1c0) = kCool;
}

static void Change(int pg, int d, bool round = false) {
    int n; const Item* it = PageItems(pg, &n);
    const Item& item = it[s_sel[pg]];
    Choice c[32]; int m = item.choices(c);
    if (m < 2) return;
    int i = CurrentIndex(item, c, m) + d;
    if ((i < 0 || i >= m) && m > 2 && !round && !item.round) return;
    i = (i + m) % m;
    bool restart = item.set(c[i].v);
    SettingsSave();
    if (pg == 1) PageTexts(pg);                             // a preset changes the other rows, and a row the preset's
    else { Row& r = s_slot[s_sel[pg] - s_off[pg]]; Words(r.opt, r.oText, Str(c[i].key)); }
    Row& r = s_slot[s_sel[pg] - s_off[pg]];
    Play(r.opt, d > 0 ? r.oRight : r.oLeft, d > 0 ? r.oRightAnim : r.oLeftAnim);   // arrow press
    TabSound(d > 0 ? 0x14 : 0x24);
    F<float>(0x1c0) = kCool;
    if (restart) MenuNote("This setting takes effect the next time the game starts.");
    static const char* const kPadName[PAD_MAPPED] = {"A", "B", "X", "Y", "LB", "RB", "LT", "RT", "Back"};
    if (pg == 2) Log("Settings menu: %s on the pad's %s", item.label, kPadName[c[i].v]);
    else Log("Settings menu: %s set to %s%s", item.label, c[i].key, restart ? " (after a restart)" : "");
}

static void PageInput(int pg) {
    if (Pressed(kDefault, 4)) { Defaults(pg); PageTexts(pg); TabSound(0xc); F<float>(0x1c0) = kCool; return; }
    // Holding a direction repeats it (after 0.4 s, about 8 rows or steps a second); the game's own menu input gives
    // one step per press.
    static int s_holdV = 0, s_holdH = 0; static DWORD s_holdStart = 0;
    float y = Axis(kAxisV), x = Axis(kAxisH);
    if (fabsf(y) > kStick) { Move(pg, y > 0 ? 1 : -1); s_holdV = y > 0 ? 1 : -1; s_holdH = 0; s_holdStart = GetTickCount(); return; }
    if (fabsf(x) > kStick) { Change(pg, x > 0 ? 1 : -1); s_holdH = x > 0 ? 1 : -1; s_holdV = 0; s_holdStart = GetTickCount(); return; }
    int hv, hh; InputHeld(&hv, &hh);
    if (s_holdV && hv != s_holdV) s_holdV = 0;
    if (s_holdH && hh != s_holdH) s_holdH = 0;
    if ((s_holdV || s_holdH) && GetTickCount() - s_holdStart > 400) {
        if (s_holdV) Move(pg, s_holdV); else Change(pg, s_holdH);
        F<float>(0x1c0) = 0.11f;
    }
}

static bool s_clickUp = true;               // the button was up since the last click: one click is one step, however long it is held

// The mouse on a page's rows, as on the game's own: a row is selected when the mouse moves onto it; a click on it
// changes it (left arrow: back, anywhere else: forward).
static bool PageMouse(int pg, const int* d) {
    const float* mv = (const float*)d;
    int hit = d[1], part = d[2];
    if (hit == -1 || !(mv[3] > 1e-6f || mv[4] > 1e-6f)) return false;
    int n; PageItems(pg, &n);
    int slot = -1;
    for (int s = 0; s < kSlots; ++s) if ((hit == s_slot[s].ent || hit == s_slot[s].opt) && s_off[pg] + s < n) slot = s;
    bool ready = F<float>(0x1c0) <= 0.f && F<uint8_t>(0x1c4);
    if (slot >= 0 && ready) {
        int i = s_off[pg] + slot;
        bool click = Pressed(kClick, -1) && s_clickUp;
        if (click) s_clickUp = false;
        if (s_sel[pg] != i && (slot != s_lastHover || click)) {
            Highlight(s_sel[pg] - s_off[pg], false);
            s_sel[pg] = i;
            PadMapCommit();
            Highlight(slot, true);
            TabSound(0x1c);
        }
        if (click && s_sel[pg] == i) {
            const Row& r = s_slot[slot];
            bool left = hit == r.opt && part == r.oLeft, right = hit == r.opt && part == r.oRight;
            Change(pg, left ? -1 : 1, !left && !right);
        }
    }
    if (ready) s_lastHover = slot;
    return slot >= 0;
}

// Mouse wheel: one row per notch, scrolling the page when the selection leaves it.
static void PageWheel(int pg) {
    s_wheel += (int)InterlockedExchange(&g_gameWheel, 0);
    while (s_wheel >= 120) { s_wheel -= 120; Move(pg, -1); }
    while (s_wheel <= -120) { s_wheel += 120; Move(pg, 1); }
}

// ------------------------------------------------------------------ GAME tab hooks
typedef void (__fastcall* Init_t)(uint8_t* self, void*);
typedef int  (__fastcall* Event_t)(uint8_t* self, void*, uint32_t ev, void* data);
typedef void (__fastcall* State_t)(uint8_t* self, void*, int arg);
static Init_t  o_Init, o_CInit;
static Event_t o_Event, o_CEvent;
static State_t o_State, o_List;

static void __fastcall Hk_Init(uint8_t* self, void* edx) {
    o_Init(self, edx);
    s_self = self; s_open = -1; s_laid = false;
    for (int s = 0; s < 3; ++s) { s_slot[s] = Row(); s_slot[s].ent = F<int>(0x28 + s * 0x3c); }
    s_slot[0].opt = F<int>(0x108); s_slot[1].opt = F<int>(0xdc);
    int bone = Bone(s_slot[2].ent, kNext), optParent = ParentOf(s_slot[1].opt), optBone = ParentBone(s_slot[1].opt);
    bool ok = s_slot[2].ent != -1 && s_slot[1].opt != -1 && optParent != -1 && bone != -1 && bone != 0xff;
    for (int s = 2; ok && s < kSlots; ++s) {
        if (s > 2) {
            s_slot[s] = Row();
            s_slot[s].ent = Clone(s_slot[2].ent);
            if (s_slot[s].ent == -1) { ok = false; break; }
            Attach(s_slot[s - 1].ent, s_slot[s].ent, bone);
            static const float zero[4] = {};
            SetPos(s_slot[s].ent, zero);
        }
        s_slot[s].opt = Clone(s_slot[1].opt);
        if (s_slot[s].opt == -1) { ok = false; break; }
        Attach(optParent, s_slot[s].opt, optBone);
    }
    Log("Settings menu: GAME tab %p, rows %08x/%08x %08x/%08x %08x/%08x %08x/%08x %08x/%08x %08x/%08x (box from %08x %d)%s", self,
        s_slot[0].ent, s_slot[0].opt, s_slot[1].ent, s_slot[1].opt, s_slot[2].ent, s_slot[2].opt, s_slot[3].ent, s_slot[3].opt,
        s_slot[4].ent, s_slot[4].opt, s_slot[5].ent, s_slot[5].opt, optParent, optBone, ok ? "" : ": not added");
    if (!ok) { s_self = nullptr; return; }
    for (auto& r : s_slot) Resolve(r);
    for (int s = 2; s < kSlots; ++s) { if (s > 2) Register(s_slot[s].ent); Register(s_slot[s].opt); Highlight(s, false); }
    ShowRows(-1);
}

static void ClosePage() {
    if (s_open < 0) return;
    Highlight(s_sel[s_open] - s_off[s_open], false);
    F<int>(0x1b0) = 0;
    PadMapCommit();
    s_open = -1;
}

static int __fastcall Hk_Event(uint8_t* self, void* edx, uint32_t ev, void* data) {
    if (self != s_self) return o_Event(self, edx, ev, data);
    if (ev == 0x705598e1 && data) {              // the panel opens
        ClosePage();
        for (int s = 0; s < kSlots; ++s) Highlight(s, false);
        int r = o_Event(self, edx, ev, data);    // the game's own words and values
        LayRows();
        s_open = Page();
        if (s_open >= 0) {
            s_sel[s_open] = 0; s_off[s_open] = 0; s_lastHover = -1; s_wheel = 0;
            InterlockedExchange(&g_gameWheel, 0);
            PageTexts(s_open);
            SetHeader(s_open);
            if (s_open == 2) s_tintIn = 8;       // as in Highlight, once the game has lit its first row (a few frames on)
        }
        ShowRows(s_open);
        return r;
    }
    if (ev == 0xf5a9ce6c || ev == 0xf24ccaa8) ClosePage();     // closed from outside (a click on another tab, the screen going)
    if (s_open >= 0 && ev == 0xa8 && data && State(self) == 0) { PageMouse(s_open, (const int*)data); return 1; }
    return o_Event(self, edx, ev, data);
}

typedef void (__fastcall* CloseTab_t)(uint8_t* self);
static void __fastcall Hk_State(uint8_t* self, void* edx, int arg) {
    if (self != s_self || s_open < 0) { o_State(self, edx, arg); return; }
    int pg = s_open;
    if (!Pressed(kClick, -1)) s_clickUp = true;
    // the game's own function, held off its rows by the cool-down: it moves the menu's pointer with the mouse
    float cd = F<float>(0x1c0);
    F<float>(0x1c0) = 16.f;
    o_State(self, edx, arg);
    cd -= 16.f - F<float>(0x1c0);
    F<float>(0x1c0) = cd;
    if (s_tintIn > 0 && --s_tintIn == 0) { Row& r = s_slot[s_sel[pg] - s_off[pg]]; Play(r.opt, r.oText, r.oTextOff); }
    if (!F<uint8_t>(0x1c4)) { InterlockedExchange(&g_gameWheel, 0); s_wheel = 0; return; }
    PageWheel(pg);
    if (cd > 0.f) return;
    if (Pressed(kBack, 4)) {
        TabSound(0x18);
        ClosePage();
        ((CloseTab_t)GL(0x10519ed0))(self);      // hides the panel and gives the input back to the tab list
        return;
    }
    PageInput(pg);
}

// ------------------------------------------------------------------ the Settings screen (tab list)
// HUDSettingMenu keeps its three tabs as pairs from +0x30: the tab's menu object and its title entity. Chosen tab
// +0x6c, the open one +0x70, the list active +0x75, input cool-down +0x48, sound set +0x28; the titles' text part
// +0x4c (animations on +0x50, off +0x54) and their bar +0x58 (+0x5c, +0x60). The mod's tabs use the GAME pair with
// their own title.
static uint8_t* s_cont = nullptr;
static int s_gameTitle = -1, s_title[kPages] = {-1, -1, -1};
static bool s_titlesLaid = false;
template<class T> static T& CF(uint8_t* c, uint32_t off) { return *(T*)(c + off); }
typedef void (__fastcall* Lit_t)(uint8_t* self);
static void LitOff(uint8_t* c) { ((Lit_t)GL(0x1051ba90))(c); }
static void LitOn(uint8_t* c) { ((Lit_t)GL(0x1051ba40))(c); }
static void ListSound(uint8_t* c, uint32_t off) { uint8_t* set = CF<uint8_t*>(c, 0x28); if (set) Sound(*(uint32_t*)(set + off)); }

static void SetVtab(uint8_t* c, int v) {
    s_vtab = v;
    CF<int>(c, 0x6c) = v < 3 ? v : 0;
    CF<int>(c, 0x34) = v < 3 ? s_gameTitle : s_title[v - 3];
}
// the game changed the tab itself (the mouse on CONTROLS or AUDIO)
static void SyncVtab(uint8_t* c) {
    int e = CF<int>(c, 0x6c);
    if (e == 1 || e == 2) { s_vtab = e; CF<int>(c, 0x34) = s_gameTitle; }
    else if (s_vtab == 1 || s_vtab == 2) { s_vtab = 0; CF<int>(c, 0x34) = s_gameTitle; }
}

static void __fastcall Hk_CInit(uint8_t* c, void* edx) {
    o_CInit(c, edx);
    s_cont = nullptr; s_vtab = 0; s_titlesLaid = false;
    s_gameTitle = CF<int>(c, 0x34);
    int prev = CF<int>(c, 0x44), bone = Bone(prev, kNext);      // AUDIO, the last tab
    bool ok = prev != -1 && bone != -1 && bone != 0xff;
    static const int order[kPages] = {2, 0, 1};                 // CONTROLLER, VIDEO, GRAPHICS from the top
    for (int k = 0; ok && k < kPages; ++k) {
        int t = Clone(CF<int>(c, 0x44));
        if (t == -1) { ok = false; break; }
        Attach(prev, t, bone);
        static const float zero[4] = {};
        SetPos(t, zero);
        Register(t);
        s_title[order[k]] = prev = t;
    }
    Log("Settings menu: screen %p, tabs VIDEO %08x GRAPHICS %08x CONTROLLER %08x (GAME %08x)%s", c, s_title[0], s_title[1], s_title[2], s_gameTitle,
        ok ? "" : ": not added");
    if (ok) { s_cont = c; g_nativeTabs = true; }
}

// The six titles sit a little closer together than the game's three, so the last one stays inside the frame.
static void LayTitles(uint8_t* c) {
    if (s_titlesLaid) return;
    float a[4] = {}, b[4] = {};
    WorldPos(s_gameTitle, a); WorldPos(CF<int>(c, 0x3c), b);
    float d = a[2] - b[2];
    if (!(fabsf(d) > 1e-4f && fabsf(d) < 100.f)) { Log("Settings menu: tab heights not known yet (%.4f %.4f)", a[2], b[2]); return; }
    float lift[4] = {0, 0, d * 0.11f, 0};
    int all[5] = {CF<int>(c, 0x3c), CF<int>(c, 0x44), s_title[2], s_title[0], s_title[1]};
    for (int e : all) SetPos(e, lift);
    s_titlesLaid = true;
    Log("Settings menu: tabs %.4f apart, moved up %.4f each", d, lift[2]);
}

static void SetupTitles(uint8_t* c) {
    static const char* const kName[kPages] = {"ASMR_TAB_VIDEO", "ASMR_TAB_GRAPHICS", "ASMR_TAB_CONTROLLER"};
    for (int k = 0; k < kPages; ++k) {
        Words(s_title[k], CF<int>(c, 0x4c), Str(kName[k]));
        Play(s_title[k], CF<int>(c, 0x4c), CF<int>(c, 0x54));
        Play(s_title[k], CF<int>(c, 0x58), CF<int>(c, 0x60));
    }
}

static void Step(uint8_t* c, int dir) {
    SyncVtab(c);
    int pos = 0;
    while (pos < 3 + kPages && kOrder[pos] != s_vtab) ++pos;
    LitOff(c);
    SetVtab(c, kOrder[(pos % (3 + kPages) + dir + 3 + kPages) % (3 + kPages)]);
    LitOn(c);
    ListSound(c, dir > 0 ? 0x20 : 0x1c);
    CF<float>(c, 0x48) = kCool + Dt();
}

static void __fastcall Hk_List(uint8_t* c, void* edx, int arg) {
    if (c == s_cont && !CF<uint8_t>(c, 0x76) && CF<uint8_t>(c, 0x75) && CF<float>(c, 0x48) - Dt() <= 0.f && !Pressed(kAccept, 4) && !Pressed(kBack, 4)) {
        float y = Axis(kAxisV);
        if (fabsf(y) > kStick) Step(c, y > 0 ? 1 : -1);     // the cool-down keeps the game from stepping its own three
    }
    o_List(c, edx, arg);
}

static int __fastcall Hk_CEvent(uint8_t* c, void* edx, uint32_t ev, void* data) {
    if (c != s_cont) return o_CEvent(c, edx, ev, data);
    if (ev == 0x705598e1 && data) {              // the screen opens, on its GAME tab
        SetVtab(c, 0);
        int r = o_CEvent(c, edx, ev, data);
        SetupTitles(c);
        LayTitles(c);
        return r;
    }
    if (ev == 0xa8 && data) {
        // a title the game does not know as one of its three: the mod's, or GAME's while its place holds one of the mod's
        const int* d = (const int*)data; const float* mv = (const float*)data;
        int hit = d[1];
        SyncVtab(c);
        int target = -1;
        if (hit != -1 && hit != CF<int>(c, 0x34)) {
            for (int k = 0; k < kPages; ++k) if (hit == s_title[k]) target = 3 + k;
            if (hit == s_gameTitle) target = 0;
        }
        if (target >= 0 && target != s_vtab && CF<float>(c, 0x48) <= 0.f && CF<uint8_t>(c, 0x75) && (mv[3] > 1e-6f || mv[4] > 1e-6f)) {
            LitOff(c);
            SetVtab(c, target);
            LitOn(c);
            ListSound(c, 0x1c);
        }
        int r = o_CEvent(c, edx, ev, data);      // a click on the chosen tab, and the game's own titles
        SyncVtab(c);
        return r;
    }
    if (ev == 0xf24ccaa8) { int r = o_CEvent(c, edx, ev, data); SetVtab(c, 0); return r; }   // the screen goes away
    return o_CEvent(c, edx, ev, data);
}

// ------------------------------------------------------------------ the menus' keys
// GameLogic keeps four places for each action's keys (0x106F7840, 0x70 bytes an action, 0x1c a key: kind, key, four unused, flags) and
// fills the menus' two (up/down, left/right) with W A S D and the arrow keys. Then it reads input.dat, which the game comes with, and that
// takes the arrow keys away again (it has W A S D only). They are put back into the free places, before the game takes the table over.
static void MenuKeys() {
    struct Key { int kind, key, z[4]; uint16_t flags, pad; };
    static_assert(sizeof(Key) == 0x1c, "key size");
    static const struct { int action, neg, pos; } kArrows[] = {{kAxisH, 48, 49}, {kAxisV, 50, 51}};      // left, right; up, down
    const int* ids = (const int*)GL(0x105ad3d8);
    Key* table = (Key*)GL(0x106f7840);
    if (*(Key**)GL(0x106784dc) != table || ids[0] != 0x19) { Log("Menu keys: this GameLogic.dll is not the known version"); return; }
    auto keys = [&](int action) -> Key* { for (int i = 0; i < 99; ++i) if (ids[i] == action) return table + i * 4; return nullptr; };
    auto add = [&](int action, int key, uint16_t flags) {
        Key* k = keys(action);
        if (!k) return 0;
        int n = 0;
        for (; n < 4 && k[n].kind; ++n) if (k[n].kind == 2 && k[n].key == key) return 0;     // there already
        if (n == 0 || n == 4) return 0;
        for (int i = 0; i < n; ++i) k[i].flags |= 0x100;                                      // more than one key
        k[n] = Key{2, key, {}, flags, 0};
        return 1;
    };
    int n = 0;
    for (auto& a : kArrows) n += add(a.action, a.pos, 0x500) + add(a.action, a.neg, 0x501);
    Log("Menu keys: arrow keys %s (%d of 4)", n == 4 ? "added" : n ? "added in part" : "there already", n);
}

// ------------------------------------------------------------------ install
void NativeMenuInstall(HMODULE gameLogic) {
    if (gl || !gameLogic) return;
    gl = (uint8_t*)gameLogic;
    MenuKeys();
    if (!g_cfg.nativeRows) { Log("Settings menu tabs off (setting)"); return; }
    bool known = Expect(0x105178d0, "55 8B EC 83 E4 F8 81 EC A4 00 00 00") && Expect(0x1051a220, "55 8B EC 83 E4 F8 8B 45 08 83 EC 3C") &&
                 Expect(0x10518470, "55 8B EC 83 E4 F8 83 EC 10 A1") && Expect(0x1051aa10, "55 8B EC 83 E4 F8 83 EC 64 A1") &&
                 Expect(0x1051bd50, "8B 44 24 04 83 EC 1C 56 8B F1 3D 6F 59 8D") && Expect(0x1051b1f0, "55 8B EC 83 E4 F8 83 EC 08 56 8B F1 57 80") &&
                 Expect(0x1051ba90, "56 6A 00 6A FF 8B F1 6A 00 FF 76 54") && Expect(0x1051ba40, "56 6A 00 6A FF 8B F1 6A 00 FF 76 50");
    if (!known) { Log("Settings menu tabs: this GameLogic.dll is not the known version"); return; }
    bool ok = CodeHook(GL(0x105178d0), (void*)&Hk_Init, (void**)&o_Init, "GAME tab set-up") &&
              CodeHook(GL(0x1051a220), (void*)&Hk_Event, (void**)&o_Event, "GAME tab events") &&
              CodeHook(GL(0x10518470), (void*)&Hk_State, (void**)&o_State, "GAME tab input") &&
              CodeHook(GL(0x1051aa10), (void*)&Hk_CInit, (void**)&o_CInit, "Settings screen set-up") &&
              CodeHook(GL(0x1051bd50), (void*)&Hk_CEvent, (void**)&o_CEvent, "Settings screen events") &&
              CodeHook(GL(0x1051b1f0), (void*)&Hk_List, (void**)&o_List, "Settings screen tab list");
    Log(ok ? "Settings menu: CONTROLLER, VIDEO and GRAPHICS tabs added" : "Settings menu tabs: hooking failed");
}
