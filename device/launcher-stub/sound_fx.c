/**
 * @file sound_fx.c
 * @brief T5.8 开机/关机/唤醒语音提示 —— 直接复用原厂 msg_server 音效通道
 *
 * 2026-12-22 音质根治（用户连续三次反馈「刺耳」）：
 *  之前自造 audio_track_* PCM 链路，无论 -6dB、淡入淡出还是等排空都无效，
 *  说明差异不在幅值/时序，而在我们无法完全复原的原厂音频 DSP 参数链路
 *  （采样率重采样、output_mode、soft_volume、volume_enhance、track_type 等）。
 *  原厂 libcommonui.so 播放 tts_hi_0..5.wav / quit.wav 的调用就是
 *  libmsg_server_api.so!sound_sys_tone_play(path)：经 IPC 把完整路径交给
 *  msg_server，由它按原厂已验证的参数处理采样率/重采样/音量/输出模式。
 *  本模块改为直接调用该接口，不再自行解析 WAV 或构造 PCM，彻底消除链路差异。
 *
 * 防自激：起播写 /tmp/fx_guard，sair 的 fx_guard_active() 在 4.6s 内静默
 * 拦截唤醒（沿用 xiaozhi-zhiban-1x use_limit.c 的教训）。
 *
 * 纯整数实现，不使用浮点，适配 uClibc soft-float 交叉工具链。
 */
#include "sound_fx.h"

#include <dlfcn.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define FX_GUARD "/tmp/fx_guard"

typedef int (*fx_sys_tone_fn)(const char *path);
typedef int (*fx_get_sr_fn)(void);

static fx_sys_tone_fn s_sys_tone = NULL;
static fx_get_sr_fn   s_get_sr = NULL;
static int s_api_ready = 0;

static uint64_t fx_mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}

static void fx_guard_write(int active)
{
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
    if (s_api_ready) return s_sys_tone ? 0 : -1;
    void *h = dlopen("/usr/lib/libmsg_server_api.so", RTLD_NOW);
    if (!h) h = dlopen("libmsg_server_api.so", RTLD_NOW);
    if (h) {
        s_sys_tone = (fx_sys_tone_fn)dlsym(h, "sound_sys_tone_play");
        if (s_sys_tone) s_api_ready = 1;
    }
    /* 诊断：记录 audio_service 硬件播放采样率，便于核对原厂重采样路径 */
    void *ah = dlopen("/usr/lib/libaudio_service_api.so", RTLD_NOW);
    if (!ah) ah = dlopen("libaudio_service_api.so", RTLD_NOW);
    if (ah) {
        s_get_sr = (fx_get_sr_fn)dlsym(ah, "audio_get_playback_sample_rate");
        if (s_get_sr) fprintf(stderr, "FX_PLAYBACK_SR:%d\n", s_get_sr());
    }
    return s_api_ready ? 0 : -1;
}

/** 异步播放原生 WAV（完整路径），复用原厂 msg_server 音效通道 */
int sound_fx_play_wav(const char *path)
{
    if (!path || !path[0]) return -1;
    if (fx_api_resolve() != 0) {
        fprintf(stderr, "FX_ERR:no_sound_sys_tone_play\n");
        return -1;
    }
    fx_guard_write(1);
    int rc = s_sys_tone(path);
    fprintf(stderr, "FX_SYS_TONE:%s rc=%d\n", path, rc);
    return rc < 0 ? -1 : 0;
}

/* 原厂通道为 msg_server 异步播放，无本地 PCM 线程可打断 */
void sound_fx_stop(void)
{
}

int sound_fx_busy(void)
{
    return 0;
}
