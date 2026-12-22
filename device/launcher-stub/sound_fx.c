/**
 * @file sound_fx.c
 * @brief T5.8 开机/关机/唤醒语音提示的播放引擎
 *
 * 三个开源参考项目的落地取舍：
 *  - xiaozhi-zhiban-1x：复用原厂 say_hi_wav 与 key_tones 下的 WAV 素材，
 *    不另造音效；提示音人声会被无 AEC 的 ASR
 *    误判唤醒（use_limit.c 2026-08-31 事故），故起播时写 /tmp/fx_guard
 *    供 sair 静默拦截唤醒。
 *  - zhiban-ui：照搬 mp_cli.c 的 libaudio_service_api!audio_track_* 链路
 *    （create/init/play/write_data/flush/stop/delete），PCM 分块送
 *    audio_service，与 TTS 共存；不用 tinyplay（实测直占 ALSA 阻塞）。
 *  - xiaohua-os：沿用其「boot 时 mount --bind say_hi_wav + 播 tts_hi/quit」
 *    的素材复用思路，但无需替换系统目录，直接按路径读取原厂 WAV。
 *
 * 纯整数实现，不使用浮点，适配 uClibc soft-float 交叉工具链。
 */
#include "sound_fx.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define FX_WAV_MAX  (512 * 1024)
#define FX_CHUNK    960
#define FX_GUARD    "/tmp/fx_guard"

typedef struct {
    int *channel_data[6];
    int  num_channels;
    int  num_samples;
    int  shift_bits;
    int  reserved[3];
} fx_at_write_params_t;

typedef void *(*fx_at_create_fn)(const char *);
typedef int (*fx_at_init_fn)(void *, int, int, int);
typedef int (*fx_at_handle_fn)(void *);
typedef void (*fx_at_delete_fn)(void *);
typedef int (*fx_at_write_fn)(void *, fx_at_write_params_t *);

static fx_at_create_fn s_create = NULL;
static fx_at_init_fn   s_init = NULL;
static fx_at_handle_fn s_play = NULL;
static fx_at_write_fn  s_write = NULL;
static fx_at_handle_fn s_flush = NULL;
static fx_at_handle_fn s_stop = NULL;
static fx_at_delete_fn s_delete = NULL;
static int s_api_ready = 0;

static volatile int s_busy = 0;
static volatile int s_abort = 0;
static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;

typedef struct {
    uint8_t *pcm;
    int samples;
    int sr;
    int bits;
    char path[256];
} fx_wav_t;

static uint64_t fx_mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}

