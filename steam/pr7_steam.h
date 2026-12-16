#pragma once
#include <stdint.h>
#ifdef _WIN32
#ifdef PR7_BUILD
#define P7 __declspec(dllexport)
#else
#define P7 __declspec(dllimport)
#endif
#else
#define P7 __attribute__((visibility("default")))
#endif
#ifdef __cplusplus
extern "C" {
#endif
enum P7Profile {
    P7_DEMO_CLIENT = 0, P7_DEMO_SERVER = 1, P7_STRATEGY_CLIENT = 2, P7_STRATEGY_SERVER = 3
};
P7 int p7_init(int profile, const char* project, const char* build, const char* token);
P7 void p7_shutdown(void);
P7 void p7_pump(void);
// 0 Idle, 1 Searching, 2 Results, 3 Joining, 4 Connected, 5 Error, 6 Published.
P7 int p7_state(void);
P7 int p7_search(void);
P7 int p7_search_lan(void);
P7 int p7_search_favorites(void);
// UTF-8 search summary; search_log consumes one queued line (0 means empty).
P7 int p7_search_summary(char* out, int cap);
P7 int p7_search_log(char* out, int cap);
P7 int p7_count(void);
P7 int p7_row(int index, char* out, int cap);
P7 int p7_join(int index);
P7 void p7_leave(void);
P7 int p7_send(uint32_t peer, const uint8_t* data, int size);
P7 int p7_recv(uint32_t* peer, uint8_t* out, int cap);
P7 int p7_closed(uint32_t* peer);
P7 void p7_drop(uint32_t peer);
P7 void p7_players(int count);
P7 int p7_details(uint32_t peer, char* out, int cap);
P7 int p7_error(char* out, int cap);
#ifdef __cplusplus
}
#endif
