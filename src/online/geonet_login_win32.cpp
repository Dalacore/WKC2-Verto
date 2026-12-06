// geonet_login_win32.cpp -- the sign-in screen shown when the PC version starts (player mode).
//
// Create an account or sign in with a name and password against the GeoNet server's
// /launcher/* endpoints (wkc_server src/cgi/GeoNet/LauncherAccounts.cs), or play offline. On a
// sign-in the account name becomes the game's PSN online id and the server's entitlements (the
// GeoNet Licence) become the game's, for this session:
//   WKC2_GEONET=1, PS3_NET_ONLINE=1, PS3_NP_ONLINE_ID=<name>, WKC2_ENTITLEMENTS=<list>,
//   WKC2_GEONET_TOKEN=<the account's GeoNet token, only if it already has a GeoNet home>,
//   PS3_NET_HOSTS=shirokishius.ps3.online.scea.com=<server host>   (read by geonet_np.cpp / the SDK)
// Settings live in geonet-login.ini beside the exe:
//   server=<host>[:port]   (default play.wkcgeo.net:10095)
//   name=<last name>       remember=1|0       token=<"remember me" token, DPAPI-encrypted, hex>
//   auto=1|0               WKC local (remember sign-in): sign in with the remembered token by itself
// WKC local (remember sign-in): Request: "remember password does not work on the login screen". The token WAS remembered and
// valid (server log: 7 password sign-ins, 0 resumes), but the window showed an EMPTY password box with the cursor in it, so it
// looked forgotten and the password got typed every time. Now a remembered account shows placeholder dots (never the
// password: only the DPAPI-protected token is kept), the cursor sits on Sign In (Enter / one click resumes), an optional
// "Sign in automatically" tick, and a refused token says why and keeps the name. The ini is written atomically.
// WKC local (update check): Request: "is there a way to push updates through Github to the program on our login page?" -- a
// public build (release.json) checks GitHub's latest release in the background and offers "Update now" (see update_check).
// Shown only in player mode, and never when WKC2_GEONET is already set (research probes set it
// themselves) or WKC2_GEONET_LOGIN=0.
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define UNICODE
#include <windows.h>
#include <winhttp.h>
#include <wincrypt.h>
#include <shellapi.h>   // WKC local (update check): ShellExecuteW
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <map>
#include <string>
#include <vector>
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")

namespace {
constexpr const char* default_server = "play.wkcgeo.net:10095";
enum : int { id_name = 101, id_pass, id_confirm, id_claim, id_remember, id_signin = IDOK, id_toggle = 110,
             id_offline = 111, id_auto = 112,     // WKC local (remember sign-in): + id_auto
             id_update = 113, id_notes = 114 };   // WKC local (update check)
constexpr UINT_PTR auto_timer = 7;
const wchar_t* const placeholder_text = L"\x2022\x2022\x2022\x2022\x2022\x2022\x2022\x2022\x2022\x2022";   // shown as dots (ES_PASSWORD)

std::filesystem::path ini_path;
std::map<std::string, std::string> ini;
bool create_mode = false, finished = false, signed_in = false;
std::string result_name, result_entitlements, result_geonet_token;
HWND wnd, e_name, e_pass, e_confirm, e_claim, c_remember, b_signin, b_toggle, b_offline;
HWND c_auto;                       // WKC local (remember sign-in)
bool pass_placeholder = false;     // the password box shows the remembered-sign-in dots, not a typed password
bool setting_text = false;         // our own SetWindowText (not the player typing)
HWND l_confirm, l_claim, l_status, l_mode, l_hint;
HFONT f_body, f_title, f_small;
HBRUSH br_bg, br_edit;
std::wstring status_text;
bool status_error = false;
int dpi = 96;
int S(int v) { return MulDiv(v, dpi, 96); }

std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0); MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n); return w;
}
std::string narrow(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0); WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr); return s;
}
std::string text_of(HWND h) {
    int n = GetWindowTextLengthW(h); std::wstring w(n + 1, 0);
    GetWindowTextW(h, w.data(), n + 1); w.resize(n); return narrow(w);
}

// ---- settings file
void load_ini() {
    std::ifstream f(ini_path);
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        auto eq = line.find('=');
        if (eq != std::string::npos) ini[line.substr(0, eq)] = line.substr(eq + 1);
    }
}
void save_ini() {   // WKC local (remember sign-in): written to a .tmp first and moved over (never a half-written file)
    std::filesystem::path tmp = ini_path; tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::trunc);
        f << "# White Knight Chronicles II (PC) -- GeoNet sign-in settings.\n"
             "# server = the GeoNet server (host or host:port). The other lines are written by the sign-in screen.\n";
        for (auto& [k, v] : ini) f << k << '=' << v << '\n';
        if (!f) return;
    }
    MoveFileExW(tmp.c_str(), ini_path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}