static uint32_t rd32le(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t rd16le(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static void fx_guard_write(int active)
{
    /* sair 读取本文件：起播后 4.5s 内静默拦截唤醒，防提示音人声自激 */
    char buf[48];
    int n = snprintf(buf, sizeof(buf), "%d %llu\n", active,
                     (unsigned long long)fx_mono_ms());
    int fd = open(FX_GUARD, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        (void)write(fd, buf, (size_t)n);
        close(fd);
    }
}

static int fx_api_resolve(void)
{
    if (s_api_ready) return 0;
    void *h = dlopen("/usr/lib/libaudio_service_api.so", RTLD_NOW);
    if (!h) h = dlopen("libaudio_service_api.so", RTLD_NOW);
    if (!h) return -1;
    s_create = (fx_at_create_fn)dlsym(h, "audio_track_create");
    s_init   = (fx_at_init_fn)dlsym(h, "audio_track_init");
    s_play   = (fx_at_handle_fn)dlsym(h, "audio_track_play");
    s_write  = (fx_at_write_fn)dlsym(h, "audio_track_write_data");
    s_flush  = (fx_at_handle_fn)dlsym(h, "audio_track_flush");
    s_stop   = (fx_at_handle_fn)dlsym(h, "audio_track_stop");
    s_delete = (fx_at_delete_fn)dlsym(h, "audio_track_delete");
    if (!s_create || !s_init || !s_play || !s_write || !s_flush || !s_stop || !s_delete)
        return -1;
    s_api_ready = 1;
    return 0;
}

/* 解析 RIFF/WAVE PCM 单声道；16-bit 左移 16 位、32-bit 直通 */
static int fx_wav_load(const char *path, fx_wav_t *out)
{
    memset(out, 0, sizeof(*out));
    snprintf(out->path, sizeof(out->path), "%s", path);
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    uint8_t *buf = (uint8_t *)malloc(FX_WAV_MAX);
    if (!buf) { close(fd); return -1; }
    size_t len = 0;
    for (;;) {
        if (len >= FX_WAV_MAX) break;
        ssize_t n = read(fd, buf + len, FX_WAV_MAX - len);
        if (n < 0) { if (errno == EINTR) continue; break; }
        if (n == 0) break;
        len += (size_t)n;
    }
    close(fd);
    if (len < 44 || memcmp(buf, "RIFF", 4) != 0 || memcmp(buf + 8, "WAVE", 4) != 0) {
        free(buf);
        return -1;
    }
    int fmt = 0, ch = 0, sr = 0, bits = 0;
    const uint8_t *data = NULL;
    uint32_t data_len = 0;
    size_t off = 12;
    while (off + 8 <= len) {
        uint32_t csz = rd32le(buf + off + 4);
        const uint8_t *p = buf + off + 8;
        if (off + 8 + csz > len) csz = (uint32_t)(len - off - 8);
        if (memcmp(buf + off, "fmt ", 4) == 0 && csz >= 16) {
            fmt  = rd16le(p);
            ch   = rd16le(p + 2);
            sr   = (int)rd32le(p + 4);
            bits = rd16le(p + 14);
        } else if (memcmp(buf + off, "data", 4) == 0) {
            data = p;
            data_len = csz;
        }
        off += 8 + csz + (csz & 1);
    }
    if (fmt != 1 || ch != 1 || sr < 8000 || sr > 48000 || (bits != 16 && bits != 32) ||
        !data || data_len == 0) {
        free(buf);
        return -1;
    }
    int bytes = bits / 8;
    int ns = (int)(data_len / (uint32_t)bytes);
    uint8_t *pcm = (uint8_t *)malloc((size_t)ns * (size_t)bytes);
    if (!pcm) { free(buf); return -1; }
    memcpy(pcm, data, (size_t)ns * (size_t)bytes);
    free(buf);
    out->pcm = pcm;
    out->samples = ns;
    out->sr = sr;
    out->bits = bits;
    return 0;
}

static void *fx_thread(void *arg)
{
    fx_wav_t *w = (fx_wav_t *)arg;
    if (fx_api_resolve() != 0) {
        fprintf(stderr, "FX_ERR:audio_track_api\n");
        goto done;
    }
    void *h = s_create("launcher_fx");
    if (!h) { fprintf(stderr, "FX_ERR:create\n"); goto done; }
    if (s_init(h, 1, w->sr, 1) != 0) { s_delete(h); fprintf(stderr, "FX_ERR:init\n"); goto done; }
    if (s_play(h) != 0) { s_delete(h); fprintf(stderr, "FX_ERR:play\n"); goto done; }
    fprintf(stderr, "FX_OK:%s sr=%d bits=%d samples=%d\n",
            w->path, w->sr, w->bits, w->samples);

    int32_t s32[FX_CHUNK];
    int pos = 0;
    while (pos < w->samples && !s_abort) {
        int n = w->samples - pos;
        if (n > FX_CHUNK) n = FX_CHUNK;
        if (w->bits == 16) {
            const int16_t *p = (const int16_t *)(w->pcm + pos * 2);
            for (int i = 0; i < n; i++) s32[i] = (int32_t)p[i] << 16;
        } else {
            const int32_t *p = (const int32_t *)(w->pcm + pos * 4);
            for (int i = 0; i < n; i++) s32[i] = p[i];
        }
        fx_at_write_params_t param;
        memset(&param, 0, sizeof(param));
        param.channel_data[0] = s32;
        param.num_channels = 1;
        param.num_samples = n;
        param.shift_bits = 0;
        (void)s_write(h, &param);
        pos += n;
    }
    s_flush(h);
    s_stop(h);
    s_delete(h);
    fprintf(stderr, "FX_DONE:%s abort=%d\n", w->path, (int)s_abort);

done:
    free(w->pcm);
    free(w);
    pthread_mutex_lock(&s_lock);
    s_busy = 0;
    s_abort = 0;
    pthread_mutex_unlock(&s_lock);
    fx_guard_write(0); /* 播完进入 1.2s 冷却窗，防提示音尾音自激 */
    return NULL;
}

int sound_fx_play_wav(const char *path)
{
    if (!path || !path[0]) return -1;
    fx_wav_t *w = (fx_wav_t *)calloc(1, sizeof(*w));
    if (!w) return -1;
    if (fx_wav_load(path, w) != 0) { free(w); return -1; }

    pthread_mutex_lock(&s_lock);
    if (s_busy) s_abort = 1;
    /* 等上一次播放释放 audio_track，避免两路 track 混音打架（最多 2s） */
    for (int i = 0; i < 200 && s_busy; i++) usleep(10000);
    int still_busy = s_busy;
    pthread_mutex_unlock(&s_lock);
    if (still_busy) {
        /* 上一次播放未能在 2s 内结束（异常卡住）：放弃本次，不叠加 track */
        free(w->pcm);
        free(w);
        return -1;
    }

    fx_guard_write(1);
    pthread_mutex_lock(&s_lock);
    s_abort = 0;
    s_busy = 1;
    pthread_mutex_unlock(&s_lock);

    pthread_t tid;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 48 * 1024);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&tid, &attr, fx_thread, w) != 0) {
        pthread_attr_destroy(&attr);
        free(w->pcm);
        free(w);
        pthread_mutex_lock(&s_lock);
        s_busy = 0;
        pthread_mutex_unlock(&s_lock);
        fx_guard_write(0);
        return -1;
    }
    pthread_attr_destroy(&attr);
    return 0;
}

void sound_fx_stop(void)
{
    pthread_mutex_lock(&s_lock);
    if (s_busy) s_abort = 1;
    pthread_mutex_unlock(&s_lock);
}

int sound_fx_busy(void)
{
    return s_busy;
}
