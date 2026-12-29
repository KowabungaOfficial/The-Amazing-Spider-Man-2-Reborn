// Debug only ([Debug] dbgRemote=1): commands from a file, for testing without the keyboard. ASM2Reborn\cmd.txt is read a
// few times a second and deleted; the answers go to ASM2Reborn\out.txt. One command a line:
//   quit                      end the game
//   shot <name>               the picture on screen to ASM2Reborn\cap_<name>.bmp (half size at 4K)
//   peek <addr> <count>       that many 32-bit values (hex, float); an address may be [addr]+off+..., gl+off is GameLogic
//   poke <addr> <hex>         one 32-bit value
//   find <hex bytes>          where those bytes are in private memory (first 40)
//   set <key> <value>         a setting (as in the ini)
//   stack                     every thread's instruction and the code addresses on its stack
//   walk <x> <z> <ms> <m>     walk there (at most that long, until that near); run holds the right trigger as well; where says where
//   draws                     one frame's blended draws to the log (with dbgFxKeys=1), skip <n> leaves out group n of them (-1: none)
//   tp <x> <y> <z>            the player put there (~n: that far from where he is)
//   pad <what> <ms>           the first controller, held that long: names joined with +: a b x y lb rb lt rt start back up down
//                             left right l3 r3, sticks as lx=-1..1 ly= rx= ry= (ly=1 is forward); "pad off" gives the real one back
#include "engine_ui.h"
#include <stdio.h>
#include <tlhelp32.h>
#include <sstream>
#include <algorithm>
#include <math.h>

volatile LONG g_shotWanted = 0;
char g_shotName[64];
static int g_crop[4];
static volatile LONG g_remoteFrames = 0;
bool SettingsSet(const char* key, const char* val);

static bool ReadMem(uint32_t a, void* o, size_t n) { SIZE_T g = 0; return ReadProcessMemory(GetCurrentProcess(), (void*)(uintptr_t)a, o, n, &g) && g == n; }

static void Describe(DWORD a, std::string& out) {
    HMODULE m = nullptr; wchar_t path[MAX_PATH]; char b[128];
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery((void*)(uintptr_t)a, &mbi, sizeof(mbi)) || !(mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE))) return;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)(uintptr_t)a, &m) || !m || !GetModuleFileNameW(m, path, MAX_PATH)) {
        snprintf(b, sizeof(b), " %08lX", a); out += b; return; }
    const wchar_t* nm = wcsrchr(path, L'\\'); nm = nm ? nm + 1 : path;
    if (m == GetModuleHandleW(nullptr)) snprintf(b, sizeof(b), " %08lX", a); else snprintf(b, sizeof(b), " %ls+%lX", nm, a - (DWORD)(uintptr_t)m);
    out += b;
}
void ModuleNews(const char* when) {
    static std::vector<std::wstring> known;
    HANDLE h = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, GetCurrentProcessId());
    if (h == INVALID_HANDLE_VALUE) return;
    MODULEENTRY32W me = {}; me.dwSize = sizeof(me); std::string news;
    for (BOOL ok = Module32FirstW(h, &me); ok; ok = Module32NextW(h, &me)) {
        if (std::find(known.begin(), known.end(), me.szModule) != known.end()) continue;
        known.push_back(me.szModule); char b[80]; snprintf(b, sizeof(b), " %ls", me.szModule); news += b;
    }
    CloseHandle(h);
    if (when) Log("DLLs new %s:%s", when, news.empty() ? " none" : news.c_str());
}
void DumpStacks(FILE* f, DWORD only, int maxWords) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 te = {sizeof(te)};
    DWORD pid = GetCurrentProcessId(), self = GetCurrentThreadId();
    for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te)) {
        if (te.th32OwnerProcessID != pid || te.th32ThreadID == self || (only && te.th32ThreadID != only)) continue;
        HANDLE t = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, te.th32ThreadID);
        if (!t) continue;
        CONTEXT c = {}; c.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
        static DWORD stack[1024]; SIZE_T got = 0;
        if (SuspendThread(t) != (DWORD)-1) {
            if (GetThreadContext(t, &c)) for (SIZE_T want = sizeof(stack); want >= 256 && !got; want /= 2)
                if (!ReadProcessMemory(GetCurrentProcess(), (void*)(uintptr_t)c.Esp, stack, want, &got)) got = 0;
            ResumeThread(t);
        }
        CloseHandle(t);
        std::string s; Describe(c.Eip, s); s += " <-";
        for (SIZE_T i = 0; i < got / 4 && (int)i < maxWords; ++i) Describe(stack[i], s);
        if (f) fprintf(f, "thread %lu:%s\n", te.th32ThreadID, s.c_str()); else Log("thread %lu:%s", te.th32ThreadID, s.substr(0, 3000).c_str());
    }
    CloseHandle(snap);
}

