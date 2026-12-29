// Updates (1.12): is there a newer release of this mod on GitHub?
//
// Asked once, a few seconds after the start, on a thread of its own. Without a connection nothing happens and nothing
// is said. When there is one, the main menu asks what to do, once each start (updatebox.cpp): YES gets the release's
// ZIP, checks it, puts its files in place and starts the game again; NO asks again after the next start; NEVER SHOW
// AGAIN turns the question off (Settings > VIDEO > UPDATE NOTIFICATIONS, or F1 > About, turns it on again).
// Nothing is downloaded before YES (or the button in F1 > About) was chosen, and only the list of releases is asked
// before that; nothing but the mod's version is sent.
//
// The ZIP has to have the size and the SHA-256 that GitHub gives for it, and to be a release of this mod. Put in place
// are d3d9.dll and the files of ASM2Reborn, never the settings (*.ini), the save copies or the backups. Every file is
// written next to its place first; only when all of them are there do they change places. A file in use (this DLL,
// DXVK's) can be renamed though not written over: the old ones get the ending .old and are deleted, those in use at the next start.
// If one file can't be moved, the ones before it go back.
#include "common.h"
#include <winhttp.h>
#include <wincrypt.h>
#include <algorithm>
#include <map>

#define REPO L"KowabungaOfficial/The-Amazing-Spider-Man-2-Reborn"
static const char kDownloads[] = "https://github.com/KowabungaOfficial/";     // where a release's files are

static volatile LONG s_state = UPD_IDLE, s_percent = 0, s_cancel = 0;
static UpdateError s_error = UPE_NONE;
static std::string s_why;                          // for the log
static std::string s_tag, s_zip, s_sha, s_mine = ASMR_VERSION;
static size_t s_size = 0;

UpdateStatus UpdateState() { return (UpdateStatus)s_state; }
UpdateError  UpdateFailure() { return s_error; }
int          UpdatePercent() { return (int)s_percent; }
const char*  UpdateNewVersion() { return s_tag.c_str(); }
const char*  UpdateThisVersion() { return s_mine.c_str(); }
static bool Fail(UpdateError e, const char* why) { s_error = e; s_why = why; return false; }

// ------------------------------------------------------------------ https
// Everything Windows loads for a request is loaded at the start, on the game's own first thread, before it is busy
// with files. Some copies of the game have a steam_api.dll that hooks the file functions with a lock of its own: a
// DLL being loaded on one thread (Windows' lock for that is held, and the DLL opens a file) while another thread opens a
// file (theirs is held, and it asks for a DLL) stopped the game for good. Seen when the check was turned on in
// the menu, as the settings were saved while winhttp.dll was loading. Later than the start nothing here loads a DLL.
// (The list: what came in with the first request on Windows 11, and what those use. One that a Windows doesn't have is left out.)
static const wchar_t* const kNetDlls[] = {
    L"winhttp.dll", L"webio.dll", L"ws2_32.dll", L"mswsock.dll", L"nsi.dll", L"winnsi.dll", L"iphlpapi.dll", L"dhcpcsvc6.dll", L"dhcpcsvc.dll",
    L"dnsapi.dll", L"rasadhlp.dll", L"fwpuclnt.dll", L"dsparse.dll", L"sspicli.dll", L"schannel.dll", L"ncrypt.dll", L"ntasn1.dll", L"ncryptsslp.dll",
    L"bcrypt.dll", L"bcryptprimitives.dll", L"cryptbase.dll", L"cryptsp.dll", L"rsaenh.dll", L"crypt32.dll", L"msasn1.dll", L"cryptnet.dll",
    L"dpapi.dll", L"gpapi.dll", L"profapi.dll", L"userenv.dll", L"ondemandconnroutehelper.dll"};
static bool s_ready = false;
static void LoadNetDlls() {
    if (s_ready) return;
    wchar_t sys[MAX_PATH]; if (!GetSystemDirectoryW(sys, MAX_PATH)) return;
    DWORD t = GetTickCount(); int n = 0;
    for (auto d : kNetDlls) if (LoadLibraryW((std::wstring(sys) + L"\\" + d).c_str())) ++n;
    s_ready = GetModuleHandleW(L"winhttp.dll") != nullptr;
    Log("Update check: %d of %d network libraries of Windows loaded in %lu ms", n, (int)(sizeof(kNetDlls) / sizeof(*kNetDlls)), GetTickCount() - t);
}
bool UpdateCanLook() { return s_ready; }

