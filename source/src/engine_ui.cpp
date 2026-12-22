// The mod's words and small helpers for the game's menus (engine_ui.h)
#include "engine_ui.h"

namespace eui {
uint8_t* gl = nullptr;

struct Word { const char* key; const wchar_t* t[7]; };
static const Word kWords[] = {
#include "menu_strings.inc"
};

// The language of the game's texts: SETTINGS as the game's own text table has it.
int Language() {
    static int s_lang = -1; static DWORD s_at = 0;
    if (s_lang >= 0 && GetTickCount() - s_at < 5000) return s_lang;
    s_at = GetTickCount();
    wchar_t b[64] = {};
    StringText(b, 60, GameString(0x48e18153));
    static const wchar_t* const kSettings[7] = {L"SETTINGS", L"PARAM", L"EINSTELL", L"IMPOSTA", L"CONFIGURA", L"\x041d\x0410\x0421\x0422", L"AJUSTES"};
    int l = 0;
    for (int i = 0; i < 7; ++i) if (!wcsncmp(b, kSettings[i], wcslen(kSettings[i]))) l = i;
    if (l != s_lang) Log("Menu words: language %d (the game says \"%ls\")", l, b);
    return s_lang = l;
}

const wchar_t* Str(const char* key) {
    int l = Language();
    for (const Word& w : kWords) if (!strcmp(w.key, key)) return w.t[l] ? w.t[l] : w.t[0];
    static wchar_t s_miss[4][32]; static int s_k = 0;      // a number without an entry of its own: ASMR_N_72
    s_k = (s_k + 1) & 3;
    const char* p = strrchr(key, '_');
    swprintf(s_miss[s_k], 32, L"%hs", p ? p + 1 : key);
    return s_miss[s_k];
}

void Words(int e, int part, const wchar_t* s) {
    if (e == -1 || part == -1 || !s) return;
    SetText(e, part, GameString(0x63785fa6));
    SetWide(e, part, s);
}

bool Expect(uint32_t va, const char* hex) {
    uint8_t b[32]; int n = 0;
    for (const char* p = hex; *p && n < 32;) {
        char* end; unsigned long v = strtoul(p, &end, 16);
        if (end == p) break;
        b[n++] = (uint8_t)v; p = end;
    }
    return !memcmp(GL(va), b, n);
}
}