// [gl+4e2420]+10+4  ->  address
static uint32_t Eval(const char*& p) {
    uint32_t v = 0; bool first = true; int sign = 1;
    while (*p && *p != ' ' && *p != ']') {
        uint32_t t = 0;
        if (*p == '+') { sign = 1; ++p; continue; }
        if (*p == '-') { sign = -1; ++p; continue; }
        if (*p == '[') { ++p; uint32_t a = Eval(p); if (*p == ']') ++p; if (!ReadMem(a, &t, 4)) t = 0; }
        else if (p[0] == 'g' && p[1] == 'l') { t = (uint32_t)(uintptr_t)GetModuleHandleW(L"GameLogic.dll"); p += 2; }
        else { char* e; t = strtoul(p, &e, 16); if (e == p) break; p = e; }
        v += sign * t; first = false; sign = 1;
    }
    (void)first;
    return v;
}
static void Find(FILE* f, const std::string& hex) {
    std::vector<uint8_t> pat; std::istringstream is(hex); std::string t;
    while (is >> t) pat.push_back((uint8_t)strtoul(t.c_str(), nullptr, 16));
    if (pat.size() < 3) { fprintf(f, "too short\n"); return; }
    std::vector<uint8_t> buf(1 << 20); int n = 0;
    MEMORY_BASIC_INFORMATION mbi;
    for (uintptr_t a = 0x10000; a < 0xFFFE0000u && n < 40 && VirtualQuery((void*)a, &mbi, sizeof(mbi));) {
        uintptr_t b = (uintptr_t)mbi.BaseAddress; size_t sz = mbi.RegionSize;
        if (mbi.State == MEM_COMMIT && !(mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) && (mbi.Protect & 0xEE))
            for (size_t o = 0; o < sz && n < 40; o += buf.size() - 64) {
                SIZE_T g = 0; size_t w = std::min(buf.size(), sz - o);
                if (!ReadProcessMemory(GetCurrentProcess(), (void*)(b + o), buf.data(), w, &g)) continue;
                for (size_t i = 0; i + pat.size() <= g && n < 40; ++i)
                    if (buf[i] == pat[0] && !memcmp(&buf[i], pat.data(), pat.size()) && &buf[0] != (uint8_t*)(b + o)) { fprintf(f, "  %08X\n", (unsigned)(b + o + i)); ++n; }
            }
        if (b + sz <= a) break;
        a = b + sz;
    }
    fprintf(f, "%d found\n", n);
}
// the commanded controller
static XINPUT_GAMEPAD s_pad; static DWORD s_padUntil = 0; static bool s_padOn = false;
static void PadCommand(const std::string& k, int ms, bool waits = true) {
    if (k == "off") { s_padOn = false; return; }
    XINPUT_GAMEPAD g = {};
    std::istringstream is(k); std::string t;
    static const struct { const char* n; WORD b; } kB[] = {{"a", 0x1000}, {"b", 0x2000}, {"x", 0x4000}, {"y", 0x8000}, {"lb", 0x100}, {"rb", 0x200}, {"start", 0x10}, {"back", 0x20},
        {"up", 1}, {"down", 2}, {"left", 4}, {"right", 8}, {"l3", 0x40}, {"r3", 0x80}};
    while (std::getline(is, t, '+')) {
        for (auto& b : kB) if (t == b.n) g.wButtons |= b.b;
        if (t == "lt") g.bLeftTrigger = 255;
        if (t == "rt") g.bRightTrigger = 255;
        if (t.size() > 3 && t[2] == '=') {
            SHORT v = (SHORT)(std::max(-1.0, std::min(1.0, atof(t.c_str() + 3))) * 32767);
            if (t[0] == 'l' && t[1] == 'x') g.sThumbLX = v; else if (t[0] == 'l') g.sThumbLY = v; else if (t[1] == 'x') g.sThumbRX = v; else g.sThumbRY = v;
        }
    }
    s_pad = g; s_padUntil = GetTickCount() + ms; s_padOn = true;
    if (waits) Sleep(ms);
}
bool RemotePad(XINPUT_GAMEPAD& g) {
    if (!s_padOn) return false;
    if ((int)(s_padUntil - GetTickCount()) > 0) g = s_pad; else memset(&g, 0, sizeof(g));
    return true;
}
// walk to a place: the player's position, the camera's forward and right directions are plain values in GameLogic.dll
static bool WhereAmI(float* pos, float* fwd, float* right) {
    HMODULE m = GetModuleHandleW(L"GameLogic.dll"); if (!m) return false;
    uint32_t b = (uint32_t)(uintptr_t)m;
    return ReadMem(b + 0x6f3e00, pos, 12) && ReadMem(b + 0x6f4010, fwd, 12) && ReadMem(b + 0x6f4028, right, 12);
}
static float s_tp[3]; static volatile LONG s_tpWanted = 0;
static volatile LONG s_shakeWanted = 0; static float s_shakeS = 1.f;
void ShakeTest(int kind, float seconds);
void RemoteLogicTick() {
    if (s_shakeWanted) { ShakeTest(s_shakeWanted, s_shakeS); InterlockedExchange(&s_shakeWanted, 0); }
    if (!s_tpWanted) return;
    int player = *(int*)eui::GL(0x106f3d3c);
    if (player != -1) eui::SetPos(player, s_tp);
    InterlockedExchange(&s_tpWanted, 0);
}
static void WalkTo(FILE* f, float x, float z, int ms, float stop, WORD buttons, bool sprint) {
    DWORD t0 = GetTickCount(), tMark = t0, side = 0; float p[3], fw[3], rt[3], mx = 1e9f, mz = 1e9f; int dir = 1, stuck = 0;
    while ((int)(GetTickCount() - t0) < ms) {
        if (!WhereAmI(p, fw, rt)) break;
        float dx = x - p[0], dz = z - p[2], d = sqrtf(dx * dx + dz * dz);
        if (d < stop) break;
        DWORD now = GetTickCount();
        if (now - tMark > 900) {
            float m = sqrtf((p[0] - mx) * (p[0] - mx) + (p[2] - mz) * (p[2] - mz));
            if (m < 0.35f && now > side) { side = now + 900 + 500 * (stuck % 4); dir = (stuck / 2) & 1 ? -dir : dir; ++stuck; }
            mx = p[0]; mz = p[2]; tMark = now;
        }
        dx /= d; dz /= d;
        if (now < side) { float a = dir * 1.75f, c = cosf(a), s = sinf(a), nx = dx * c - dz * s; dz = dx * s + dz * c; dx = nx; }
        float fl = sqrtf(fw[0] * fw[0] + fw[2] * fw[2]), rl = sqrtf(rt[0] * rt[0] + rt[2] * rt[2]);
        float ly = (dx * fw[0] + dz * fw[2]) / (fl > 0 ? fl : 1), lx = (dx * rt[0] + dz * rt[2]) / (rl > 0 ? rl : 1);
        XINPUT_GAMEPAD g = {};
        g.sThumbLX = (SHORT)(lx * 32000); g.sThumbLY = (SHORT)(ly * 32000); g.wButtons = buttons;
        if (sprint) g.bRightTrigger = 255;
        s_pad = g; s_padUntil = now + 200; s_padOn = true;
        Sleep(25);
    }
    s_padUntil = 0;
    if (WhereAmI(p, fw, rt)) fprintf(f, "at %.1f %.1f %.1f, %.1f from there, stuck %d times\n", p[0], p[1], p[2], sqrtf((x - p[0]) * (x - p[0]) + (z - p[2]) * (z - p[2])), stuck);
}
// turn the camera to a direction with the right stick: its x and z, and how steep (sine)
static void LookTo(FILE* f, float x, float z, float up, int ms) {
    DWORD t0 = GetTickCount(); float p[3], fw[3], rt[3]; float l = sqrtf(x * x + z * z); x /= l; z /= l;
    while ((int)(GetTickCount() - t0) < ms && WhereAmI(p, fw, rt)) {
        float c = fw[0] * x + fw[2] * z, r = rt[0] * x + rt[2] * z, a = atan2f(r, c), b = up - fw[1];
        XINPUT_GAMEPAD g = {};
        if (fabsf(a) > 0.03f) g.sThumbRX = (SHORT)(std::max(-1.f, std::min(1.f, a * 1.2f + (a > 0 ? 0.3f : -0.3f))) * 32000);
        if (fabsf(b) > 0.03f) g.sThumbRY = (SHORT)(std::max(-1.f, std::min(1.f, b * 1.2f + (b > 0 ? 0.3f : -0.3f))) * 32000);
        if (!g.sThumbRX && !g.sThumbRY) break;
        s_pad = g; s_padUntil = GetTickCount() + 200; s_padOn = true;
        Sleep(20);
    }
    s_padUntil = 0;
    if (WhereAmI(p, fw, rt)) fprintf(f, "looks %.3f %.3f %.3f\n", fw[0], fw[1], fw[2]);
}
static void Run(FILE* f, const std::string& line) {
    std::istringstream is(line); std::string c; is >> c;
    if (c.empty()) return;
    fprintf(f, "> %s\n", line.c_str());
    if (c == "tidy") {          // the end of testing: the test files go, then the game
        fclose(f);
        static const wchar_t* kGone[] = {L"cap_*.bmp", L"cap_*.raw", L"rec_*.*", L"speed.bin", L"out.txt", L"cmd*.txt", L"q_*.txt", L"phys.txt", L"watch.txt", L"old.dll", L"new.dll", L"shaders.txt", L"shaders\\*.bin", L"*.hlsl"};
        for (const wchar_t* pat : kGone) {
            std::wstring at = g_modDir + pat, dir = at.substr(0, at.find_last_of(L'\\') + 1); WIN32_FIND_DATAW fd;
            HANDLE h = FindFirstFileW(at.c_str(), &fd);
            if (h == INVALID_HANDLE_VALUE) continue;
            do DeleteFileW((dir + fd.cFileName).c_str()); while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        RemoveDirectoryW((g_modDir + L"shaders").c_str());
        Log("Debug remote: test files removed, quit"); TerminateProcess(GetCurrentProcess(), 0);
    }
    else if (c == "quit") { fclose(f); Log("Debug remote: quit"); TerminateProcess(GetCurrentProcess(), 0); }
    else if (c == "update") {   // a new build from ASM2Reborn\\new.dll, then the game starts again
        std::wstring nw = g_modDir + L"new.dll", cur = g_gameDir + L"d3d9.dll", old = g_modDir + L"old.dll";
        DeleteFileW(old.c_str());
        bool ok = GetFileAttributesW(nw.c_str()) != INVALID_FILE_ATTRIBUTES && MoveFileW(cur.c_str(), old.c_str());
        if (ok && !MoveFileW(nw.c_str(), cur.c_str())) { MoveFileW(old.c_str(), cur.c_str()); ok = false; }
        fprintf(f, ok ? "updated\n" : "update failed %lu\n", GetLastError());
        if (ok) { fflush(f); RestartGame(); }
    }
    else if (c == "restart") RestartGame();
    else if (c == "clearcache") {   // the compiled shaders go, and are made again after a restart (for the release's cache folder)
        WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW((g_modDir + L"cache\\*.cso").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) { do DeleteFileW((g_modDir + L"cache\\" + fd.cFileName).c_str()); while (FindNextFileW(h, &fd)); FindClose(h); }
        RestartGame();
    }
    else if (c == "looks") { int v = 1; is >> v; SettingsLook(v); PatchesUpdate(); fprintf(f, "look now %d\n", SettingsLookNow()); }   // the menu's "original look" (0) and "improved look" (1)
    else if (c == "chain") {   // chain <file>: that command file next, after a restart
        std::string n; is >> n; wchar_t w[64]; MultiByteToWideChar(CP_ACP, 0, n.c_str(), -1, w, 64);
        if (MoveFileExW((g_modDir + w).c_str(), (g_modDir + L"cmd.txt").c_str(), MOVEFILE_REPLACE_EXISTING)) RestartGame(); else fprintf(f, "no such file\n");
    }
    else if (c == "fresh") { SetEnvironmentVariableW(L"ASMR_FRESH", L"1"); RestartGame(); }   // starts again as on a player's first run: no settings file
    else if (c == "shot") { std::string n; is >> n; snprintf(g_shotName, sizeof(g_shotName), "%s", n.c_str()); InterlockedExchange(&g_shotWanted, 1); for (int i = 0; i < 100 && g_shotWanted; ++i) Sleep(50); fprintf(f, g_shotWanted ? "no frame\n" : "saved\n"); }
    else if (c == "crop") {   // crop <name> <x> <y> <w> <h>: that part of the picture at full size
        std::string n; is >> n >> g_crop[0] >> g_crop[1] >> g_crop[2] >> g_crop[3]; snprintf(g_shotName, sizeof(g_shotName), "%s", n.c_str());
        InterlockedExchange(&g_shotWanted, 2); for (int i = 0; i < 100 && g_shotWanted; ++i) Sleep(50); fprintf(f, g_shotWanted ? "no frame\n" : "saved\n");
    }
    else if (c == "freeze") { int on = 1; is >> on; g_dbgFreeze = on != 0; }   // the game's clock stands still, to compare pictures
    else if (c == "gprof") { void GpuProfNow(); GpuProfNow(); Sleep(400); }
    else if (c == "psrep") {  // psrep <hash> <file in ASM2Reborn>: that shader in place of the game's ("off": the game's again)
        void ShadowTestShader(uint32_t, const std::string&); std::string h, n; is >> h >> n; ShadowTestShader(strtoul(h.c_str(), nullptr, 16), n); Sleep(300);
    }
    else if (c == "shd") { extern volatile float g_shDbg[16]; int i = 0; float v = 0; is >> i >> v; if (i >= 0 && i < 16) g_shDbg[i] = v; }
    else if (c == "stack") DumpStacks(f, 0, 400);
    else if (c == "io") {   // each second: disk reads, processor time and frames, for what a loading time goes into
        int sec = 10; is >> sec; IO_COUNTERS a = {}, b = {}; FILETIME x, y, k, u; ULONGLONG lt = 0;
        GetProcessIoCounters(GetCurrentProcess(), &a);
        for (int i = 0; i <= sec; ++i) {
            GetProcessIoCounters(GetCurrentProcess(), &b); GetProcessTimes(GetCurrentProcess(), &x, &y, &k, &u);
            ULONGLONG t = (((ULONGLONG)k.dwHighDateTime << 32 | k.dwLowDateTime) + ((ULONGLONG)u.dwHighDateTime << 32 | u.dwLowDateTime)) / 10000;
            LONG fr = InterlockedExchange(&g_remoteFrames, 0); SYSTEMTIME st; GetLocalTime(&st);
            if (i) fprintf(f, "%02d:%02d:%02d reads %llu %llu KB, other %llu, cpu %llu ms, frames %ld\n", st.wHour, st.wMinute, st.wSecond, b.ReadOperationCount - a.ReadOperationCount, (b.ReadTransferCount - a.ReadTransferCount) / 1024, b.OtherOperationCount - a.OtherOperationCount, t - lt, fr);
            a = b; lt = t; Sleep(1000);
        }
    }
    else if (c == "min") {   // minimised, frames counted, then back
        int sec = 5; is >> sec; ShowWindowAsync(g_hwnd, SW_MINIMIZE); Sleep(2000);
        for (int i = 0; i < sec; ++i) { InterlockedExchange(&g_remoteFrames, 0); Sleep(1000); fprintf(f, "minimised %d, frames %ld\n", (int)IsIconic(g_hwnd), g_remoteFrames); }
        ShowWindowAsync(g_hwnd, SW_RESTORE); SetForegroundWindow(g_hwnd);
    }
    else if (c == "rec") {   // rec <name> [fps] [width] ... recstop
        bool RecStart(const char*, int, int); std::string n = "a"; int fps = 30, w = 640; is >> n >> fps >> w; fprintf(f, RecStart(n.c_str(), fps, w) ? "recording\n" : "already recording\n");
    }
    else if (c == "probe") { void ProbeStart(bool); int on = 1; is >> on; ProbeStart(on != 0); }
    else if (c == "recstop") { int RecStop(); fprintf(f, "dropped %d\n", RecStop()); }
    else if (c == "wait") { int ms = 0; is >> ms; Sleep(ms); }
    else if (c == "set") { std::string k, v; is >> k >> v; fprintf(f, SettingsSet(k.c_str(), v.c_str()) ? "ok\n" : "unknown key\n"); PatchesUpdate(); }
    else if (c == "taaref") { int n = 0; is >> n; g_taaRef = 0; Sleep(60); g_taaRef = n; if (n) { extern int TaaRefReset(); TaaRefReset(); } }
    else if (c == "shake") { int k = 5; s_shakeS = 1.f; is >> k >> s_shakeS; InterlockedExchange(&s_shakeWanted, k); for (int i = 0; i < 40 && s_shakeWanted; ++i) Sleep(25); fprintf(f, s_shakeWanted ? "not sent\n" : "sent\n"); }
    else if (c == "camvar") {     // how far the world's camera strays from where it is now, within so many ms
        bool AaLastCamera(double*); int ms = 500; is >> ms; double a[16], b[16], v = 0; const bool ok = AaLastCamera(a);
        for (DWORD t0 = GetTickCount(); GetTickCount() - t0 < (DWORD)ms;) { if (AaLastCamera(b)) for (int i = 0; i < 16; ++i) v = std::max(v, fabs(b[i] - a[i])); Sleep(4); }
        fprintf(f, ok ? "camera moved by up to %.5f\n" : "no camera\n", v);
    }
    else if (c == "world") { void WorldLogNow(); WorldLogNow(); Sleep(300); }
    else if (c == "taainfo") { extern int g_taaStat[8], g_motionStat[4]; memset(g_taaStat, 0, sizeof g_taaStat); memset(g_motionStat, 0, 16); Sleep(500); fprintf(f, "frames %d history %d mask %d before %d nocam %d noinv %d nomotion %d; objects seen %d drawn %d new %d still %d\n", g_taaStat[0], g_taaStat[1], g_taaStat[2], g_taaStat[3], g_taaStat[4], g_taaStat[5], g_taaStat[6], g_motionStat[0], g_motionStat[1], g_motionStat[2], g_motionStat[3]); }
    else if (c == "taadbg") { is >> g_tsDbg; }
    else if (c == "sdlpad") { is >> g_sdlTest; Sleep(300); fprintf(f, "%s", InputDescribePads().c_str()); }
    else if (c == "pad") { std::string k; int ms = 100; is >> k >> ms; PadCommand(k, ms); }
    else if (c == "hold") { std::string k; int ms = 100; is >> k >> ms; PadCommand(k, ms, false); }
    else if (c == "walk" || c == "run") { float x = 0, z = 0, st = 1.5f; int ms = 30000; is >> x >> z >> ms >> st; WalkTo(f, x, z, ms, st, 0, c == "run"); }
    else if (c == "sunskip") { void SunSkipSet(int); int m = 0; is >> m; SunSkipSet(m); }
    else if (c == "look") { float x = 0, z = 1, u = 0; int ms = 4000; is >> x >> z >> u >> ms; LookTo(f, x, z, u, ms); }
    else if (c == "watch") { void WatchFor(uint32_t, int); std::string a; int ms = 200; is >> a >> ms; WatchFor(strtoul(a.c_str(), nullptr, 16), ms); }
    else if (c == "watchbody" || c == "watchnode") { void WatchBody(uint32_t, bool, int); std::string a; int ms = 200; is >> a >> ms; WatchBody(strtoul(a.c_str(), nullptr, 16), c == "watchnode", ms); }
    else if (c == "body") {
        uint32_t PlayerBody(); uint32_t b = PlayerBody(); fprintf(f, "body %08x\n", b);
        if (b) for (int k = 0; k < 2; ++k) { uint32_t q = k ? *(uint32_t*)(uintptr_t)(b + 0x9c) : b; fprintf(f, k ? "node %08x\n" : "", q);
            float v[0x130]; if (q && ReadMem(q, v, k ? 0x200 : sizeof v)) for (int i = 0; i < (k ? 0x80 : 0x130); i += 4) fprintf(f, "+%03x %g %g %g %g\n", i * 4, v[i], v[i + 1], v[i + 2], v[i + 3]); }
    }
    else if (c == "phys") { void PhysProbe(int, bool); int ms = 1000; std::string w; is >> ms >> w; PhysProbe(ms, w == "cut"); }
    else if (c == "physwrite") { void PhysWrite(); PhysWrite(); }
    else if (c == "draws") { void DrawListNow(); DrawListNow(); Sleep(200); }
    else if (c == "skip") { void DrawSkipSet(int); int i = -1; is >> i; DrawSkipSet(i); }
    else if (c == "tp") {        // the player put somewhere else, from the game's own thread (RemoteLogicTick)
        std::string a; int i = 0; float p[3], fw[3], rt[3]; WhereAmI(p, fw, rt);
        while (i < 3 && is >> a) { s_tp[i] = a[0] == '~' ? p[i] + (float)atof(a.c_str() + 1) : (float)atof(a.c_str()); ++i; }
        InterlockedExchange(&s_tpWanted, 1); for (int k = 0; k < 40 && s_tpWanted; ++k) Sleep(25);
        fprintf(f, s_tpWanted ? "not done\n" : "moved\n");
    }
    else if (c == "where") {
        float p[3], fw[3], rt[3], cam[3];
        if (WhereAmI(p, fw, rt) && ReadMem((uint32_t)(uintptr_t)GetModuleHandleW(L"GameLogic.dll") + 0x6f404c, cam, 12))
            fprintf(f, "player %.2f %.2f %.2f, camera %.2f %.2f %.2f, forward %.3f %.3f %.3f, right %.3f %.3f %.3f\n", p[0], p[1], p[2], cam[0], cam[1], cam[2], fw[0], fw[1], fw[2], rt[0], rt[1], rt[2]);
    }
    else if (c == "peek") {
        std::string a; int n = 8; is >> a >> n; const char* p = a.c_str(); uint32_t at = Eval(p);
        for (int i = 0; i < n && i < 4096; ++i) {
            uint32_t v; if (!ReadMem(at + i * 4, &v, 4)) { fprintf(f, " unreadable\n"); break; }
            float fl; memcpy(&fl, &v, 4);
            if (i % 4 == 0) fprintf(f, "%s%08X +%03X:", i ? "\n" : "", at + i * 4, i * 4);
            fprintf(f, " %08X(%.5g)", v, fl);
        }
        fprintf(f, "\n");
    } else if (c == "poke") {
        std::string a, v; is >> a >> v; const char* p = a.c_str(); uint32_t at = Eval(p), x = strtoul(v.c_str(), nullptr, 16);
        fprintf(f, WriteMem((void*)(uintptr_t)at, &x, 4) ? "ok %08X\n" : "failed %08X\n", at);
    } else if (c == "find") { std::string r; std::getline(is, r); Find(f, r); }
    else fprintf(f, "?\n");
}
static DWORD WINAPI Thread(LPVOID) {
    std::wstring cmd = g_modDir + L"cmd.txt", out = g_modDir + L"out.txt";
    for (;;) {
        Sleep(150);
        FILE* c = _wfopen(cmd.c_str(), L"rb");
        if (!c) continue;
        std::string t; char b[4096]; size_t n; while ((n = fread(b, 1, sizeof(b), c)) > 0) t.append(b, n);
        fclose(c);
        if (t.empty()) continue;
        DeleteFileW(cmd.c_str());
        FILE* f = _wfopen(out.c_str(), L"wb"); if (!f) continue;
        std::istringstream is(t); std::string l;
        while (std::getline(is, l)) { while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back(); Run(f, l); fflush(f); }
        fprintf(f, "done\n"); fclose(f);
    }
}
// Start-up watch: where the thread that made Direct3D stands if no device appears for 8 s.
static DWORD s_startThread = 0;
static DWORD WINAPI StartWatch(LPVOID) { Sleep(8000); if (!g_hwnd) { Log("Start-up watch: no graphics device after 8 s"); DumpStacks(nullptr, s_startThread, 300); } return 0; }
void RemoteInstall() {
    if (!g_cfg.dbgRemote) return;
    s_startThread = GetCurrentThreadId();
    CreateThread(nullptr, 0, StartWatch, nullptr, 0, nullptr);
}
void RemoteStart() { if (g_cfg.dbgRemote || g_freshRun) CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr); }

