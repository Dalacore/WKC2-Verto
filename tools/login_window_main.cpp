// WKC local (remember sign-in): the GeoNet sign-in window on its own (geonet_login_win32.cpp), for checking it without starting
// the game: login_window <dir holding geonet-login.ini>. Prints the outcome (never the token or the password).
#include <cstdio>
#include <cstdlib>
#include <cstring>
extern "C" bool wkc2_geonet_login(const char* exe_dir);
int main(int argc, char** argv) {
    if (argc < 2) { std::printf("usage: wkc2_login_window <folder with geonet-login.ini>\n"); return 2; }
    _putenv_s("WKC2_GEONET_LOGIN", "1");
    const bool go = wkc2_geonet_login(argv[1]);
    const char* g = std::getenv("WKC2_GEONET"); const char* n = std::getenv("PS3_NP_ONLINE_ID");
    std::printf("result: %s, signed in: %s, name length %d\n", go ? "continue" : "quit", g && *g == '1' ? "yes" : "no (offline)", n ? (int)std::strlen(n) : 0);
    return go ? 0 : 1;
}
