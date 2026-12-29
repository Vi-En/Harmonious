#define _GNU_SOURCE
#include "pipewire_bridge.h"

#include <pipewire/pipewire.h>
#include <spa/param/audio/raw-utils.h>
#include <spa/param/audio/raw.h>
#include <spa/pod/builder.h>
#include <spa/utils/dict.h>

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int format_code_to_spa(int code) {
    switch (code) {
    case 0:  return SPA_AUDIO_FORMAT_S16_LE;
    case 1:  return SPA_AUDIO_FORMAT_S24_LE;
    case 2:  return SPA_AUDIO_FORMAT_S24_32_LE;
    case 3:  return SPA_AUDIO_FORMAT_S32_LE;
    case 4:  return SPA_AUDIO_FORMAT_F32_LE;
    default: return SPA_AUDIO_FORMAT_F32_LE;
    }
}

static size_t format_code_bps(int code) {
    switch (code) {
    case 0:  return 2;
    case 1:  return 3;
    case 2:  return 4;
    case 3:  return 4;
    case 4:  return 4;
    default: return 4;
    }
}

static size_t next_pow2(size_t n) {
    if (n < 1024) return 1024;
    n--;
    for (size_t s = 1; s < sizeof(size_t) * 8; s <<= 1) n |= (n >> s);
    return n + 1;
}

struct HarmoniousPwHandle {
    struct pw_thread_loop* loop;
    struct pw_stream* stream;

    uint32_t sampleRate;
    uint32_t channels;
    int formatCode;
    size_t frameBytes;
    uint32_t bufferMs;

    uint8_t* ring;
    size_t ringCap;
    size_t ringMask;
    _Atomic size_t writePos;
    _Atomic size_t readPos;
    _Atomic int paused;
    _Atomic int started;
    _Atomic int closed;
    _Atomic int errorFlag;
    _Atomic uint64_t xrunCount;
};

size_t harmonious_pw_ring_align_chunk(size_t availBytes, size_t remainBytes, size_t frameBytes) {
    if (frameBytes == 0) return 0;
    size_t chunk = availBytes < remainBytes ? availBytes : remainBytes;
    return (chunk / frameBytes) * frameBytes;
}

static size_t ring_avail_read(const HarmoniousPwHandle* h) {
    size_t w = atomic_load_explicit(&h->writePos, memory_order_acquire);
    size_t r = atomic_load_explicit(&h->readPos, memory_order_relaxed);
    return w - r;
}

static size_t ring_avail_write(const HarmoniousPwHandle* h) {
    size_t w = atomic_load_explicit(&h->writePos, memory_order_relaxed);
    size_t r = atomic_load_explicit(&h->readPos, memory_order_acquire);
    return h->ringCap - (w - r);
}

static void on_process(void* userdata) {
    HarmoniousPwHandle* h = (HarmoniousPwHandle*)userdata;
    if (!h || !h->stream) return;

    struct pw_buffer* b = pw_stream_dequeue_buffer(h->stream);
    if (!b) return;

    struct spa_buffer* buf = b->buffer;
    uint8_t* dst = (uint8_t*)buf->datas[0].data;
    if (!dst) {
        pw_stream_queue_buffer(h->stream, b);
        return;
    }

    uint32_t maxBytes = buf->datas[0].maxsize;
    uint32_t stride = (uint32_t)h->frameBytes;
    if (stride == 0) stride = 4;
    if (b->requested > 0 && b->requested * stride < maxBytes) {
        maxBytes = (uint32_t)(b->requested * stride);
    }
    maxBytes = (maxBytes / stride) * stride;

    if (atomic_load_explicit(&h->paused, memory_order_relaxed)) {
        memset(dst, 0, maxBytes);
    } else {
        size_t r = atomic_load_explicit(&h->readPos, memory_order_relaxed);
        size_t w = atomic_load_explicit(&h->writePos, memory_order_acquire);
        size_t avail = w - r;
        size_t toRead = avail < maxBytes ? avail : maxBytes;
        toRead = (toRead / stride) * stride;

        if (toRead > 0) {
            size_t idx = r & h->ringMask;
            size_t first = h->ringCap - idx;
            if (first > toRead) first = toRead;
            memcpy(dst, h->ring + idx, first);
            if (toRead > first) {
                memcpy(dst + first, h->ring, toRead - first);
            }
            atomic_store_explicit(&h->readPos, r + toRead, memory_order_release);
            atomic_store_explicit(&h->started, 1, memory_order_relaxed);
        }
        if (toRead < maxBytes) {
            memset(dst + toRead, 0, maxBytes - toRead);
            if (atomic_load_explicit(&h->started, memory_order_relaxed)) {
                atomic_fetch_add_explicit(&h->xrunCount, 1, memory_order_relaxed);
            }
        }
    }

    buf->datas[0].chunk->offset = 0;
    buf->datas[0].chunk->stride = (int32_t)stride;
    buf->datas[0].chunk->size = maxBytes;
    pw_stream_queue_buffer(h->stream, b);
}

