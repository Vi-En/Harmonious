#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct HarmoniousPwHandle HarmoniousPwHandle;

typedef struct HarmoniousPwSinkInfo {
    char id[128];
    char name[256];
} HarmoniousPwSinkInfo;

/* formatCode: 0 = S16LE, 1 = S24_3LE, 2 = S24LE, 3 = S32LE, 4 = F32 */
HarmoniousPwHandle* harmonious_pw_open(const char* targetNode,
                               uint32_t sampleRate,
                               uint32_t channels,
                               int formatCode,
                               uint32_t bufferMs,
                               uint32_t* outRate,
                               int* outFormatCode,
                               char* errBuf,
                               size_t errLen);

size_t harmonious_pw_write(HarmoniousPwHandle* h, const void* data, size_t bytes);
void harmonious_pw_pause(HarmoniousPwHandle* h, int paused);
void harmonious_pw_flush(HarmoniousPwHandle* h);
void harmonious_pw_drain(HarmoniousPwHandle* h);
double harmonious_pw_latency_ms(const HarmoniousPwHandle* h);
uint64_t harmonious_pw_xruns(const HarmoniousPwHandle* h);
size_t harmonious_pw_ring_align_chunk(size_t availBytes, size_t remainBytes, size_t frameBytes);
void harmonious_pw_close(HarmoniousPwHandle* h);

int harmonious_pw_list_sinks(HarmoniousPwSinkInfo* outSinks, int maxSinks);

#ifdef __cplusplus
}
#endif