std::string protect(const std::string& s) {   // DPAPI: only this Windows user can read it back
    DATA_BLOB in{ (DWORD)s.size(), (BYTE*)s.data() }, out{};
    if (!CryptProtectData(&in, L"WKC2 GeoNet", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return {};
    static const char* hx = "0123456789abcdef";
    std::string h;
    for (DWORD i = 0; i < out.cbData; ++i) { h += hx[out.pbData[i] >> 4]; h += hx[out.pbData[i] & 15]; }
    LocalFree(out.pbData); return h;
}
std::string unprotect(const std::string& h) {
    std::vector<BYTE> b;
    for (size_t i = 0; i + 1 < h.size(); i += 2) b.push_back((BYTE)std::stoi(h.substr(i, 2), nullptr, 16));
    DATA_BLOB in{ (DWORD)b.size(), b.data() }, out{};
    if (b.empty() || !CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return {};
    std::string s((char*)out.pbData, out.cbData); LocalFree(out.pbData); return s;
}

// ---- server
std::string server() { auto it = ini.find("server"); return it != ini.end() && !it->second.empty() ? it->second : default_server; }
std::string server_host() { auto s = server(); auto c = s.rfind(':'); return c == std::string::npos ? s : s.substr(0, c); }
int server_port() { auto s = server(); auto c = s.rfind(':'); return c == std::string::npos ? 10095 : atoi(s.c_str() + c + 1); }
// WKC local (sign-in HTTPS, 2026-12-05): the name and password go to the server in the request, so a public server is
// reached over HTTPS (port 443, certificate checked by Windows); the droplet's cgi refuses /launcher/* that did not come
// through its HTTPS proxy. A server on this PC or the home network (the local test stack) stays plain HTTP on its port.
bool server_is_local() {
    std::string h = server_host();
    std::transform(h.begin(), h.end(), h.begin(), [](unsigned char c) { return (char)tolower(c); });
    if (h == "localhost" || h == "::1" || h == "[::1]" || h.rfind("127.", 0) == 0 || h.rfind("10.", 0) == 0 ||
        h.rfind("192.168.", 0) == 0) return true;
    if (h.rfind("172.", 0) == 0) { int b = atoi(h.c_str() + 4); return b >= 16 && b <= 31; }
    auto ends = [&](const char* sfx) { size_t n = strlen(sfx); return h.size() > n && h.compare(h.size() - n, n, sfx) == 0; };
    return ends(".localhost") || ends(".local") || ends(".test");
}
std::string signin_address() {   // what the player is told when it can't be reached
    return server_is_local() ? "http://" + server_host() + ":" + std::to_string(server_port()) : "https://" + server_host();
}

std::string json_escape(const std::string& s) {
    std::string o;
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
        else if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += (char)c;
    }
    return o;
}
// minimal reader for the flat {"k":"v",...,"entitlements":["a","b"]} answers
std::string json_str(const std::string& j, const std::string& key) {
    auto k = j.find("\"" + key + "\"");
    if (k == std::string::npos) return {};
    auto q = j.find('"', j.find(':', k) + 1);
    if (q == std::string::npos) return {};
    std::string v;
    for (size_t i = q + 1; i < j.size() && j[i] != '"'; ++i) {
        if (j[i] == '\\' && i + 1 < j.size()) { ++i; v += j[i] == 'n' ? '\n' : j[i]; }
        else v += j[i];
    }
    return v;
}
bool json_ok(const std::string& j) {
    auto k = j.find("\"ok\""); return k != std::string::npos && j.find("true", k) == j.find(':', k) + 1;
}
std::string json_list(const std::string& j, const std::string& key) {
    auto k = j.find("\"" + key + "\""); if (k == std::string::npos) return {};
    auto a = j.find('[', k), b = j.find(']', a); if (a == std::string::npos || b == std::string::npos) return {};
    std::string out, inner = j.substr(a + 1, b - a - 1);
    for (size_t i = 0; i < inner.size(); ++i) if (inner[i] != '"' && inner[i] != ' ') out += inner[i];
    return out;   // comma separated
}

bool post(const char* path, const std::string& body, std::string& reply, std::string& error) {
    HINTERNET s = WinHttpOpen(L"WKC2-PC-Launcher/1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0);
    if (!s) { error = "Could not start the network."; return false; }
    WinHttpSetTimeouts(s, 5000, 5000, 8000, 8000);
    const bool secure = !server_is_local();   // WKC local (sign-in HTTPS)
    HINTERNET c = WinHttpConnect(s, widen(server_host()).c_str(),
                                 secure ? INTERNET_DEFAULT_HTTPS_PORT : (INTERNET_PORT)server_port(), 0);
    HINTERNET r = c ? WinHttpOpenRequest(c, L"POST", widen(path).c_str(), nullptr, nullptr, nullptr,
                                         secure ? WINHTTP_FLAG_SECURE : 0) : nullptr;
    bool ok = r && WinHttpSendRequest(r, L"Content-Type: application/json\r\n", (DWORD)-1L,
                                      (void*)body.data(), (DWORD)body.size(), (DWORD)body.size(), 0)
                && WinHttpReceiveResponse(r, nullptr);
    if (ok) {
        DWORD n = 0;
        while (WinHttpQueryDataAvailable(r, &n) && n) {
            std::string chunk(n, 0); DWORD got = 0;
            if (!WinHttpReadData(r, chunk.data(), n, &got)) break;
            reply.append(chunk.data(), got);
        }
    } else error = "Can't reach the GeoNet server (" + signin_address() + ").";
    if (r) WinHttpCloseHandle(r); if (c) WinHttpCloseHandle(c); WinHttpCloseHandle(s);
    return ok;
}

void set_status(const std::wstring& t, bool error);
// ---- WKC local (update check): a newer release of this project on GitHub shows a banner with "Update now".
// The public build stamps WKC2_PC_VERSION / WKC2_UPDATE_REPO from release.json (CMakeLists.txt); a build without them never
// checks. The check runs on its own thread against https://api.github.com/repos/<repo>/releases/latest (test override:
// update_api=<base URL> in geonet-login.ini or WKC2_UPDATE_API; off: update_check=0 in geonet-login.ini). "Update now" starts
// system\update_game.ps1 (download the release's source, rebuild with the player's build folder, install) and quits.
#if defined(WKC2_PC_VERSION) && defined(WKC2_UPDATE_REPO)
constexpr const char* pc_version = WKC2_PC_VERSION;
constexpr const char* update_repo = WKC2_UPDATE_REPO;
#else
constexpr const char* pc_version = "";
constexpr const char* update_repo = "";
#endif
constexpr UINT wm_update = WM_APP + 41;
std::filesystem::path exe_folder;
HWND l_update, b_update, b_notes;
bool update_shown = false;
std::string upd_tag, upd_title, upd_notes, upd_zip, upd_page;   // written by the check thread BEFORE it posts wm_update

std::vector<int> version_parts(const std::string& v) {   // "v1.2.3" / "1.2" -> {1,2,3} / {1,2}
    std::vector<int> out; size_t i = 0;
    while (i < v.size() && !isdigit((unsigned char)v[i])) ++i;
    while (i < v.size() && isdigit((unsigned char)v[i])) {
        int n = 0; while (i < v.size() && isdigit((unsigned char)v[i])) n = n * 10 + (v[i++] - '0');
        out.push_back(n);
        if (i < v.size() && v[i] == '.') ++i; else break;
    }
    return out;
}
bool is_newer(const std::string& candidate, const std::string& current) {
    auto a = version_parts(candidate), b = version_parts(current);
    if (a.empty() || b.empty()) return false;
    for (size_t i = 0; i < (std::max)(a.size(), b.size()); ++i) {   // (std::max): windows.h defines a max macro
        int x = i < a.size() ? a[i] : 0, y = i < b.size() ? b[i] : 0;
        if (x != y) return x > y;
    }
    return false;
}
// a JSON string value with every escape decoded (\n, \", \uXXXX incl. surrogate pairs -> UTF-8); null / missing -> ""
std::string json_text(const std::string& j, const std::string& key) {
    auto k = j.find("\"" + key + "\""); if (k == std::string::npos) return {};
    size_t i = j.find(':', k); if (i == std::string::npos) return {};
    ++i; while (i < j.size() && (j[i] == ' ' || j[i] == '\t' || j[i] == '\r' || j[i] == '\n')) ++i;
    if (i >= j.size() || j[i] != '"') return {};
    std::string v;
    auto put = [&](unsigned cp) {
        if (cp < 0x80) v += (char)cp;
        else if (cp < 0x800) { v += (char)(0xC0 | (cp >> 6)); v += (char)(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) { v += (char)(0xE0 | (cp >> 12)); v += (char)(0x80 | ((cp >> 6) & 0x3F)); v += (char)(0x80 | (cp & 0x3F)); }
        else { v += (char)(0xF0 | (cp >> 18)); v += (char)(0x80 | ((cp >> 12) & 0x3F)); v += (char)(0x80 | ((cp >> 6) & 0x3F)); v += (char)(0x80 | (cp & 0x3F)); }
    };
    auto hex4 = [&](size_t at) { return at + 4 <= j.size() ? (unsigned)strtoul(j.substr(at, 4).c_str(), nullptr, 16) : 0u; };
    for (++i; i < j.size() && j[i] != '"'; ++i) {
        if (j[i] != '\\' || i + 1 >= j.size()) { v += j[i]; continue; }
        const char e = j[++i];
        if (e == 'n') v += '\n'; else if (e == 't') v += '\t'; else if (e == 'r') {}   // CR dropped
        else if (e == 'u') {
            unsigned cp = hex4(i + 1); i += 4;
            if (cp >= 0xD800 && cp < 0xDC00 && i + 6 < j.size() && j[i + 1] == '\\' && j[i + 2] == 'u') {
                unsigned lo = hex4(i + 3); if (lo >= 0xDC00 && lo < 0xE000) { cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00); i += 6; }
            }
            put(cp);
        } else v += e;   // \" \\ \/ (and \b \f as the letter -- never in release notes)
    }
    return v;
}
bool update_check_enabled() {
    const char* off = std::getenv("WKC2_UPDATE_CHECK");
    if (off && *off == '0') return false;
    auto off_ini = ini.find("update_check");   // find, not []: never adds an empty line to the player's ini
    if (off_ini != ini.end() && off_ini->second == "0") return false;
    const std::string repo = update_repo;
    return *pc_version && !repo.empty() && repo.find('/') != std::string::npos && repo.find("OWNER") == std::string::npos;
}
bool http_get(const std::wstring& url, std::string& reply, DWORD& status) {
    URL_COMPONENTS u{}; u.dwStructSize = sizeof u;
    wchar_t host[256] = {}, path[2048] = {};
    u.lpszHostName = host; u.dwHostNameLength = 256; u.lpszUrlPath = path; u.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &u)) return false;
    HINTERNET s = WinHttpOpen(L"WKC2-PC-Updater/1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0);
    if (!s) return false;
    WinHttpSetTimeouts(s, 5000, 5000, 8000, 8000);
    HINTERNET c = WinHttpConnect(s, host, u.nPort, 0);
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", path, nullptr, nullptr, nullptr,
                                         u.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0) : nullptr;
    bool ok = r && WinHttpSendRequest(r, L"Accept: application/vnd.github+json\r\n", (DWORD)-1L, nullptr, 0, 0, 0)
                && WinHttpReceiveResponse(r, nullptr);
    if (ok) {
        DWORD sz = sizeof status;
        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &sz, nullptr);
        DWORD n = 0;
        while (WinHttpQueryDataAvailable(r, &n) && n && reply.size() < (4u << 20)) {
            std::string chunk(n, 0); DWORD got = 0;
            if (!WinHttpReadData(r, chunk.data(), n, &got)) break;
            reply.append(chunk.data(), got);
        }
    }
    if (r) WinHttpCloseHandle(r); if (c) WinHttpCloseHandle(c); WinHttpCloseHandle(s);
    return ok;
}
// The release notes are written in GitHub's Markdown; a Windows message box shows plain text. Headings lose their
// '#', list items get a bullet, **bold** / *italic* / `code` marks and [text](link) brackets go, runs of blank lines
// shrink to one. Cut at a whole line, never inside a UTF-8 character.
std::string plain_notes(const std::string& md, size_t limit) {
    std::string out, line;
    int blanks = 0;
    auto flush = [&](std::string l) {
        size_t i = 0; while (i < l.size() && (l[i] == ' ' || l[i] == '\t')) ++i;
        std::string indent = l.substr(0, i), body = l.substr(i);
        if (!body.empty() && body[0] == '#') {   // heading
            size_t j = 0; while (j < body.size() && body[j] == '#') ++j;
            while (j < body.size() && body[j] == ' ') ++j;
            body = body.substr(j);
            if (!out.empty() && blanks == 0) { out += "\n"; blanks = 1; }
        } else if (body.size() > 1 && (body[0] == '-' || body[0] == '*' || body[0] == '+') && body[1] == ' ') {
            body = "\xE2\x80\xA2 " + body.substr(2);   // U+2022 bullet
        }
        std::string t;   // inline marks and links
        for (size_t k = 0; k < body.size(); ++k) {
            const char c = body[k];
            if (c == '*' || c == '`') continue;
            if (c == '[') {
                const size_t close = body.find("](", k);
                const size_t end = close == std::string::npos ? close : body.find(')', close);
                if (end != std::string::npos) { t += body.substr(k + 1, close - k - 1); k = end; continue; }
            }
            t += c;
        }
        if (t.find_first_not_of(" \t") == std::string::npos) { if (blanks++ == 0 && !out.empty()) out += "\n"; return; }
        blanks = 0;
        out += indent + t + "\n";
    };
    for (char c : md) {
        if (c == '\r') continue;
        if (c == '\n') { flush(line); line.clear(); } else line += c;
    }
    if (!line.empty()) flush(line);
    while (!out.empty() && out.back() == '\n') out.pop_back();
    if (out.size() > limit) {
        size_t cut = out.rfind('\n', limit);
        out = out.substr(0, cut == std::string::npos ? limit : cut) + "\n...";
    }
    return out;
}
bool safe_token(const std::string& s, const char* extra) {   // goes onto a command line: nothing that could break out of quotes
    if (s.empty() || s.size() > 512) return false;
    for (unsigned char ch : s) if (!(isalnum(ch) || strchr(extra, ch))) return false;
    return true;
}
std::string upd_api;   // set on the UI thread before the check starts
DWORD WINAPI update_check(void*) {
    std::string api = upd_api;
    while (!api.empty() && api.back() == '/') api.pop_back();
    std::string reply; DWORD status = 0;
    if (!http_get(widen(api + "/repos/" + update_repo + "/releases/latest"), reply, status) || status != 200) return 0;
    const std::string tag = json_text(reply, "tag_name"), zip = json_text(reply, "zipball_url");
    if (!is_newer(tag, pc_version) || !safe_token(tag, "._-") || !safe_token(zip, ":/._-?=&%")) return 0;
    if (zip.rfind(api + "/", 0) != 0 && zip.rfind("https://codeload.github.com/", 0) != 0) return 0;   // only from where we asked
    upd_title = json_text(reply, "name"); upd_notes = json_text(reply, "body"); upd_page = json_text(reply, "html_url");
    upd_zip = zip; upd_tag = tag;
    PostMessageW(wnd, wm_update, 0, 0);
    return 0;
}
void start_update() {
    const auto sys = exe_folder / "system";
    const auto script = sys / "update_game.ps1";
    if (!std::filesystem::exists(script) || !std::filesystem::exists(sys / "build.ini")) {
        if (MessageBoxW(wnd, L"This copy of the game was not installed by Setup, so it can't rebuild itself.\n\n"
                             L"Open the release page to download the update?", L"Update", MB_YESNO | MB_ICONINFORMATION) == IDYES
            && upd_page.rfind("https://", 0) == 0)
            ShellExecuteW(wnd, L"open", widen(upd_page).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    const std::wstring q = L"Update to " + widen(upd_tag) + L"?\n\n"
        L"The game closes, the new version's source is downloaded from GitHub and the game is rebuilt on this PC in "
        L"its own window, using your build folder. That takes a while. When it says Finished, start the game again.\n\n"
        L"Your saves and settings stay as they are.";
    if (MessageBoxW(wnd, q.c_str(), L"Update White Knight Chronicles II (PC)", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    std::wstring cmd = L"powershell.exe -NoProfile -ExecutionPolicy Bypass -File \"" + script.wstring() + L"\" -GameFolder \"" +
        exe_folder.wstring() + L"\" -Repo \"" + widen(update_repo) + L"\" -Tag \"" + widen(upd_tag) + L"\" -ZipUrl \"" + widen(upd_zip) + L"\"";
    STARTUPINFOW si{ sizeof si }; PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NEW_CONSOLE, nullptr, exe_folder.wstring().c_str(), &si, &pi)) {
        set_status(L"Could not start the updater.", true); return;
    }
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    finished = false; DestroyWindow(wnd);   // the game quits; the updater waits for it, then builds and installs
}

// ---- UI
void set_status(const std::wstring& t, bool error) {
    status_text = t; status_error = error; SetWindowTextW(l_status, t.c_str());
    InvalidateRect(l_status, nullptr, TRUE); UpdateWindow(l_status);
}
void layout() {
    RECT rc; GetClientRect(wnd, &rc);
    int x = S(40), w = rc.right - S(80), y = S(110), field = S(34), gap = S(12), lab = S(22);
    auto place = [&](HWND h, int hgt) { MoveWindow(h, x, y, w, hgt, TRUE); y += hgt; };
    auto label = [&](HWND h) { place(h, lab); y += S(2); };
    label(GetDlgItem(wnd, 201)); place(e_name, field); y += gap;
    label(GetDlgItem(wnd, 202)); place(e_pass, field); y += gap;
    ShowWindow(l_confirm, create_mode); ShowWindow(e_confirm, create_mode);
    ShowWindow(l_claim, create_mode); ShowWindow(e_claim, create_mode); ShowWindow(l_hint, create_mode);
    if (create_mode) {
        label(l_confirm); place(e_confirm, field); y += gap;
        label(l_claim); place(e_claim, field); place(l_hint, lab); y += gap;
    }
    place(c_remember, S(28)); y += S(4);
    ShowWindow(c_auto, !create_mode); if (!create_mode) { place(c_auto, S(28)); }   // WKC local (remember sign-in)
    y += gap;
    int bw = (w - gap) / 2;
    MoveWindow(b_signin, x, y, bw, S(42), TRUE); MoveWindow(b_toggle, x + bw + gap, y, bw, S(42), TRUE); y += S(42) + gap;
    MoveWindow(b_offline, x, y, w, S(36), TRUE); y += S(36) + gap;
    ShowWindow(l_update, update_shown); ShowWindow(b_update, update_shown); ShowWindow(b_notes, update_shown);   // WKC local (update check)
    if (update_shown) {
        place(l_update, S(26)); y += S(4);
        MoveWindow(b_update, x, y, bw, S(36), TRUE); MoveWindow(b_notes, x + bw + gap, y, bw, S(36), TRUE); y += S(36) + gap;
    }
    MoveWindow(l_status, x, y, w, S(48), TRUE); y += S(48);
    SetWindowTextW(l_mode, create_mode ? L"Create a GeoNet account" : L"Sign in to GeoNet");
    SetWindowTextW(b_signin, create_mode ? L"Create Account" : L"Sign In");
    SetWindowTextW(b_toggle, create_mode ? L"I have an account" : L"New account...");
    RECT cr{ 0, 0, rc.right, y + S(28) };
    AdjustWindowRectExForDpi(&cr, GetWindowLongW(wnd, GWL_STYLE), FALSE, 0, dpi);
    // centre in the usable area of the window's monitor (above the taskbar), every time it resizes
    MONITORINFO mi{ sizeof mi }; GetMonitorInfoW(MonitorFromWindow(wnd, MONITOR_DEFAULTTOPRIMARY), &mi);
    const int ww = cr.right - cr.left, wh = cr.bottom - cr.top;
    const int wx = mi.rcWork.left + ((mi.rcWork.right - mi.rcWork.left) - ww) / 2;
    const int spare = (int)(mi.rcWork.bottom - mi.rcWork.top) - wh;
    const int wy = mi.rcWork.top + (spare > 0 ? spare / 2 : 0);
    SetWindowPos(wnd, nullptr, wx, wy, ww, wh, SWP_NOZORDER);
    InvalidateRect(wnd, nullptr, TRUE);   // repaint the footer at its new place
}

// WKC local (remember sign-in): the remembered account's look -- dots in the password box, the cursor on Sign In
bool remembered_now() { return ini["remember"] == "1" && !ini["token"].empty() && !ini["name"].empty(); }
void set_pass(const wchar_t* t) { setting_text = true; SetWindowTextW(e_pass, t); setting_text = false; }
void show_remembered(bool focus) {
    pass_placeholder = remembered_now() && !create_mode && text_of(e_name) == ini["name"];
    set_pass(pass_placeholder ? placeholder_text : L"");
    if (pass_placeholder) {
        set_status(L"Password remembered on this PC - press Sign In (or Enter).", false);
        if (focus) SetFocus(b_signin);
    }
}
void finish_signed_in(const std::string& reply, bool remember) {
    result_name = json_str(reply, "name");
    result_entitlements = json_list(reply, "entitlements");
    result_geonet_token = json_str(reply, "geonet_token");   // only when the name already has a GeoNet home
    ini["name"] = result_name;
    ini["remember"] = remember ? "1" : "0";
    ini["auto"] = remember && SendMessageW(c_auto, BM_GETCHECK, 0, 0) == BST_CHECKED ? "1" : "0";   // WKC local (remember sign-in)
    if (remember) ini["token"] = protect(json_str(reply, "token")); else ini.erase("token");
    if (ini.find("server") == ini.end()) ini["server"] = server();
    save_ini();
    signed_in = true; finished = true;
    DestroyWindow(wnd);
}

void submit() {
    const std::string name = text_of(e_name), pass = text_of(e_pass);
    const bool remember = SendMessageW(c_remember, BM_GETCHECK, 0, 0) == BST_CHECKED;
    if (name.empty()) { set_status(L"Enter your account name.", true); return; }
    std::string body, path;
    if (create_mode) {
        if (pass != text_of(e_confirm)) { set_status(L"The two passwords don't match.", true); return; }
        path = "/launcher/register";
        body = "{\"name\":\"" + json_escape(name) + "\",\"password\":\"" + json_escape(pass) +
               "\",\"claim\":\"" + json_escape(text_of(e_claim)) + "\"}";
    } else if (pass_placeholder && !ini["token"].empty() && name == ini["name"]) {   // WKC local (remember sign-in): the dots
        path = "/launcher/resume";   // remembered sign-in
        body = "{\"name\":\"" + json_escape(name) + "\",\"token\":\"" + json_escape(unprotect(ini["token"])) + "\"}";
    } else {
        if (pass.empty()) { set_status(L"Enter your password.", true); return; }
        path = "/launcher/login";
        body = "{\"name\":\"" + json_escape(name) + "\",\"password\":\"" + json_escape(pass) + "\"}";
    }
    set_status(L"Connecting to GeoNet...", false);
    EnableWindow(b_signin, FALSE);
    std::string reply, error;
    bool reached = post(path.c_str(), body, reply, error);
    EnableWindow(b_signin, TRUE);
    if (!reached) { set_status(widen(error), true); return; }
    if (!json_ok(reply)) {
        std::string e = json_str(reply, "error");
        if (path == "/launcher/resume") {   // WKC local (remember sign-in): say why; keep the name and the tick
            ini.erase("token"); save_ini();
            pass_placeholder = false; set_pass(L""); SetFocus(e_pass);
            while (!e.empty() && (e.back() == '.' || e.back() == ' ')) e.pop_back();
            set_status(L"The remembered sign-in has ended" + (e.empty() ? std::wstring() : L" (server: \"" + widen(e) + L"\")") +
                       L". It lasts 30 days, and signing in anywhere else replaces it. Enter your password once.", true);
            return;
        }
        set_status(widen(e.empty() ? "The server refused the request." : e), true); return;
    }
    finish_signed_in(reply, remember);
}

LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_COMMAND:
        if (LOWORD(w) == id_signin) { KillTimer(h, auto_timer); submit(); }
        else if (LOWORD(w) == id_toggle) { KillTimer(h, auto_timer); create_mode = !create_mode; set_status(L"", false); layout(); show_remembered(false); SetFocus(e_name); }
        // WKC local (remember sign-in): typing a password replaces the dots; another name drops them; unticking stops the auto sign-in
        else if (LOWORD(w) == id_pass && HIWORD(w) == EN_SETFOCUS && pass_placeholder) PostMessageW(e_pass, EM_SETSEL, 0, -1);   // typing replaces the dots
        else if (LOWORD(w) == id_pass && HIWORD(w) == EN_CHANGE && !setting_text) { pass_placeholder = false; KillTimer(h, auto_timer); }
        else if (LOWORD(w) == id_name && HIWORD(w) == EN_CHANGE && !setting_text) {
            KillTimer(h, auto_timer);
            const bool was = pass_placeholder;
            if (was && text_of(e_name) != ini["name"]) { pass_placeholder = false; set_pass(L""); set_status(L"", false); }
            else if (!was && text_of(e_name) == ini["name"] && text_of(e_pass).empty()) show_remembered(false);
        }
        else if ((LOWORD(w) == id_auto || LOWORD(w) == id_remember) && HIWORD(w) == BN_CLICKED) {
            KillTimer(h, auto_timer);
            if (LOWORD(w) == id_remember && SendMessageW(c_remember, BM_GETCHECK, 0, 0) != BST_CHECKED) SendMessageW(c_auto, BM_SETCHECK, BST_UNCHECKED, 0);
            if (LOWORD(w) == id_auto && SendMessageW(c_auto, BM_GETCHECK, 0, 0) == BST_CHECKED) SendMessageW(c_remember, BM_SETCHECK, BST_CHECKED, 0);
            if (pass_placeholder) set_status(L"Password remembered on this PC - press Sign In (or Enter).", false);
        }
        else if (LOWORD(w) == id_offline) { finished = true; DestroyWindow(h); }
        else if (LOWORD(w) == id_update) { KillTimer(h, auto_timer); start_update(); }   // WKC local (update check)
        else if (LOWORD(w) == id_notes) {
            KillTimer(h, auto_timer);
            std::string n = upd_notes.empty() ? "No notes for this release." : plain_notes(upd_notes, 3000);
            MessageBoxW(h, widen(n).c_str(), (L"What's new in " + widen(upd_tag)).c_str(), MB_OK | MB_ICONINFORMATION);
        }
        else if (LOWORD(w) == IDCANCEL) { finished = false; DestroyWindow(h); }   // Esc = quit
        return 0;
    case WM_CTLCOLORSTATIC: case WM_CTLCOLORBTN: {
        HDC dc = (HDC)w; SetBkColor(dc, RGB(24, 22, 20));
        COLORREF fg = RGB(226, 218, 200);
        if ((HWND)l == l_status && status_error) fg = RGB(240, 110, 100);
        if ((HWND)l == l_hint) fg = RGB(150, 142, 128);
        if ((HWND)l == l_mode || (HWND)l == l_update) fg = RGB(212, 176, 106);   // WKC local (update check): + l_update
        SetTextColor(dc, fg); return (LRESULT)br_bg;
    }
    case WM_CTLCOLOREDIT: {
        HDC dc = (HDC)w; SetBkColor(dc, RGB(44, 40, 36)); SetTextColor(dc, RGB(240, 234, 220)); return (LRESULT)br_edit;
    }
    case WM_ERASEBKGND: { RECT rc; GetClientRect(h, &rc); FillRect((HDC)w, &rc, br_bg); return 1; }
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps);
        SetBkMode(dc, TRANSPARENT); SetTextColor(dc, RGB(240, 234, 220)); SelectObject(dc, f_title);
        RECT t{ S(40), S(24), S(600), S(70) }; DrawTextW(dc, L"White Knight Chronicles II", -1, &t, DT_LEFT | DT_SINGLELINE);
        SelectObject(dc, f_small); SetTextColor(dc, RGB(150, 142, 128));
        RECT rc; GetClientRect(h, &rc);
        std::wstring srv = L"Server: " + widen(server());
        if (*pc_version) srv += L"     Version " + widen(pc_version);   // WKC local (update check)
        RECT b{ S(40), rc.bottom - S(26), rc.right - S(40), rc.bottom - S(6) }; DrawTextW(dc, srv.c_str(), -1, &b, DT_LEFT | DT_SINGLELINE);
        EndPaint(h, &ps); return 0;
    }
    case wm_update: {   // WKC local (update check): the check thread found a newer release
        update_shown = true;
        std::wstring t = L"Update " + widen(upd_tag) + L" is available";
        if (!upd_title.empty() && upd_title != upd_tag) t += L" - " + widen(upd_title);
        SetWindowTextW(l_update, t.c_str());
        KillTimer(h, auto_timer);   // an automatic sign-in waits, so the banner is seen
        layout(); return 0;
    }
    case WM_TIMER:   // WKC local (remember sign-in): "Sign in automatically"
        if (w == auto_timer) { KillTimer(h, auto_timer); if (pass_placeholder) submit(); }
        return 0;
    case WM_CLOSE: finished = false; DestroyWindow(h); return 0;   // closing the window quits
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