static void on_state_changed(void* userdata, enum pw_stream_state oldState,
                             enum pw_stream_state state, const char* error) {
    (void)oldState;
    (void)error;
    HarmoniousPwHandle* h = (HarmoniousPwHandle*)userdata;
    if (!h) return;
    if (state == PW_STREAM_STATE_ERROR) {
        atomic_store_explicit(&h->errorFlag, 1, memory_order_release);
    }
    if (h->loop) {
        pw_thread_loop_signal(h->loop, false);
    }
}

static const struct pw_stream_events kStreamEvents = {
    PW_VERSION_STREAM_EVENTS,
    .state_changed = on_state_changed,
    .process = on_process,
};

static void ensure_pw_init(void) {
    static _Atomic int initialized = 0;
    int expected = 0;
    if (atomic_compare_exchange_strong(&initialized, &expected, 1)) {
        pw_init(NULL, NULL);
    }
}

HarmoniousPwHandle* harmonious_pw_open(const char* targetNode,
                               uint32_t sampleRate,
                               uint32_t channels,
                               int formatCode,
                               uint32_t bufferMs,
                               uint32_t* outRate,
                               int* outFormatCode,
                               char* errBuf,
                               size_t errLen) {
    ensure_pw_init();

    if (sampleRate == 0) sampleRate = 48000;
    if (channels == 0) channels = 2;
    if (bufferMs < 20) bufferMs = 20;
    if (bufferMs > 1000) bufferMs = 1000;

    HarmoniousPwHandle* h = (HarmoniousPwHandle*)calloc(1, sizeof(HarmoniousPwHandle));
    if (!h) {
        if (errBuf && errLen > 0) snprintf(errBuf, errLen, "Out of memory");
        return NULL;
    }

    h->sampleRate = sampleRate;
    h->channels = channels;
    h->formatCode = formatCode;
    h->frameBytes = format_code_bps(formatCode) * channels;
    h->bufferMs = bufferMs;

    size_t targetRingBytes = ((size_t)sampleRate * bufferMs / 1000) * h->frameBytes * 2;
    h->ringCap = next_pow2(targetRingBytes < 65536 ? 65536 : targetRingBytes);
    h->ringMask = h->ringCap - 1;
    h->ring = (uint8_t*)calloc(1, h->ringCap);
    if (!h->ring) {
        free(h);
        if (errBuf && errLen > 0) snprintf(errBuf, errLen, "Failed to allocate PipeWire ring buffer");
        return NULL;
    }

    h->loop = pw_thread_loop_new("harmonious-pw", NULL);
    if (!h->loop) {
        free(h->ring);
        free(h);
        if (errBuf && errLen > 0) snprintf(errBuf, errLen, "PipeWire daemon unavailable");
        return NULL;
    }

    char rateStr[32];
    snprintf(rateStr, sizeof(rateStr), "1/%u", sampleRate);

    struct pw_properties* props = pw_properties_new(
        PW_KEY_MEDIA_TYPE, "Audio",
        PW_KEY_MEDIA_CATEGORY, "Playback",
        PW_KEY_MEDIA_ROLE, "Music",
        PW_KEY_APP_NAME, "Harmonious",
        PW_KEY_NODE_NAME, "Harmonious",
        PW_KEY_NODE_RATE, rateStr,
        NULL);

    if (targetNode && targetNode[0] != '\0' && strcmp(targetNode, "default") != 0) {
        pw_properties_set(props, PW_KEY_TARGET_OBJECT, targetNode);
    }

    pw_thread_loop_lock(h->loop);
    h->stream = pw_stream_new_simple(
        pw_thread_loop_get_loop(h->loop),
        "Harmonious Output",
        props,
        &kStreamEvents,
        h);

    if (!h->stream) {
        pw_thread_loop_unlock(h->loop);
        pw_thread_loop_destroy(h->loop);
        free(h->ring);
        free(h);
        if (errBuf && errLen > 0) snprintf(errBuf, errLen, "Failed to create PipeWire stream");
        return NULL;
    }

    uint8_t podBuf[1024];
    struct spa_pod_builder b = SPA_POD_BUILDER_INIT(podBuf, sizeof(podBuf));
    struct spa_audio_info_raw rawInfo;
    memset(&rawInfo, 0, sizeof(rawInfo));
    rawInfo.format = (enum spa_audio_format)format_code_to_spa(formatCode);
    rawInfo.rate = sampleRate;
    rawInfo.channels = channels;
    if (channels == 1) {
        rawInfo.position[0] = SPA_AUDIO_CHANNEL_MONO;
    } else if (channels == 2) {
        rawInfo.position[0] = SPA_AUDIO_CHANNEL_FL;
        rawInfo.position[1] = SPA_AUDIO_CHANNEL_FR;
    } else if (channels == 3) {
        rawInfo.position[0] = SPA_AUDIO_CHANNEL_FL;
        rawInfo.position[1] = SPA_AUDIO_CHANNEL_FR;
        rawInfo.position[2] = SPA_AUDIO_CHANNEL_LFE;
    } else if (channels == 4) {
        rawInfo.position[0] = SPA_AUDIO_CHANNEL_FL;
        rawInfo.position[1] = SPA_AUDIO_CHANNEL_FR;
        rawInfo.position[2] = SPA_AUDIO_CHANNEL_RL;
        rawInfo.position[3] = SPA_AUDIO_CHANNEL_RR;
    } else if (channels == 6) {
        rawInfo.position[0] = SPA_AUDIO_CHANNEL_FL;
        rawInfo.position[1] = SPA_AUDIO_CHANNEL_FR;
        rawInfo.position[2] = SPA_AUDIO_CHANNEL_FC;
        rawInfo.position[3] = SPA_AUDIO_CHANNEL_LFE;
        rawInfo.position[4] = SPA_AUDIO_CHANNEL_RL;
        rawInfo.position[5] = SPA_AUDIO_CHANNEL_RR;
    } else if (channels == 8) {
        rawInfo.position[0] = SPA_AUDIO_CHANNEL_FL;
        rawInfo.position[1] = SPA_AUDIO_CHANNEL_FR;
        rawInfo.position[2] = SPA_AUDIO_CHANNEL_FC;
        rawInfo.position[3] = SPA_AUDIO_CHANNEL_LFE;
        rawInfo.position[4] = SPA_AUDIO_CHANNEL_RL;
        rawInfo.position[5] = SPA_AUDIO_CHANNEL_RR;
        rawInfo.position[6] = SPA_AUDIO_CHANNEL_SL;
        rawInfo.position[7] = SPA_AUDIO_CHANNEL_SR;
    }

    const struct spa_pod* params[1];
    params[0] = spa_format_audio_raw_build(&b, SPA_PARAM_EnumFormat, &rawInfo);

    int res = pw_stream_connect(
        h->stream,
        PW_DIRECTION_OUTPUT,
        PW_ID_ANY,
        (enum pw_stream_flags)(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS | PW_STREAM_FLAG_RT_PROCESS),
        params, 1);

    if (res < 0) {
        pw_stream_destroy(h->stream);
        pw_thread_loop_unlock(h->loop);
        pw_thread_loop_destroy(h->loop);
        free(h->ring);
        free(h);
        if (errBuf && errLen > 0) snprintf(errBuf, errLen, "PipeWire stream connect failed (%d)", res);
        return NULL;
    }

    if (pw_thread_loop_start(h->loop) < 0) {
        pw_stream_destroy(h->stream);
        pw_thread_loop_unlock(h->loop);
        pw_thread_loop_destroy(h->loop);
        free(h->ring);
        free(h);
        if (errBuf && errLen > 0) snprintf(errBuf, errLen, "Failed to start PipeWire thread loop");
        return NULL;
    }

    pw_thread_loop_timed_wait(h->loop, 1);
    int errFlag = atomic_load_explicit(&h->errorFlag, memory_order_acquire);
    enum pw_stream_state st = pw_stream_get_state(h->stream, NULL);
    pw_thread_loop_unlock(h->loop);

    if (errFlag || st == PW_STREAM_STATE_ERROR) {
        harmonious_pw_close(h);
        if (errBuf && errLen > 0) snprintf(errBuf, errLen, "PipeWire server rejected stream or is unavailable");
        return NULL;
    }

    if (outRate) *outRate = sampleRate;
    if (outFormatCode) *outFormatCode = formatCode;
    return h;
}

