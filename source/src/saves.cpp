// Saves: copies of the game's autosave, and LOAD GAME in the main menu to go back to one of them.
//
// The game keeps one save of the story, Sav_Slot0.fpop, written by its SaveGameManager (GameLogic.dll) at checkpoints:
// 0x105009d0 fills a buffer from the progress object ([0x10678be4], 0x104fce40) and hands it to the engine; reading,
// 0x104ff250 takes the buffer the engine read and puts it in the progress object (0x104fcee0). The save's size is at
// +4 of the buffer (151200 bytes).
//
// Copies: each time the game writes its save, the mod keeps the same buffer in ASM2Reborn\saves: current.asmrsave
// (the save as the game last wrote it) and previous-1 / previous-2.asmrsave (the two saves before it). Saves made
// less than two minutes apart replace the current copy instead of pushing the previous ones out; the first save of each
// session always counts as a new one. When the game reads a save that is not the current copy (the save was changed
// outside the game), that save becomes the current copy.
//
// LOAD GAME: the main menu (HUDMainMenu) has five rows, CONTINUE, NEW GAME, SETTINGS, CREDITS and QUIT GAME. The mod
// adds a sixth (a copy of the last, hung below it) and runs the list itself, as two pages:
//   main:       CONTINUE, LOAD GAME, NEW GAME, SETTINGS, CREDITS, QUIT GAME
//   LOAD GAME:  CURRENT AUTOSAVE, <date>, PREVIOUS AUTOSAVES, <date>, <date>, BACK
// with the game's own actions, sounds and looks. The section titles and empty copies are dimmed, and the selection (keys,
// pad or mouse) steps over them; the dates are in the short date and time of Windows' settings. Choosing a copy asks
// with the game's own YES / NO box; YES puts the copy in the progress object as the game does with the save it reads,
// has the menu read the progress again, and then does what CONTINUE does. The copy becomes the game's save at the
// game's next save. Without a save the game leaves CONTINUE out, and LOAD GAME is dimmed.
#include "engine_ui.h"
#include "MinHook.h"
#include <shlobj.h>
#include <string>
using namespace eui;

static const uint32_t kMaxSave = 0x80000;
static uint32_t SaveSize(const uint8_t* d) { return *(const uint32_t*)(d + 4); }
static bool LooksLikeSave(const uint8_t* d) { return *(const uint32_t*)d == 1 && SaveSize(d) > 0x80 && SaveSize(d) <= kMaxSave; }

// ------------------------------------------------------------------ the copies (ASM2Reborn\saves)
// a file: "ASM2SAVE", u32 1, u32 size, the time of the save (SYSTEMTIME, local), then the game's buffer
struct Copy { bool valid = false; std::vector<uint8_t> data; SYSTEMTIME when = {}; };
static Copy s_copy[3];                     // 0 current, 1 the save before it, 2 the one before that
static const wchar_t* const kCopyFile[3] = {L"current.asmrsave", L"previous-1.asmrsave", L"previous-2.asmrsave"};
static const char kMagic[8] = {'A', 'S', 'M', '2', 'S', 'A', 'V', 'E'};
static const size_t kHead = 32;
static std::wstring CopyDir() { return g_modDir + (g_cfg.dbgSaveProbe ? L"saves-test\\" : L"saves\\"); }

static void ReadCopies() {
    for (int i = 0; i < 3; ++i) {
        Copy& c = s_copy[i];
        c.valid = false;
        std::wstring path = CopyDir() + kCopyFile[i];
        FILE* f = _wfopen(path.c_str(), L"rb");
        if (!f) continue;
        uint8_t hdr[kHead];
        bool ok = fread(hdr, 1, kHead, f) == kHead && !memcmp(hdr, kMagic, 8);
        uint32_t n = ok ? *(uint32_t*)(hdr + 12) : 0;
        if (ok && n > 0x80 && n <= kMaxSave) { c.data.resize(n); ok = fread(c.data.data(), 1, n, f) == n && LooksLikeSave(c.data.data()) && SaveSize(c.data.data()) == n; }
        else ok = false;
        fclose(f);
        if (!ok) { Log("Saves: %ls isn't a save copy: left out", path.c_str()); continue; }
        memcpy(&c.when, hdr + 16, sizeof(SYSTEMTIME));
        c.valid = true;
    }
}