HWND make(const wchar_t* cls, const wchar_t* text, DWORD style, int id, HFONT f) {
    HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, wnd, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
    SendMessageW(c, WM_SETFONT, (WPARAM)f, TRUE); return c;
}
}  // namespace

// Returns false if the player closed the window (quit); true otherwise (signed in or offline).
extern "C" bool wkc2_geonet_login(const char* exe_dir) {
    const char* mode = std::getenv("WKC2_PLAYER_MODE");
    const char* opt = std::getenv("WKC2_GEONET_LOGIN");
    const char* already = std::getenv("WKC2_GEONET");
    if (already && *already) return true;
    if (opt && *opt == '0') return true;
    if (!(opt && *opt == '1') && !(mode && *mode == '1')) return true;

    ini_path = std::filesystem::path(exe_dir) / "geonet-login.ini";
    exe_folder = std::filesystem::path(exe_dir);   // WKC local (update check)
    load_ini();
    dpi = (int)GetDpiForSystem();
    br_bg = CreateSolidBrush(RGB(24, 22, 20)); br_edit = CreateSolidBrush(RGB(44, 40, 36));
    f_body = CreateFontW(-S(17), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    f_small = CreateFontW(-S(13), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    f_title = CreateFontW(-S(28), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Georgia");

    WNDCLASSW wc{}; wc.lpfnWndProc = proc; wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW); wc.lpszClassName = L"WKC2GeoNetLogin";
    wc.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1));
    RegisterClassW(&wc);
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    const int W = S(520), H = S(560);
    wnd = CreateWindowExW(WS_EX_APPWINDOW, wc.lpszClassName, L"White Knight Chronicles II - GeoNet", style,
                          (GetSystemMetrics(SM_CXSCREEN) - W) / 2, (GetSystemMetrics(SM_CYSCREEN) - H) / 2, W, H,
                          nullptr, nullptr, wc.hInstance, nullptr);
    l_mode = make(L"STATIC", L"", SS_LEFT, 200, f_body);
    MoveWindow(l_mode, S(40), S(70), S(440), S(26), FALSE);
    make(L"STATIC", L"Account name", SS_LEFT, 201, f_body);
    e_name = make(L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, id_name, f_body);
    make(L"STATIC", L"Password", SS_LEFT, 202, f_body);
    e_pass = make(L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_PASSWORD | ES_AUTOHSCROLL, id_pass, f_body);
    l_confirm = make(L"STATIC", L"Confirm password", SS_LEFT, 203, f_body);
    e_confirm = make(L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_PASSWORD | ES_AUTOHSCROLL, id_confirm, f_body);
    l_claim = make(L"STATIC", L"Claim code (optional)", SS_LEFT, 204, f_body);
    e_claim = make(L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL | ES_UPPERCASE, id_claim, f_body);
    l_hint = make(L"STATIC", L"Only needed to take a reserved name.", SS_LEFT, 205, f_small);
    c_remember = make(L"BUTTON", L"Remember me on this PC", BS_AUTOCHECKBOX | WS_TABSTOP, id_remember, f_body);
    c_auto = make(L"BUTTON", L"Sign in automatically next time", BS_AUTOCHECKBOX | WS_TABSTOP, id_auto, f_body);   // WKC local (remember sign-in)
    b_signin = make(L"BUTTON", L"Sign In", BS_DEFPUSHBUTTON | WS_TABSTOP, id_signin, f_body);
    b_toggle = make(L"BUTTON", L"New account...", BS_PUSHBUTTON | WS_TABSTOP, id_toggle, f_body);
    b_offline = make(L"BUTTON", L"Play Offline", BS_PUSHBUTTON | WS_TABSTOP, id_offline, f_body);
    l_status = make(L"STATIC", L"", SS_LEFT, 206, f_body);
    l_update = make(L"STATIC", L"", SS_LEFT, 207, f_body);   // WKC local (update check): hidden until a newer release is found
    b_update = make(L"BUTTON", L"Update now...", BS_PUSHBUTTON | WS_TABSTOP, id_update, f_body);
    b_notes = make(L"BUTTON", L"What's new", BS_PUSHBUTTON | WS_TABSTOP, id_notes, f_body);
    SendMessageW(e_name, EM_SETLIMITTEXT, 16, 0);
    SendMessageW(e_claim, EM_SETLIMITTEXT, 20, 0);

    setting_text = true; SetWindowTextW(e_name, widen(ini["name"]).c_str()); setting_text = false;
    const bool remembered = remembered_now();
    SendMessageW(c_remember, BM_SETCHECK, ini["remember"] == "0" ? BST_UNCHECKED : BST_CHECKED, 0);
    SendMessageW(c_auto, BM_SETCHECK, ini["auto"] == "1" ? BST_CHECKED : BST_UNCHECKED, 0);   // WKC local (remember sign-in)
    layout();
    ShowWindow(wnd, SW_SHOW); SetForegroundWindow(wnd);
    if (update_check_enabled()) {   // WKC local (update check): in the background; the window never waits for it
        // where to ask: GitHub; a test server via update_api= in geonet-login.ini (player mode clears unknown WKC2_*
        // variables before this window opens) or WKC2_UPDATE_API (the standalone window tool)
        const char* api_env = std::getenv("WKC2_UPDATE_API");
        auto api_ini = ini.find("update_api");
        upd_api = api_ini != ini.end() && !api_ini->second.empty() ? api_ini->second
                : api_env && *api_env ? std::string(api_env) : std::string("https://api.github.com");
        HANDLE t = CreateThread(nullptr, 0, update_check, nullptr, 0, nullptr); if (t) CloseHandle(t);
    }
    SetFocus(ini["name"].empty() ? e_name : e_pass);
    if (remembered) {   // WKC local (remember sign-in): dots + the cursor on Sign In; "Sign in automatically" goes by itself shortly
        show_remembered(true);
        const char* no_auto = std::getenv("WKC2_GEONET_LOGIN_NOAUTO");
        if (ini["auto"] == "1" && !(no_auto && *no_auto == '1')) {
            set_status(L"Signing in automatically... (untick \"Sign in automatically\" to stop)", false);
            SetTimer(wnd, auto_timer, 1500, nullptr);
        }
    }

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(wnd, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    DeleteObject(f_body); DeleteObject(f_small); DeleteObject(f_title); DeleteObject(br_bg); DeleteObject(br_edit);
    UnregisterClassW(L"WKC2GeoNetLogin", GetModuleHandleW(nullptr));

    if (!finished) return false;
    if (!signed_in) { printf("[geonet] playing offline\n"); return true; }
    _putenv_s("WKC2_GEONET", "1");
    _putenv_s("PS3_NET_ONLINE", "1");
    _putenv_s("PS3_NP_ONLINE_ID", result_name.c_str());
    _putenv_s("WKC2_ENTITLEMENTS", result_entitlements.c_str());
    _putenv_s("WKC2_GEONET_TOKEN", result_geonet_token.c_str());   // geonet_tus.cpp rebuilds TUS slot 1 from it
    _putenv_s("PS3_NET_HOSTS", ("shirokishius.ps3.online.scea.com=" + server_host()).c_str());
    printf("[geonet] signed in as \"%s\" (%s), entitlements %s\n", result_name.c_str(), server().c_str(),
           result_entitlements.c_str());
    return true;
}
#else
extern "C" bool wkc2_geonet_login(const char*) { return true; }
#endif