size_t harmonious_pw_write(HarmoniousPwHandle* h, const void* data, size_t bytes) {
    if (!h || !data || bytes == 0 || atomic_load_explicit(&h->closed, memory_order_relaxed)) {
        return 0;
    }

    const uint8_t* src = (const uint8_t*)data;
    size_t writtenTotal = 0;
    int spinCount = 0;

    while (writtenTotal < bytes && !atomic_load_explicit(&h->closed, memory_order_relaxed)) {
        if (atomic_load_explicit(&h->errorFlag, memory_order_relaxed)) break;

        size_t avail = ring_avail_write(h);
        size_t remain = bytes - writtenTotal;
        /* Always align chunk to exact frameBytes so 24-bit S24_3LE / multi-ch frames never tear! */
        size_t chunk = harmonious_pw_ring_align_chunk(avail, remain, h->frameBytes);

        if (chunk > 0) {
            size_t w = atomic_load_explicit(&h->writePos, memory_order_relaxed);
            size_t idx = w & h->ringMask;
            size_t first = h->ringCap - idx;
            if (first > chunk) first = chunk;
            memcpy(h->ring + idx, src + writtenTotal, first);
            if (chunk > first) {
                memcpy(h->ring, src + writtenTotal + first, chunk - first);
            }
            atomic_store_explicit(&h->writePos, w + chunk, memory_order_release);
            writtenTotal += chunk;
            spinCount = 0;
        } else {
            struct timespec ts = {0, 2000000L}; /* 2 ms */
            nanosleep(&ts, NULL);
            if (++spinCount > 500) break; /* 1 s safety bailout */
        }
    }

    return writtenTotal;
}

