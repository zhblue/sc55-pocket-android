/* audio.h — ALSA 输出线程（dlopen libasound，避免依赖 arm64 开发包） */
#pragma once
#include "eq.h"

typedef struct {
    int  ok;              /* 1 = 已在输出 */
    int  rate;            /* 实际输出采样率 */
    int  bits;            /* 24 / 16 */
    int  core_rate;       /* 核心原生采样率 */
    char dev[32];
    char err[96];
    unsigned long xrun;
    unsigned long frames;
    int  fifo;            /* 核心环形缓冲占用 % */
    int  underrun;
} audio_stat_t;

int  audio_start(eq_t *eq, dac_cfg_t *cfg, int want_rate, int want_bits);
void audio_stop(void);
void audio_pause(int on);
int  audio_paused(void);
const audio_stat_t *audio_stats(void);