struct Net {
    HMODULE m = GetModuleHandleW(L"winhttp.dll");
#define WH(n) decltype(&::WinHttp##n) n = m ? (decltype(&::WinHttp##n))(void*)GetProcAddress(m, "WinHttp" #n) : nullptr
    WH(Open); WH(Connect); WH(OpenRequest); WH(SendRequest); WH(ReceiveResponse); WH(QueryHeaders); WH(ReadData); WH(CloseHandle); WH(CrackUrl);
    WH(SetTimeouts); WH(SetOption);
#undef WH
    bool ok() const {
        return m && Open && Connect && OpenRequest && SendRequest && ReceiveResponse && QueryHeaders && ReadData && CloseHandle && CrackUrl && SetTimeouts && SetOption;
    }
};
// An https address into memory, at most `most` bytes. Windows follows redirects, from https to https only.
static bool Fetch(const std::wstring& url, std::vector<uint8_t>& out, size_t most, bool progress) {
    static Net w;
    out.clear();
    if (!w.ok()) return Fail(UPE_NET, "winhttp.dll is missing");
    URL_COMPONENTS u = {}; u.dwStructSize = sizeof(u);
    wchar_t host[256] = L"", path[2048] = L"";
    u.lpszHostName = host; u.dwHostNameLength = 256; u.lpszUrlPath = path; u.dwUrlPathLength = 2048;
    if (!w.CrackUrl(url.c_str(), 0, 0, &u) || u.nScheme != INTERNET_SCHEME_HTTPS) return Fail(UPE_NET, "not an https address");
    static const wchar_t kAgent[] = L"AmazingSpiderMan2Reborn/1.0";
    HINTERNET s = w.Open(kAgent, 4 /*AUTOMATIC_PROXY*/, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) s = w.Open(kAgent, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (s) {
        w.SetTimeouts(s, 8000, 8000, 15000, 30000);
        DWORD tls = 0x2800;                        // TLS 1.2 and 1.3 (older Windows doesn't use 1.2 unless told, and may not know 1.3)
        if (!w.SetOption(s, 84 /*SECURE_PROTOCOLS*/, &tls, 4)) { tls = 0x800; w.SetOption(s, 84, &tls, 4); }
    }
    HINTERNET c = s ? w.Connect(s, host, u.nPort, 0) : nullptr;
    HINTERNET r = c ? w.OpenRequest(c, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
    bool ok = false;
    if (r && w.SendRequest(r, L"Accept: application/vnd.github+json, application/octet-stream\r\n", (DWORD)-1, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        w.ReceiveResponse(r, nullptr)) {
        DWORD code = 0, n = sizeof(code), total = 0;
        w.QueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &n, WINHTTP_NO_HEADER_INDEX);
        n = sizeof(total);
        if (!w.QueryHeaders(r, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &total, &n, WINHTTP_NO_HEADER_INDEX)) total = 0;
        if (code != 200) { char b[40]; snprintf(b, sizeof(b), "GitHub answered %lu", code); Fail(UPE_NET, b); }
        else for (std::vector<uint8_t> b(65536);;) {
            DWORD got = 0;
            if (progress && s_cancel) { Fail(UPE_CANCEL, "cancelled"); break; }
            if (!w.ReadData(r, b.data(), (DWORD)b.size(), &got)) { Fail(UPE_NET, "the connection was lost"); break; }
            if (!got) { ok = !total || out.size() == total; if (!ok) Fail(UPE_NET, "it did not come whole"); break; }
            if (out.size() + got > most) { Fail(UPE_BAD, "it is too big"); break; }
            out.insert(out.end(), b.begin(), b.begin() + got);
            if (progress && g_cfg.dbgUpdateBreak == 5) Sleep(got / 60);       // debug: a slow connection
            if (progress && total) s_percent = (LONG)(out.size() * 100ull / total);
        }
    } else { char b[60]; snprintf(b, sizeof(b), "no connection (error %lu)", GetLastError()); Fail(UPE_NET, b); }
    for (HINTERNET h : {r, c, s}) if (h) w.CloseHandle(h);
    return ok;
}

// ------------------------------------------------------------------ GitHub's answer: just enough JSON for it
struct Json {
    const char *p, *e;
    void space() { while (p < e && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) ++p; }
    bool is(char c) { space(); if (p < e && *p == c) { ++p; return true; } return false; }
    std::string text() {
        std::string o;
        if (!is('"')) return o;
        while (p < e && *p != '"') {
            if (*p == '\\' && p + 1 < e) {
                ++p;
                if (*p == 'u') { p += std::min<ptrdiff_t>(5, e - p); o += '?'; continue; }
                o += *p == 'n' ? '\n' : *p == 't' ? '\t' : *p;
            } else o += *p;
            ++p;
        }
        if (p < e) ++p;
        return o;
    }
    void skip(int deep = 0) {
        space();
        if (p >= e || deep > 64) { p = e; return; }
        if (*p == '"') { text(); return; }
        if (*p == '{' || *p == '[') {
            char close = *p++ == '{' ? '}' : ']';
            while (p < e && !is(close)) { const char* a = p; skip(deep + 1); if (!is(':')) is(','); if (p == a) { p = e; return; } }
            return;
        }
        while (p < e && *p != ',' && *p != '}' && *p != ']' && *p != ':') ++p;
    }
    std::string plain() { space(); if (p < e && *p == '"') return text(); const char* a = p; skip(); return std::string(a, p); }
    template <class T> void members(T each) {
        if (!is('{')) { skip(); return; }
        while (p < e && !is('}')) {
            std::string k = text();
            if (!is(':')) { p = e; return; }
            const char* a = p; each(k);
            if (p == a) { p = e; return; }
            is(',');
        }
    }
};
static bool ReadRelease(const std::vector<uint8_t>& d) {
    Json j = {(const char*)d.data(), (const char*)d.data() + d.size()};
    std::string tag; bool draft = false, early = false;
    s_zip.clear(); s_sha.clear(); s_size = 0;
    j.members([&](const std::string& k) {
        if (k == "tag_name") tag = j.plain();
        else if (k == "draft") draft = j.plain() == "true";
        else if (k == "prerelease") early = j.plain() == "true";
        else if (k == "assets" && j.is('[')) {
            while (j.p < j.e && !j.is(']')) {
                std::string name, url, sha; size_t size = 0; const char* a = j.p;
                j.members([&](const std::string& m) {
                    if (m == "name") name = j.plain(); else if (m == "browser_download_url") url = j.plain();
                    else if (m == "size") size = strtoul(j.plain().c_str(), nullptr, 10); else if (m == "digest") sha = j.plain(); else j.skip();
                });
                for (char& c : name) c = (char)tolower((uint8_t)c);
                bool zip = name.size() > 4 && !name.compare(name.size() - 4, 4, ".zip") && name.find("source") == std::string::npos;
                if (zip && s_zip.empty() && !url.compare(0, sizeof(kDownloads) - 1, kDownloads)) { s_zip = url; s_size = size; s_sha = sha; }
                if (j.p == a) { j.p = j.e; break; }
                j.is(',');
            }
        } else j.skip();
    });
    if (draft || early || tag.empty()) return false;
    s_tag.clear();
    for (char c : tag) if (isdigit((uint8_t)c) || (c == '.' && !s_tag.empty())) s_tag += c; else if (!s_tag.empty()) break;
    return !s_tag.empty() && s_tag.size() < 16;
}
// The parts are numbers: 1.9 < 1.10.
static int Compare(const std::string& a, const std::string& b) {
    const char *p = a.c_str(), *q = b.c_str();
    for (int i = 0; i < 4; ++i) {
        char *pe, *qe;
        long x = strtol(p, &pe, 10), y = strtol(q, &qe, 10);
        if (x != y) return x < y ? -1 : 1;
        p = *pe == '.' ? pe + 1 : pe; q = *qe == '.' ? qe + 1 : qe;
    }
    return 0;
}
static std::string Sha256(const std::vector<uint8_t>& d) {
    std::string o; HCRYPTPROV h = 0; HCRYPTHASH s = 0; uint8_t b[32]; DWORD n = 32;
    if (!CryptAcquireContextW(&h, nullptr, nullptr, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)) return o;
    if (CryptCreateHash(h, 0x800c /*CALG_SHA_256*/, 0, 0, &s)) {
        if (CryptHashData(s, d.data(), (DWORD)d.size(), 0) && CryptGetHashParam(s, HP_HASHVAL, b, &n, 0))
            for (uint8_t v : b) { char t[3]; snprintf(t, 3, "%02x", v); o += t; }
        CryptDestroyHash(s);
    }
    CryptReleaseContext(h, 0);
    return o;
}

// ------------------------------------------------------------------ the ZIP
static uint32_t U32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint16_t U16(const uint8_t* p) { uint16_t v; memcpy(&v, p, 2); return v; }
// Deflate (RFC 1951). o has the size it must come to.
static bool Inflate(const uint8_t* in, size_t n, std::vector<uint8_t>& o) {
    struct Huff {
        uint16_t count[16], sym[288];
        void make(const uint8_t* len, int k) {
            memset(count, 0, sizeof(count));
            for (int i = 0; i < k; ++i) ++count[len[i]];
            count[0] = 0;
            uint16_t of[16] = {};
            for (int i = 1; i < 15; ++i) of[i + 1] = of[i] + count[i];
            for (int i = 0; i < k; ++i) if (len[i]) sym[of[len[i]]++] = (uint16_t)i;
        }
    };
    size_t p = 0, at = 0; uint32_t hold = 0; int have = 0; bool bad = false;
    auto bits = [&](int k) -> uint32_t {
        while (have < k) { if (p >= n) { bad = true; return 0; } hold |= (uint32_t)in[p++] << have; have += 8; }
        uint32_t v = hold & ((1u << k) - 1); hold >>= k; have -= k; return v;
    };
    auto sym = [&](const Huff& h) -> int {
        int code = 0, first = 0, idx = 0;
        for (int l = 1; l < 16; ++l) {
            code |= (int)bits(1);
            if (bad) return -1;
            int c = h.count[l];
            if (code - c < first) return h.sym[idx + (code - first)];
            idx += c; first = (first + c) << 1; code <<= 1;
        }
        return -1;
    };
    static const uint16_t kL[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const uint16_t kD[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const uint8_t kLx[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const uint8_t kDx[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    static const uint8_t kO[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    for (bool last = false; !last && !bad;) {
        last = bits(1) != 0;
        int kind = (int)bits(2);
        if (bad || kind == 3) return false;
        if (kind == 0) {
            hold = 0; have = 0;
            if (p + 4 > n) return false;
            size_t l = U16(in + p); p += 4;
            if (p + l > n || at + l > o.size()) return false;
            if (l) memcpy(&o[at], in + p, l);
            p += l; at += l;
            continue;
        }
        Huff L, D; uint8_t len[320] = {};
        if (kind == 1) {
            int i = 0;
            for (; i < 144; ++i) len[i] = 8;
            for (; i < 256; ++i) len[i] = 9;
            for (; i < 280; ++i) len[i] = 7;
            for (; i < 288; ++i) len[i] = 8;
            L.make(len, 288);
            for (i = 0; i < 30; ++i) len[i] = 5;
            D.make(len, 30);
        } else {
            int nl = (int)bits(5) + 257, nd = (int)bits(5) + 1, nc = (int)bits(4) + 4;
            if (nl > 286 || nd > 30) return false;
            for (int i = 0; i < nc; ++i) len[kO[i]] = (uint8_t)bits(3);
            Huff C; C.make(len, 19);
            memset(len, 0, sizeof(len));
            for (int i = 0; i < nl + nd;) {
                int s = sym(C);
                if (s < 0) return false;
                if (s < 16) { len[i++] = (uint8_t)s; continue; }
                uint8_t v = 0; int k;
                if (s == 16) { if (!i) return false; v = len[i - 1]; k = 3 + (int)bits(2); }
                else k = s == 17 ? 3 + (int)bits(3) : 11 + (int)bits(7);
                if (i + k > nl + nd) return false;
                while (k--) len[i++] = v;
            }
            L.make(len, nl); D.make(len + nl, nd);
        }
        for (;;) {
            int s = sym(L);
            if (s < 0) return false;
            if (s < 256) { if (at >= o.size()) return false; o[at++] = (uint8_t)s; continue; }
            if (s == 256) break;
            if (s > 285) return false;
            size_t l = kL[s - 257] + bits(kLx[s - 257]);
            int d = sym(D);
            if (d < 0 || d > 29) return false;
            size_t b = kD[d] + bits(kDx[d]);
            if (bad || b > at || at + l > o.size()) return false;
            for (size_t i = 0; i < l; ++i, ++at) o[at] = o[at - b];
        }
    }
    return !bad && at == o.size();
}
static uint32_t Crc(const uint8_t* d, size_t n) {
    static uint32_t t[256];
    if (!t[1]) for (uint32_t i = 0; i < 256; ++i) { uint32_t c = i; for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1; t[i] = c; }
    uint32_t c = ~0u;
    while (n--) c = t[(c ^ *d++) & 255] ^ (c >> 8);
    return ~c;
}
// Where a file of the ZIP belongs, from the game's folder on, or nothing when it doesn't belong there. A folder around
// everything is taken off.
static std::string Belongs(std::string n) {
    for (char& c : n) if (c == '\\') c = '/';
    if (n.empty() || n.back() == '/' || n[0] == '/' || n.find("..") != std::string::npos || n.find(':') != std::string::npos) return "";
    for (char c : n) if ((uint8_t)c < 32 || (uint8_t)c > 126 || strchr("\"*?<>|", c)) return "";
    std::string l = n;
    for (char& c : l) c = (char)tolower((uint8_t)c);
    static const char kDir[] = "asm2reborn/";
    size_t k = l.find(kDir), d = l.rfind('/');
    if (k != std::string::npos && (k == 0 || l[k - 1] == '/')) {
        l = l.substr(k + sizeof(kDir) - 1); n = n.substr(k + sizeof(kDir) - 1);
        auto ends = [&](const char* e) { size_t m = strlen(e); return l.size() >= m && !l.compare(l.size() - m, m, e); };
        if (l.empty() || ends(".ini") || ends(".log") || l == "dxvk.conf" || !l.compare(0, 5, "saves") || !l.compare(0, 6, "backup")) return "";
        return "ASM2Reborn/" + n;
    }
    return (d == std::string::npos ? l : l.substr(d + 1)) == "d3d9.dll" ? "d3d9.dll" : "";
}
typedef std::map<std::string, std::vector<uint8_t>> Files;
static bool Unzip(const std::vector<uint8_t>& z, Files& out) {
    auto bad = [] { return Fail(UPE_BAD, "the ZIP is damaged"); };
    if (z.size() < 22) return bad();
    size_t e = z.size() - 22;
    while (e && U32(&z[e]) != 0x06054b50 && z.size() - e < 65600) --e;
    if (U32(&z[e]) != 0x06054b50) return bad();
    int n = U16(&z[e + 10]); size_t c = U32(&z[e + 16]), all = 0;
    for (int i = 0; i < n; ++i) {
        if (c + 46 > z.size() || U32(&z[c]) != 0x02014b50) return bad();
        int how = U16(&z[c + 10]);
        uint32_t crc = U32(&z[c + 16]), packed = U32(&z[c + 20]), size = U32(&z[c + 24]), nl = U16(&z[c + 28]), xl = U16(&z[c + 30]), cl = U16(&z[c + 32]), at = U32(&z[c + 42]);
        if (c + 46 + nl > z.size()) return bad();
        std::string name((const char*)&z[c + 46], nl), to = Belongs(name);
        c += 46 + nl + xl + cl;
        if (at + 30ull + nl > z.size() || U32(&z[at]) != 0x04034b50 || U16(&z[at + 26]) != nl || name.compare(0, nl, (const char*)&z[at + 30], nl)) return bad();
        if (to.empty()) continue;
        unsigned long long d = at + 30ull + U16(&z[at + 26]) + U16(&z[at + 28]);
        all += size;
        if (d + packed > z.size() || size > 64u << 20 || all > 200u << 20) return bad();
        std::vector<uint8_t>& o = out[to];
        o.assign(size, 0);
        if (how == 0 && packed == size) { if (size) memcpy(o.data(), &z[(size_t)d], size); }
        else if (how != 8 || !Inflate(z.data() + (size_t)d, packed, o)) return bad();
        if (Crc(o.data(), size) != crc) return bad();
    }
    // it has to be this mod: its DLL, for 32 bits, and its folder
    auto it = out.find("d3d9.dll"); static const char kName[] = ASMR_NAME;
    if (it == out.end() || out.size() < 3) return Fail(UPE_BAD, "it is not a release of the mod");
    const std::vector<uint8_t>& l = it->second;
    uint32_t pe = l.size() > 0x40 ? U32(&l[0x3c]) : 0;
    if (!pe || pe + 6ull > l.size() || U32(&l[pe]) != 0x4550 || U16(&l[pe + 4]) != 0x14c ||
        std::search(l.begin(), l.end(), kName, kName + sizeof(kName) - 1) == l.end()) return Fail(UPE_BAD, "it is not a release of the mod");
    return true;
}

// ------------------------------------------------------------------ putting it in place
static bool WriteNew(const std::wstring& p, const std::vector<uint8_t>& d) {
    HANDLE f = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD wr = 0;
    bool ok = WriteFile(f, d.data(), (DWORD)d.size(), &wr, nullptr) && wr == d.size() && FlushFileBuffers(f);
    CloseHandle(f);
    return ok;
}
static bool Exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }
static bool Install(const Files& files) {
    std::vector<std::wstring> to; bool ok = true;
    for (auto& f : files) {
        std::wstring p = g_gameDir + std::wstring(f.first.begin(), f.first.end());
        for (wchar_t& c : p) if (c == L'/') c = L'\\';
        for (size_t k = g_gameDir.size(); (k = p.find(L'\\', k)) != std::wstring::npos; ++k) CreateDirectoryW(p.substr(0, k).c_str(), nullptr);
        to.push_back(p);
        if (g_cfg.dbgUpdateBreak == 3 && to.size() == 5) { SetLastError(ERROR_ACCESS_DENIED); ok = false; }
        if (!ok || !WriteNew(p + L".new", f.second)) {
            char b[80]; snprintf(b, sizeof(b), "a file could not be written into the game's folder (error %lu)", GetLastError());
            ok = Fail(UPE_WRITE, b); break;
        }
    }
    size_t done = 0;
    for (; ok && done < to.size(); ++done) {
        const std::wstring& p = to[done];
        bool was = Exists(p);
        DWORD attr = was ? GetFileAttributesW(p.c_str()) : 0;
        if (was && (attr & FILE_ATTRIBUTE_READONLY)) SetFileAttributesW(p.c_str(), attr & ~FILE_ATTRIBUTE_READONLY);
        if (g_cfg.dbgUpdateBreak == 4 && done == 5) { SetLastError(ERROR_ACCESS_DENIED); ok = false; }
        if (!ok || (was && !MoveFileExW(p.c_str(), (p + L".old").c_str(), MOVEFILE_REPLACE_EXISTING))) {
            char b[80]; snprintf(b, sizeof(b), "a file could not be replaced (error %lu)", GetLastError());
            ok = Fail(UPE_WRITE, b); break;
        }
        if (!MoveFileExW((p + L".new").c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            char b[80]; snprintf(b, sizeof(b), "a file could not be put in place (error %lu)", GetLastError());
            if (was) MoveFileW((p + L".old").c_str(), p.c_str());
            ok = Fail(UPE_WRITE, b); break;
        }
    }
    if (!ok) {
        for (size_t i = done; i-- > 0;) { DeleteFileW(to[i].c_str()); if (Exists(to[i] + L".old")) MoveFileW((to[i] + L".old").c_str(), to[i].c_str()); }
        for (auto& p : to) DeleteFileW((p + L".new").c_str());
        Log("Update: %d files put back", (int)done);
        return false;
    }
    for (auto& p : to) DeleteFileW((p + L".old").c_str());         // the ones in use stay until the next start
    Log("Update: %d files put in place", (int)to.size());
    return true;
}
// What the last update left behind: files that were in use then.
static void CleanUp(const std::wstring& dir, int deep) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        std::wstring n = fd.cFileName;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (deep > 0 && n != L"." && n != L".." && _wcsnicmp(n.c_str(), L"saves", 5) && _wcsicmp(n.c_str(), L"backup")) CleanUp(dir + n + L"\\", deep - 1);
        } else if (n.size() > 4 && (!_wcsicmp(n.c_str() + n.size() - 4, L".old") || !_wcsicmp(n.c_str() + n.size() - 4, L".new"))) {
            if (DeleteFileW((dir + n).c_str())) Log("Update: removed %ls", n.c_str());
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

// ------------------------------------------------------------------ the two threads
static DWORD WINAPI Look(LPVOID wait) {
    Sleep((DWORD)(uintptr_t)wait);
    std::vector<uint8_t> d;
    if (g_cfg.dbgRemote) ModuleNews(nullptr);
    struct News { ~News() { if (g_cfg.dbgRemote) { ModuleNews("after the check"); Sleep(3000); ModuleNews("3 s later"); } } } news;
    if (!Fetch(std::wstring(L"https://api.github.com/repos/") + REPO + L"/releases/latest", d, 4u << 20, false)) {
        Log("Update check: %s", s_why.c_str());
        s_state = UPD_NOTHING; return 0;
    }
    if (!ReadRelease(d)) { Log("Update check: no release found"); s_state = UPD_NOTHING; return 0; }
    bool newer = Compare(s_mine, s_tag) < 0;
    Log("Update check: the latest release is %s, this is %s%s", s_tag.c_str(), s_mine.c_str(), newer && s_zip.empty() ? " (that release has no ZIP)" : "");
    s_state = newer && !s_zip.empty() ? UPD_FOUND : UPD_NOTHING;
    return 0;
}
static DWORD WINAPI Get(LPVOID) {
    std::vector<uint8_t> z; Files files;
    std::string url = g_cfg.dbgUpdateBreak == 2 ? s_zip + ".missing" : s_zip;
    Log("Update: getting %s", url.c_str());
    if (g_cfg.dbgRemote) ModuleNews(nullptr);
    bool ok = Fetch(std::wstring(url.begin(), url.end()), z, 128u << 20, true);
    if (g_cfg.dbgRemote) ModuleNews("after the download");
    if (ok && g_cfg.dbgUpdateBreak == 1) z[z.size() / 2] ^= 1;
    if (ok && s_size && z.size() != s_size) ok = Fail(UPE_BAD, "it does not have the size GitHub gives for it");
    if (ok && !s_sha.compare(0, 7, "sha256:") && s_sha.substr(7) != Sha256(z)) ok = Fail(UPE_BAD, "it is not the file that was published (SHA-256)");
    if (ok) ok = Unzip(z, files);
    if (ok && InterlockedExchange(&s_cancel, 2)) ok = Fail(UPE_CANCEL, "cancelled");
    if (ok) ok = Install(files);
    if (!ok) Log("Update: %s; nothing was changed", s_why.c_str());
    else Log("Update: version %s is in place", s_tag.c_str());
    s_state = ok ? UPD_READY : UPD_FAILED;
    return 0;
}
void UpdateGet() {
    if (s_state != UPD_FOUND && s_state != UPD_FAILED) return;
    s_percent = 0; s_cancel = 0; s_error = UPE_NONE;
    s_state = UPD_LOADING;
    HANDLE h = CreateThread(nullptr, 0, Get, nullptr, 0, nullptr);
    if (h) CloseHandle(h); else { Fail(UPE_NET, "no thread"); s_state = UPD_FAILED; }
}
// Stops a download. (False when the files are being put in place already: that takes a moment and is finished.)
bool UpdateCancel() { return InterlockedCompareExchange(&s_cancel, 1, 0) == 0; }

static void StartLooking(DWORD wait) {
    if (!s_ready) return;                          // the check was off at the start: from the next one on
    if (s_state != UPD_IDLE && s_state != UPD_NOTHING) return;
    s_state = UPD_ASKING;
    HANDLE h = CreateThread(nullptr, 0, Look, (LPVOID)(uintptr_t)wait, 0, nullptr);
    if (h) CloseHandle(h); else s_state = UPD_NOTHING;
}
void UpdateLookNow() { StartLooking(0); }
void UpdateStart() {
    static bool once = false;
    if (once) return;
    once = true;
    CleanUp(g_modDir, 2);
    if (Exists(g_gameDir + L"d3d9.dll.old") && DeleteFileW((g_gameDir + L"d3d9.dll.old").c_str())) Log("Update: removed d3d9.dll.old");
    DeleteFileW((g_gameDir + L"d3d9.dll.new").c_str());
    if (g_cfg.dbgUpdateAs > 0) { char b[16]; snprintf(b, sizeof(b), "%d.%02d", g_cfg.dbgUpdateAs / 100, g_cfg.dbgUpdateAs % 100); s_mine = b; Log("Debug: the update check takes this for version %s", b); }
    if (g_cfg.updateCheck) { LoadNetDlls(); StartLooking(4000); }
    else Log("Update check: off");
}
// The setting (Settings > VIDEO, F1 > About, NEVER SHOW AGAIN).
void UpdateCheckSet(bool on) {
    g_cfg.updateCheck = on ? 1 : 0;
    if (on) StartLooking(0);
}