void harmonious_pw_pause(HarmoniousPwHandle* h, int paused) {
    if (!h) return;
    atomic_store_explicit(&h->paused, paused ? 1 : 0, memory_order_release);
}

void harmonious_pw_flush(HarmoniousPwHandle* h) {
    if (!h) return;
    size_t w = atomic_load_explicit(&h->writePos, memory_order_acquire);
    w = (h->frameBytes > 0) ? ((w / h->frameBytes) * h->frameBytes) : w;
    atomic_store_explicit(&h->readPos, w, memory_order_release);
}

void harmonious_pw_drain(HarmoniousPwHandle* h) {
    if (!h) return;
    int maxWait = (int)((h->bufferMs * 2 + 400) / 4);
    if (maxWait < 250) maxWait = 250;
    int wait = 0;
    while (ring_avail_read(h) > 0 && !atomic_load_explicit(&h->closed, memory_order_relaxed) && wait < maxWait) {
        struct timespec ts = {0, 4000000L};
        nanosleep(&ts, NULL);
        ++wait;
    }
}

double harmonious_pw_latency_ms(const HarmoniousPwHandle* h) {
    if (!h || h->sampleRate == 0 || h->frameBytes == 0) return 0.0;
    size_t bytes = ring_avail_read(h);
    double ringMs = ((double)bytes / (double)h->frameBytes) * 1000.0 / (double)h->sampleRate;
    double graphMs = 0.0;
    if (h->stream && !atomic_load_explicit(&h->closed, memory_order_relaxed)) {
        struct pw_time tm;
        memset(&tm, 0, sizeof(tm));
        if (pw_stream_get_time_n(h->stream, &tm, sizeof(tm)) == 0 && tm.rate.denom > 0 && tm.delay > 0) {
            graphMs = ((double)tm.delay * (double)tm.rate.num * 1000.0) / (double)tm.rate.denom;
        }
    }
    return ringMs + graphMs;
}

uint64_t harmonious_pw_xruns(const HarmoniousPwHandle* h) {
    if (!h) return 0;
    return atomic_load_explicit(&h->xrunCount, memory_order_relaxed);
}

void harmonious_pw_close(HarmoniousPwHandle* h) {
    if (!h) return;
    atomic_store_explicit(&h->closed, 1, memory_order_release);
    if (h->loop) {
        pw_thread_loop_lock(h->loop);
        if (h->stream) {
            pw_stream_destroy(h->stream);
            h->stream = NULL;
        }
        pw_thread_loop_unlock(h->loop);
        pw_thread_loop_stop(h->loop);
        pw_thread_loop_destroy(h->loop);
        h->loop = NULL;
    }
    free(h->ring);
    h->ring = NULL;
    free(h);
}