// The files are written on a thread of their own, from a snapshot, so the game never waits for the disk.
static CRITICAL_SECTION s_ioCs;
static HANDLE s_ioEvent = nullptr;
static Copy s_ioSnap[3]; static bool s_ioPending = false;
static DWORD WINAPI IoThread(void*) {
    static Copy buf[3];
    for (;;) {
        WaitForSingleObject(s_ioEvent, INFINITE);
        EnterCriticalSection(&s_ioCs);
        bool go = s_ioPending; s_ioPending = false;
        if (go) for (int i = 0; i < 3; ++i) buf[i] = s_ioSnap[i];
        LeaveCriticalSection(&s_ioCs);
        if (!go) continue;
        std::wstring dir = CopyDir();
        CreateDirectoryW(dir.c_str(), nullptr);
        for (int i = 0; i < 3; ++i) {
            std::wstring path = dir + kCopyFile[i];
            if (!buf[i].valid) { DeleteFileW(path.c_str()); continue; }
            std::vector<uint8_t> out(kHead + buf[i].data.size());
            uint32_t n = (uint32_t)buf[i].data.size();
            memcpy(out.data(), kMagic, 8); *(uint32_t*)(&out[8]) = 1; *(uint32_t*)(&out[12]) = n;
            memcpy(&out[16], &buf[i].when, sizeof(SYSTEMTIME));
            memcpy(&out[kHead], buf[i].data.data(), n);
            // the same bytes already there: nothing to write
            FILE* r = _wfopen(path.c_str(), L"rb");
            if (r) {
                std::vector<uint8_t> old(out.size() + 1);
                bool same = fread(old.data(), 1, old.size(), r) == out.size() && !memcmp(old.data(), out.data(), out.size());
                fclose(r);
                if (same) continue;
            }
            std::wstring tmp = path + L".tmp";
            FILE* f = _wfopen(tmp.c_str(), L"wb");
            if (!f) { Log("Saves: can't write %ls", tmp.c_str()); continue; }
            bool ok = fwrite(out.data(), 1, out.size(), f) == out.size();
            ok = fclose(f) == 0 && ok;
            if (!ok || !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                DeleteFileW(tmp.c_str());
                Log("Saves: couldn't write %ls", path.c_str());
            }
        }
    }
    return 0;
}
static void WriteCopies() {
    EnterCriticalSection(&s_ioCs);
    for (int i = 0; i < 3; ++i) s_ioSnap[i] = s_copy[i];
    s_ioPending = true;
    LeaveCriticalSection(&s_ioCs);
    SetEvent(s_ioEvent);
}

