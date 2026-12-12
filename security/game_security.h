#pragma once

#include <stdint.h>

#ifdef _WIN32
#ifdef GAME_SECURITY_BUILD
#define SG_API __declspec(dllexport)
#else
#define SG_API __declspec(dllimport)
#endif
#else
#define SG_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

SG_API void* sg_create(
    int server,
    const uint8_t* identity32);

SG_API void sg_destroy(void* ctx);

SG_API int sg_keygen(
    uint8_t* private32,
    uint8_t* public32);

SG_API int sg_ready(void* ctx);

SG_API int sg_retry(
    void* ctx,
    uint8_t* out,
    int capacity);

// action:
// 0 — ничего;
// 1 — отправить out по сети;
// 2 — передать out игровой логике.
//
// Отрицательный результат означает ошибку или отклонённый пакет.
// Исключения не пересекают границу C ABI.
SG_API int sg_input(
    void* ctx,
    const uint8_t* data,
    int size,
    uint8_t* out,
    int capacity,
    int* action);

SG_API int sg_seal(
    void* ctx,
    const uint8_t* data,
    int size,
    uint8_t* out,
    int capacity);

#ifdef __cplusplus
}
#endif