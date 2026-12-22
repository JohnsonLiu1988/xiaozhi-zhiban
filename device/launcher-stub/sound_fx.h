/**
 * @file sound_fx.h
 * @brief T5.8 原生音效播放通道（经 libaudio_service_api!audio_track_* 送 PCM）
 *
 * 借鉴 zhiban-ui/mp_cli.c 的 audio_track 链路：与 sair 的 TTS 共用
 * audio_service 进程，避免 tinyplay 直占 ALSA 设备阻塞，也避免
 * music_player 通道与 TTS 抢占。
 */
#ifndef SOUND_FX_H
#define SOUND_FX_H

#ifdef __cplusplus
extern "C" {
#endif

/** 异步播放原生 WAV（PCM 16/32-bit mono, 8k~48k），返回 0=已起播 */
int sound_fx_play_wav(const char *path);

/** 打断当前播放（新事件到来时调用） */
void sound_fx_stop(void);

/** 是否正在播放 */
int sound_fx_busy(void);

#ifdef __cplusplus
}
#endif
#endif