// The time of the game's own save file (for a save the mod did not see being written), found in the folders the game
// may use.
static bool SaveFileTime(SYSTEMTIME* out) {
    static const int kDirs[3] = {CSIDL_LOCAL_APPDATA, CSIDL_PERSONAL, CSIDL_APPDATA};
    FILETIME best = {}; bool found = false;
    for (int d : kDirs) {
        wchar_t p[MAX_PATH];
        if (FAILED(SHGetFolderPathW(nullptr, d, nullptr, 0, p))) continue;
        std::vector<std::wstring> dirs = {std::wstring(p) + L"\\Activision\\The Amazing Spider-Man 2 (TM)\\"};
        for (size_t k = 0; k < dirs.size() && k < 64; ++k) {
            WIN32_FIND_DATAW fd;
            HANDLE h = FindFirstFileW((dirs[k] + L"*").c_str(), &fd);
            if (h == INVALID_HANDLE_VALUE) continue;
            do {
                if (fd.cFileName[0] == L'.') continue;
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { dirs.push_back(dirs[k] + fd.cFileName + L"\\"); continue; }
                if (_wcsnicmp(fd.cFileName, L"Sav_Slot0", 9)) continue;
                if (!found || CompareFileTime(&fd.ftLastWriteTime, &best) > 0) { best = fd.ftLastWriteTime; found = true; }
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
    FILETIME lt;
    return found && FileTimeToLocalFileTime(&best, &lt) && FileTimeToSystemTime(&lt, out);
}

static bool s_curThisSession = false;     // the current copy was made in this session
static DWORD s_curSince = 0;              // ... starting then (later saves within two minutes replace it)
static const DWORD kSameSaveMs = 120000;
static DWORD s_contTick = 0;              // CONTINUE was chosen then, on the save that is the current copy
static void LogTime(const char* what, const SYSTEMTIME& t) {
    Log("Saves: %s (saved %04d-%02d-%02d %02d:%02d:%02d)", what, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
}
// A save the game wrote (or read, when it isn't the current copy): it becomes the current copy.
static void Keep(const uint8_t* buf, bool read) {
    if (!buf || !LooksLikeSave(buf)) { Log("Saves: a save of another kind (%08X %08X): no copy", buf ? *(uint32_t*)buf : 0, buf ? SaveSize(buf) : 0); return; }
    uint32_t n = SaveSize(buf);
    if (s_copy[0].valid && s_copy[0].data.size() == n && !memcmp(s_copy[0].data.data(), buf, n)) return;
    DWORD now = GetTickCount();
    // the game saves again right after CONTINUE, with the same progress: that is still the current copy
    bool again = !read && s_contTick && now - s_contTick < 30000;
    s_contTick = 0;
    bool push = s_copy[0].valid && !again && (read || !s_curThisSession || now - s_curSince >= kSameSaveMs);
    if (push) { std::swap(s_copy[2], s_copy[1]); std::swap(s_copy[1], s_copy[0]); }
    again = again && s_copy[0].valid;
    s_copy[0].data.assign(buf, buf + n);
    s_copy[0].valid = true;
    SYSTEMTIME was = s_copy[0].when;
    if (again) s_copy[0].when = was;                                   // (its time stays the save's)
    else if (!read) GetLocalTime(&s_copy[0].when);
    else if (!SaveFileTime(&s_copy[0].when)) { Log("Saves: the game's save file wasn't found; its time is taken as now"); GetLocalTime(&s_copy[0].when); }
    if (!read && !again && (push || !s_curThisSession)) { s_curThisSession = true; s_curSince = now; }
    LogTime(read ? (push ? "the save the game read is new: now the current copy" : "the save the game read is now the current copy")
                 : again ? "the game saved again after CONTINUE: current copy updated"
                 : (push ? "the game saved: a new current copy, the others moved down" : "the game saved: current copy updated"),
            s_copy[0].when);
    WriteCopies();
}

// ------------------------------------------------------------------ the game's saving and reading
typedef void (__fastcall* Write_t)(uint8_t* self, void*);
typedef void (__fastcall* Read_t)(uint8_t* self, void*, int err);
static Write_t o_Write;
static Read_t o_Read;
static void __fastcall Hk_Write(uint8_t* self, void* edx) {
    o_Write(self, edx);
    if (const uint8_t* b = *(uint8_t**)(self + 0x24)) Keep(b, false);
}
static void __fastcall Hk_Read(uint8_t* self, void* edx, int err) {
    bool story = err == 0 && self[0x3c] == 0;        // (the other file it reads this way holds the game's settings)
    o_Read(self, edx, err);
    if (story) if (const uint8_t* b = *(uint8_t**)(self + 0x24)) Keep(b, true);
}
typedef void (__fastcall* PutProgress_t)(void* progress, void*, const uint8_t* buf, int, int);
static bool PutCopy(int k) {
    uint8_t* progress = *(uint8_t**)GL(0x10678be4);
    const Copy& c = s_copy[k];
    if (!progress || !c.valid) return false;
    uint32_t want = *(uint32_t*)(progress + 0x1bf8);          // the size this game's saves have
    if (c.data.size() != want) { Log("Saves: the copy doesn't fit this game's saves (%u bytes against %u)", (unsigned)c.data.size(), want); return false; }
    ((PutProgress_t)GL(0x104fcee0))(progress, nullptr, c.data.data(), 0, 0);
    *GL(0x105cc22f) = 1;                                      // the progress is there (as 0x104ff250 sets it)
    return true;
}

// ------------------------------------------------------------------ the main menu
// HUDMainMenu: five rows of {entity, action} from +0x3c; chosen row +0xa4, input cool-down +0xa8, active +0x166, a save
// is there +0x164, sound set +0x34; the rows' text part +0x8c (animations on +0x90, off +0x94) and bar +0x98 (+0x9c,
// +0xa0). Its list is state 2, the choice of difficulty state 3.
template<class T> static T& M(uint8_t* m, uint32_t off) { return *(T*)(m + off); }
typedef void (__fastcall* Plain_t)(uint8_t* m);
static const uint32_t kActContinue = 0x1054df10, kActNew = 0x1054dfb0, kActSettings = 0x1054e070, kActCredits = 0x104ff930, kActQuit = 0x1054e100;
enum { kMain, kLoad };
enum { A_NONE, A_CONTINUE, A_LOADPAGE, A_NEW, A_SETTINGS, A_CREDITS, A_QUIT, A_PICK0, A_PICK1, A_PICK2, A_BACK };
struct RowDef { uint32_t game; const wchar_t* text; int act; bool shown, pick; };
static uint8_t* s_menu = nullptr;           // the main menu while it exists
static int s_ent[6] = {-1, -1, -1, -1, -1, -1};
static RowDef s_rows[6];
static int s_page = kMain, s_sel = 0;
static bool s_hasSave = false;
static wchar_t s_dateText[3][64];
static float s_open = -1.f;                  // seconds the main menu has been up, in the menu's own time (its rows run below the start screen already); -1: not yet
static int s_confirm = 0;                   // the YES / NO box is up for copy (value - 1)
static const uint32_t kBoxId = 0x41534d32;
static const float kDim = 0.4f;

static void Alpha(int e, float a) { if (e != -1) ((void(__cdecl*)(int, int, float))Fn(kGfx, 0x68))(e, 0, a); }
static void Layer(int e, bool on) { if (e != -1) ((void(__cdecl*)(int, int, int))Fn(kGfx, 0xc))(e, 0, on ? 0x10 : 0); }   // drawn by the menu's camera, or not
static bool AnyCopy() { return s_copy[0].valid || s_copy[1].valid || s_copy[2].valid; }
static const wchar_t* DateText(int i) {
    wchar_t d[32] = L"", t[32] = L"";
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &s_copy[i].when, nullptr, d, 32, nullptr);
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &s_copy[i].when, nullptr, t, 32);
    // the menu's font has plain spaces only (some regions' times have a narrow one)
    for (wchar_t* p = t; *p; ++p) if (*p == 0x202f || *p == 0xa0) *p = L' ';
    _snwprintf(s_dateText[i], 64, L"%ls  %ls", d, t);
    s_dateText[i][63] = 0;
    CharUpperW(s_dateText[i]);
    return s_dateText[i];
}
static void BuildPage(int page) {
    if (page == kMain) {
        s_rows[0] = {0xcc5ba0f6, nullptr, A_CONTINUE, s_hasSave, s_hasSave};
        s_rows[1] = {0, Str("ASMR_LOAD_GAME"), A_LOADPAGE, true, s_hasSave && AnyCopy()};
        s_rows[2] = {0x8f244eec, nullptr, A_NEW, true, true};
        s_rows[3] = {0x3afd2aec, nullptr, A_SETTINGS, true, true};
        s_rows[4] = {0x99723bf2, nullptr, A_CREDITS, true, true};
        s_rows[5] = {0xcabb47e4, nullptr, A_QUIT, true, true};
        return;
    }
    auto copyRow = [](int i, int k) { s_rows[i] = {0, s_copy[k].valid ? DateText(k) : Str("ASMR_EMPTY"), A_PICK0 + k, true, s_copy[k].valid}; };
    s_rows[0] = {0, Str("ASMR_CURRENT_AUTOSAVE"), A_NONE, true, false};
    copyRow(1, 0);
    s_rows[2] = {0, Str("ASMR_PREVIOUS_AUTOSAVES"), A_NONE, true, false};
    copyRow(3, 1); copyRow(4, 2);
    s_rows[5] = {0, Str("ASMR_BACK"), A_BACK, true, true};
}
static void Lit(uint8_t* m, int row, bool on) {
    if (row < 0 || row > 5) return;
    Play(s_ent[row], M<int>(m, 0x8c), M<int>(m, on ? 0x90 : 0x94));
    Play(s_ent[row], M<int>(m, 0x98), M<int>(m, on ? 0x9c : 0xa0));
}
static int FirstPick(int from) { for (int k = 0; k < 6; ++k) if (s_rows[(from + k) % 6].pick) return (from + k) % 6; return 0; }
static void ApplyPage(uint8_t* m, int page, int want) {
    s_page = page;
    BuildPage(page);
    for (int i = 0; i < 6; ++i) {
        const RowDef& r = s_rows[i];
        if (r.game) SetText(s_ent[i], M<int>(m, 0x8c), GameString(r.game)); else Words(s_ent[i], M<int>(m, 0x8c), r.text);
        Layer(s_ent[i], r.shown);
        Alpha(s_ent[i], r.pick ? 1.f : kDim);
        Lit(m, i, false);
    }
    s_sel = s_rows[want].pick ? want : FirstPick(want);
    Lit(m, s_sel, true);
}
static void MenuSound(uint8_t* m, uint32_t off) { uint8_t* set = M<uint8_t*>(m, 0x34); if (set) Sound(*(uint32_t*)(set + off)); }

static void AskCopy(uint8_t* m, int k) {
    (void)m;
    // as the game asks (0x10223b70): owner, a number of the asker's, title, text, YES, NO, the button chosen first (1 NO)
    int box[13] = {((int(__cdecl*)(int, int))Fn(kUi, 0x4))(kSelf, 0), (int)kBoxId, GameString(0x63785fa6), GameString(0x952a9386), GameString(0xd58829f1),
                   GameString(0x25408df), 1, 0, -1, 0xff, 0, -1, -1};
    s_confirm = k + 1;
    ((void(__fastcall*)(int*))GL(0x104a7240))(box);
}
// the box's words (0x104a7910 sets them from the asker's): the mod's, for the mod's question
static void (__fastcall* o_BoxWords)(uint8_t* b, void*, int arg);
static void __fastcall Hk_BoxWords(uint8_t* b, void* edx, int arg) {
    o_BoxWords(b, edx, arg);
    if (UpdateBoxWords(b)) return;
    uint32_t i = M<uint32_t>(b, 0x19c), n = M<uint32_t>(b, 0x20);
    uint8_t* list = M<uint8_t*>(b, 0x24);
    if (!s_confirm || !list || i >= n || *(uint32_t*)(list + i * 0x34 + 4) != kBoxId) return;
    int e = M<int>(b, 0x140);
    SetWide(e, M<int>(b, 0x14c), Str("ASMR_LOAD_GAME"));
    SetWide(e, M<int>(b, 0x150), Str(s_confirm == 1 ? "ASMR_LOAD_CURRENT_Q" : "ASMR_LOAD_PREVIOUS_Q"));
}

static void Call(uint32_t fn, uint8_t* m) { ((Plain_t)GL(fn))(m); }
static void Accept(uint8_t* m) {
    const int act = s_rows[s_sel].act;
    MenuSound(m, 0x10);
    // the game's own chosen row, for its own actions
    static const int kGameRow[] = {0, 0, 0, 1, 2, 3, 4};
    if (act >= A_CONTINUE && act <= A_QUIT) M<int>(m, 0xa4) = kGameRow[act];
    M<float>(m, 0xa8) = kCool;
    switch (act) {
    case A_CONTINUE: s_contTick = GetTickCount() | 1; Call(kActContinue, m); break;
    case A_LOADPAGE: ApplyPage(m, kLoad, 1); break;
    case A_NEW: Call(kActNew, m); break;
    case A_SETTINGS: Call(kActSettings, m); break;
    case A_CREDITS: Call(kActCredits, m); break;
    case A_QUIT: Call(kActQuit, m); break;
    case A_BACK: ApplyPage(m, kMain, 1); break;
    case A_PICK0: case A_PICK1: case A_PICK2: AskCopy(m, act - A_PICK0); break;
    }
}
static void Step(uint8_t* m, int dir) {
    int n = s_sel;
    for (int k = 0; k < 6; ++k) { n = (n + dir + 6) % 6; if (s_rows[n].pick) break; }
    Lit(m, s_sel, false);
    s_sel = n;
    Lit(m, s_sel, true);
    MenuSound(m, 0x18);
    M<float>(m, 0xa8) = kCool;
}

typedef void (__fastcall* Update_t)(uint8_t* m, void*, float dt);
typedef int  (__fastcall* Event_t)(uint8_t* m, void*, uint32_t ev, void* data);
typedef void (__fastcall* Mouse_t)(uint8_t* m, void*, int* d);
static Update_t o_List;
static Event_t o_Event;
static Mouse_t o_Mouse;
static Plain_t o_Setup, o_Open;

static void __fastcall Hk_Setup(uint8_t* m) {
    o_Setup(m);
    s_menu = nullptr; s_page = kMain; s_confirm = 0; s_open = -1.f;
    for (int i = 0; i < 5; ++i) s_ent[i] = M<int>(m, 0x3c + 8 * i);
    int bone = Bone(s_ent[4], 0xecd70fdb);
    s_ent[5] = bone != -1 && bone != 0xff ? Clone(s_ent[4]) : -1;
    if (s_ent[5] == -1) { Log("Main menu: no sixth row; the menu stays the game's"); return; }
    Attach(s_ent[4], s_ent[5], bone);
    static const float zero[4] = {};
    SetPos(s_ent[5], zero);
    Register(s_ent[5]);
    s_menu = m;
    Log("Main menu: a sixth row %08x below %08x", s_ent[5], s_ent[4]);
}
// 0x1054ce20: the menu comes up (also back from another screen): its words, and what it needs of the progress
static void __fastcall Hk_Open(uint8_t* m) {
    if (m == s_menu) for (int i = 0; i < 6; ++i) Lit(m, i, false);
    o_Open(m);
    if (m != s_menu) return;
    s_hasSave = M<uint8_t>(m, 0x164) != 0;
    Show(s_ent[5], true);
    ApplyPage(m, kMain, s_hasSave ? 0 : 2);
    s_open = 0.f;
}
static bool BoxUp() { return ((int(__fastcall*)(int))GL(0x104d8120))(0xb) != 0; }
static void __fastcall Hk_List(uint8_t* m, void* edx, float dt) {
    if (m != s_menu) { o_List(m, edx, dt); return; }
    // the game's own function without its input part: the cool-down and the menu's pointer
    uint8_t active = M<uint8_t>(m, 0x166);
    M<uint8_t>(m, 0x166) = 0;
    o_List(m, edx, dt);
    M<uint8_t>(m, 0x166) = active;
    // the question about a new version (updatebox.cpp), when the main menu is up and nothing else is. Its rows have to have come up
    // fully: a box stops their animations half-way, and they stayed lit behind the question. A slow frame counts as a short one.
    if (s_open >= 0.f && active) s_open += std::min(dt, 0.034f);
    if (UpdateBoxFrame(active && s_open > 2.5f && s_page == kMain && M<float>(m, 0xa8) <= 0.f && !s_confirm && !g_menuOpen, BoxUp())) return;
    if (!active || M<float>(m, 0xa8) > 0.f || BoxUp() || s_confirm) return;
    if (Pressed(kAccept, 4)) { Accept(m); return; }
    if (s_page == kLoad && Pressed(kBack, 4)) { MenuSound(m, 0x10); ApplyPage(m, kMain, 1); M<float>(m, 0xa8) = kCool; return; }
    float y = Axis(kAxisV);
    if (fabsf(y) > kStick) Step(m, y > 0 ? 1 : -1);
}
// the mouse on a row (0x1054ec20): chosen when the mouse moves onto it, accepted with a click
static void __fastcall Hk_Mouse(uint8_t* m, void* edx, int* d) {
    if (m != s_menu) { o_Mouse(m, edx, d); return; }
    const uint8_t* p = m[0xe] == 1 ? m + 0x10 : *(uint8_t**)(m + 0x10) + m[0xf] * 12;
    if (p[1] != 2) { o_Mouse(m, edx, d); return; }               // the choice of difficulty
    const float* mv = (const float*)d;
    if (M<float>(m, 0xa8) > 0.f || !M<uint8_t>(m, 0x166) || s_confirm || UpdateBoxBusy() || BoxUp() || !(mv[3] > 1e-6f || mv[4] > 1e-6f)) return;
    for (int i = 0; i < 6; ++i) {
        if (d[1] != s_ent[i] || d[1] == -1 || !s_rows[i].pick || !s_rows[i].shown) continue;
        if (i != s_sel) { Lit(m, s_sel, false); s_sel = i; Lit(m, i, true); MenuSound(m, 0x18); }
        if (Pressed(kClick, -1)) Accept(m);
        return;
    }
}
static int __fastcall Hk_Event(uint8_t* m, void* edx, uint32_t ev, void* data) {
    if (m == s_menu && ev == 0x5a923663 && data && UpdateBoxAnswer(((int*)data)[0], ((int*)data)[1])) { M<float>(m, 0xa8) = kCool; return 1; }
    if (m == s_menu && ev == 0x5a923663 && s_confirm && data) {      // the box's answer: {0 YES, the asker's number}
        int k = s_confirm - 1;
        s_confirm = 0;
        M<float>(m, 0xa8) = kCool;
        if (((int*)data)[0] != 0) return 1;
        LogTime(k == 0 ? "loading the current copy" : k == 1 ? "loading the previous copy" : "loading the second previous copy", s_copy[k].when);
        if (!PutCopy(k)) { MenuNote("The autosave copy couldn't be loaded (see ASM2Reborn.log)"); return 1; }
        s_curThisSession = false;                                    // the next save is a new one, whenever it comes
        Hk_Open(m);                                                  // the menu reads the progress again
        if (!s_hasSave) { Log("Saves: the copy holds no game to continue"); return 1; }
        M<int>(m, 0xa4) = 0;
        if (k == 0) s_contTick = GetTickCount() | 1;                 // (an older copy becomes a new current one, below the others)
        Call(kActContinue, m);
        return 1;
    }
    return o_Event(m, edx, ev, data);
}


void SavesInstall(HMODULE gameLogic) {
    if (!gl || !gameLogic) return;
    static bool once = false; if (once) return; once = true;
    auto at = [](uint32_t vt, uint32_t slot, uint32_t fn) { return *(uint32_t*)(GL(vt) + slot * 4) == (uint32_t)(uintptr_t)GL(fn); };
    // where the game calls the progress reader and writer (their displacements), and the file's name
    auto calls = [](uint32_t site, uint32_t fn) { return *GL(site) == 0xE8 && *(int32_t*)GL(site + 1) == (int32_t)(fn - (site + 5)); };
    bool known = calls(0x104ff31b, 0x104fcee0) && calls(0x10500a0b, 0x104fce40) && !memcmp(GL(0x10597a04), "Sav_Slot", 9);
    if (!known) { Log("Saves: this GameLogic.dll is not the known version: no autosave copies"); return; }
    InitializeCriticalSection(&s_ioCs);
    s_ioEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    ReadCopies();
    HANDLE t = CreateThread(nullptr, 0, IoThread, nullptr, 0, nullptr);
    if (t) CloseHandle(t);
    if (!CodeHook(GL(0x105009d0), (void*)&Hk_Write, (void**)&o_Write, "save writing") ||
        !CodeHook(GL(0x104ff250), (void*)&Hk_Read, (void**)&o_Read, "save reading")) { Log("Saves: hooking failed"); return; }
    for (int i = 0; i < 3; ++i) if (s_copy[i].valid) LogTime(i == 0 ? "current copy" : i == 1 ? "previous copy" : "second previous copy", s_copy[i].when);
    bool menu = at(0x105994dc, 2, 0x1054c790) && at(0x105994dc, 7, 0x1054ee80) && calls(0x104ff31b, 0x104fcee0);
    menu = menu && CodeHook(GL(0x1054c790), (void*)&Hk_Setup, (void**)&o_Setup, "main menu set-up") &&
           CodeHook(GL(0x1054ce20), (void*)&Hk_Open, (void**)&o_Open, "main menu opening") &&
           CodeHook(GL(0x1054d380), (void*)&Hk_List, (void**)&o_List, "main menu list") &&
           CodeHook(GL(0x1054ec20), (void*)&Hk_Mouse, (void**)&o_Mouse, "main menu mouse") &&
           CodeHook(GL(0x1054ee80), (void*)&Hk_Event, (void**)&o_Event, "main menu events") &&
           CodeHook(GL(0x104a7910), (void*)&Hk_BoxWords, (void**)&o_BoxWords, "question box");
    Log(menu ? "Saves ready: autosave copies, LOAD GAME in the main menu" : "Saves ready: autosave copies (the main menu isn't the known one: no LOAD GAME)");
}
