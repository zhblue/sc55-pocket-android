/* eq.h — 输出级 DSP 链：10 段 EQ / 限幅 / DC 阻断 / 去加重 / 立体声宽度 / 抖动 */
#pragma once
#include <stdint.h>

#define EQ_BANDS 10

typedef struct {
    int   eq_on;
    float band_db[EQ_BANDS];
    float master_db;
    int   limiter_on;
    float lim_thr_db;     /* -12 .. 0 相对满刻度 */
    int   dc_block;
    int   deemph;         /* 1 = 开启 50us 去加重（SC-55 模拟输出级特性） */
    int   width;          /* 0..200 % 立体声宽度 */
    int   mono;
    float gain_db;        /* 耳放/前级增益补偿 */
    int   dither;         /* 0=off 1=TPDF */
    int   oversample;     /* 1 = 2x 过采样软限幅 */
} dac_cfg_t;

typedef struct eq_s eq_t;

eq_t *eq_new(int sample_rate);
void  eq_reset(eq_t *e);
void  eq_apply_cfg(eq_t *e, const dac_cfg_t *cfg);
/* 原地处理立体声 S16；返回瞬时峰值 0..32767（左右取大） */
int   eq_process(eq_t *e, int16_t *buf, int frames);
int   eq_peak(eq_t *e, int ch);
float eq_band_freq(int i);
const char *eq_preset_name(int i);
int   eq_preset_count(void);
void  eq_load_preset(dac_cfg_t *cfg, int i);