typedef struct SinkEnumState {
    HarmoniousPwSinkInfo* out;
    int maxSinks;
    int count;
    struct pw_thread_loop* loop;
    int syncSeq;
    int done;
} SinkEnumState;

static void on_core_done(void* data, uint32_t id, int seq) {
    SinkEnumState* st = (SinkEnumState*)data;
    if (!st) return;
    if (id == PW_ID_CORE && seq == st->syncSeq) {
        st->done = 1;
        pw_thread_loop_signal(st->loop, false);
    }
}

static const struct pw_core_events kCoreEvents = {
    PW_VERSION_CORE_EVENTS,
    .done = on_core_done,
};

static void on_registry_global(void* data, uint32_t id, uint32_t perms,
                               const char* type, uint32_t version,
                               const struct spa_dict* props) {
    (void)id;
    (void)perms;
    (void)version;
    SinkEnumState* st = (SinkEnumState*)data;
    if (!st || !props || !type) return;
    if (st->count >= st->maxSinks) return;
    if (strcmp(type, PW_TYPE_INTERFACE_Node) != 0) return;

    const char* mediaClass = spa_dict_lookup(props, PW_KEY_MEDIA_CLASS);
    if (!mediaClass || strcmp(mediaClass, "Audio/Sink") != 0) return;

    const char* name = spa_dict_lookup(props, PW_KEY_NODE_NAME);
    const char* desc = spa_dict_lookup(props, PW_KEY_NODE_DESCRIPTION);
    if (!name) return;

    snprintf(st->out[st->count].id, sizeof(st->out[st->count].id), "%s", name);
    snprintf(st->out[st->count].name, sizeof(st->out[st->count].name), "%s", desc ? desc : name);
    st->count++;
}

static const struct pw_registry_events kRegistryEvents = {
    PW_VERSION_REGISTRY_EVENTS,
    .global = on_registry_global,
};

int harmonious_pw_list_sinks(HarmoniousPwSinkInfo* outSinks, int maxSinks) {
    if (!outSinks || maxSinks <= 0) return 0;
    ensure_pw_init();

    int count = 0;
    snprintf(outSinks[count].id, sizeof(outSinks[count].id), "default");
    snprintf(outSinks[count].name, sizeof(outSinks[count].name), "System Default Sink (PipeWire)");
    count++;

    if (count >= maxSinks) return count;

    struct pw_thread_loop* loop = pw_thread_loop_new("harmonious-pw-enum", NULL);
    if (!loop) return count;

    struct pw_context* ctx = pw_context_new(pw_thread_loop_get_loop(loop), NULL, 0);
    if (!ctx) {
        pw_thread_loop_destroy(loop);
        return count;
    }

    struct pw_core* core = pw_context_connect(ctx, NULL, 0);
    if (!core) {
        pw_context_destroy(ctx);
        pw_thread_loop_destroy(loop);
        return count;
    }

    SinkEnumState st;
    memset(&st, 0, sizeof(st));
    st.out = outSinks;
    st.maxSinks = maxSinks;
    st.count = count;
    st.loop = loop;

    struct pw_registry* reg = pw_core_get_registry(core, PW_VERSION_REGISTRY, 0);
    struct spa_hook listener;
    struct spa_hook coreListener;
    memset(&listener, 0, sizeof(listener));
    memset(&coreListener, 0, sizeof(coreListener));
    pw_core_add_listener(core, &coreListener, &kCoreEvents, &st);
    pw_registry_add_listener(reg, &listener, &kRegistryEvents, &st);
    st.syncSeq = pw_core_sync(core, PW_ID_CORE, 0);

    if (pw_thread_loop_start(loop) == 0) {
        pw_thread_loop_lock(loop);
        if (!st.done) {
            pw_thread_loop_timed_wait(loop, 1);
        }
        pw_thread_loop_unlock(loop);
    }

    pw_thread_loop_lock(loop);
    spa_hook_remove(&listener);
    spa_hook_remove(&coreListener);
    pw_proxy_destroy((struct pw_proxy*)reg);
    pw_core_disconnect(core);
    pw_thread_loop_unlock(loop);

    pw_thread_loop_stop(loop);
    pw_context_destroy(ctx);
    pw_thread_loop_destroy(loop);
    return st.count;
}