// Present: the picture to a BMP.
void RemoteFrame(IDirect3DDevice9* dev) {
    InterlockedIncrement(&g_remoteFrames);
    { void RecFrame(IDirect3DDevice9*); RecFrame(dev); }
    if (!g_shotWanted) return;
    IDirect3DSurface9 *bb = nullptr, *rt = nullptr, *sys = nullptr;
    if (SUCCEEDED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) && bb) {
        D3DSURFACE_DESC d; bb->GetDesc(&d);
        UINT w = d.Width, h = d.Height; while (w > 1920) { w /= 2; h /= 2; }
        RECT rc = {}, *from = nullptr;
        if (g_shotWanted == 2) {
            rc.left = std::max(0, std::min(g_crop[0], (int)d.Width - 16)); rc.top = std::max(0, std::min(g_crop[1], (int)d.Height - 16));
            w = std::max(16, std::min(g_crop[2], (int)d.Width - (int)rc.left)); h = std::max(16, std::min(g_crop[3], (int)d.Height - (int)rc.top));
            rc.right = rc.left + w; rc.bottom = rc.top + h; from = &rc;
        }
        if (SUCCEEDED(dev->CreateRenderTarget(w, h, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &rt, nullptr)) &&
            SUCCEEDED(dev->StretchRect(bb, from, rt, nullptr, from ? D3DTEXF_NONE : D3DTEXF_LINEAR)) &&
            SUCCEEDED(dev->CreateOffscreenPlainSurface(w, h, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, nullptr)) && SUCCEEDED(dev->GetRenderTargetData(rt, sys))) {
            D3DLOCKED_RECT r;
            if (SUCCEEDED(sys->LockRect(&r, nullptr, D3DLOCK_READONLY))) {
                wchar_t p[MAX_PATH]; swprintf(p, MAX_PATH, L"%lscap_%hs.bmp", g_modDir.c_str(), g_shotName);
                if (FILE* f = _wfopen(p, L"wb")) {
                    UINT row = (w * 3 + 3) & ~3u; std::vector<uint8_t> line(row);
                    BITMAPFILEHEADER fh = {0x4D42, (DWORD)(54 + row * h), 0, 0, 54}; BITMAPINFOHEADER ih = {40, (LONG)w, (LONG)h, 1, 24, 0, row * h, 0, 0, 0, 0};
                    fwrite(&fh, 14, 1, f); fwrite(&ih, 40, 1, f);
                    for (UINT y = h; y-- > 0;) { const uint8_t* s = (const uint8_t*)r.pBits + y * r.Pitch; for (UINT x = 0; x < w; ++x) memcpy(&line[x * 3], s + x * 4, 3); fwrite(line.data(), 1, row, f); }
                    fclose(f);
                }
                sys->UnlockRect();
            }
        }
        if (sys) sys->Release();
        if (rt) rt->Release();
        bb->Release();
    }
    InterlockedExchange(&g_shotWanted, 0);
}
