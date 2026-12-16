#include "steam/pr7_steam.h"
#include <cstring>
namespace {
int Error(char* out, int cap) {
    const char* text = "Steam support was not built; configure PR7_WITH_STEAM=ON and STEAM_SDK_ROOT";
    auto n = std::strlen(text);
    if (!out || cap <= static_cast<int>(n)) return -1;
    std::memcpy(out, text, n + 1); return static_cast<int>(n);
}
}
extern "C" {
int p7_init(int, const char*, const char*, const char*) { return -1; }
void p7_shutdown() {}
void p7_pump() {}
int p7_state() { return 5; }
int p7_error(char* out, int cap) { return Error(out, cap); }
int p7_search() { return -1; }
int p7_search_lan() { return -1; }
int p7_search_favorites() { return -1; }
int p7_search_summary(char* out, int cap) { return Error(out, cap); }
int p7_search_log(char*, int) { return 0; }
int p7_count() { return 0; }
int p7_row(int, char*, int) { return -1; }
int p7_join(int) { return -1; }
void p7_leave() {}
int p7_send(uint32_t, const uint8_t*, int) { return -1; }
int p7_recv(uint32_t*, uint8_t*, int) { return -1; }
int p7_closed(uint32_t*) { return 0; }
void p7_drop(uint32_t) {}
void p7_players(int) {}
int p7_details(uint32_t, char*, int) { return -1; }
}
