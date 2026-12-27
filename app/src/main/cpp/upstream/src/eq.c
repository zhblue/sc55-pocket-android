/* eq.c — 输出级 DSP 链实现 */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "eq.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static const float band_f[EQ_BANDS] = { 31.5f, 63.f, 125.f, 250.f, 500.f, 1000.f, 2000.f, 4000.f, 8000.f, 16000.f };

typedef struct { float b0, b1, b2, a1, a2, z1, z2; } bq_t;

struct eq_s {
    int rate;
    bq_t band[EQ_BANDS][2];
    bq_t deemph[2];
    float dc_x1[2], dc_y1[2];
    float gain;           /* 线性总增益 */
    float lim_thr;        /* 线性阈值 */
    int   lim_on, dc_on, de_on, os_on, dith_on, mono;
    int   on;                 /* EQ 段是否旁路（0 = 完全直通） */
    int   width;          /* 0..200 */
    float env;            /* 限幅包络 */
    float os_h[2][8];     /* 2x 过采样半带状态 */
    float os_z[2][4];
    int   peak[2];
    unsigned int rng;
    int   cfg_dirty;
};

static void bq_peaking(bq_t *q, float f0, float gain_db, float Q, int rate)
{
    float A = powf(10.f, gain_db / 40.f);
    float w0 = 2.f * (float)M_PI * f0 / (float)rate;
    float alpha = sinf(w0) / (2.f * Q);
    float cw = cosf(w0);
    float a0 = 1.f + alpha / A;
    q->b0 = (1.f + alpha * A) / a0;
    q->b1 = (-2.f * cw) / a0;
    q->b2 = (1.f - alpha * A) / a0;
    q->a1 = (-2.f * cw) / a0;
    q->a2 = (1.f - alpha / A) / a0;
}

static void bq_lowpass(bq_t *q, float f0, float Q, int rate)
{
    float w0 = 2.f * (float)M_PI * f0 / (float)rate;
    float alpha = sinf(w0) / (2.f * Q);
    float cw = cosf(w0);
    float a0 = 1.f + alpha;
    q->b0 = (1.f - cw) * 0.5f / a0;
    q->b1 = (1.f - cw) / a0;
    q->b2 = q->b0;
    q->a1 = -2.f * cw / a0;
    q->a2 = (1.f - alpha) / a0;
}

static inline float bq_run(bq_t *q, float x)
{
    float y = q->b0 * x + q->z1;
    q->z1 = q->b1 * x - q->a1 * y + q->z2;
    q->z2 = q->b2 * x - q->a2 * y;
    return y;
}

static void bq_clear(bq_t *q) { q->z1 = q->z2 = 0.f; }

eq_t *eq_new(int rate)
{
    eq_t *e = (eq_t *)calloc(1, sizeof(eq_t));
    if (!e) return NULL;
    e->rate = rate;
    e->rng = 0x1234567u;
    e->width = 100;
    e->gain = 1.f;
    e->lim_thr = 0.89f;
    e->cfg_dirty = 1;
    return e;
}

void eq_reset(eq_t *e)
{
    if (!e) return;
    for (int i = 0; i < EQ_BANDS; i++) { bq_clear(&e->band[i][0]); bq_clear(&e->band[i][1]); }
    bq_clear(&e->deemph[0]); bq_clear(&e->deemph[1]);
    e->dc_x1[0] = e->dc_x1[1] = e->dc_y1[0] = e->dc_y1[1] = 0.f;
    e->env = 0.f;
    memset(e->os_h, 0, sizeof(e->os_h));
    memset(e->os_z, 0, sizeof(e->os_z));
}

void eq_apply_cfg(eq_t *e, const dac_cfg_t *c)
{
    if (!e || !c) return;
    for (int i = 0; i < EQ_BANDS; i++)
    {
        float g = c->eq_on ? c->band_db[i] : 0.f;
        if (g > 12.f) g = 12.f;
        if (g < -12.f) g = -12.f;
        bq_peaking(&e->band[i][0], band_f[i], g, 1.4f, e->rate);
        bq_peaking(&e->band[i][1], band_f[i], g, 1.4f, e->rate);
    }
    /* 50us 去加重：一阶低通，fc = 1/(2*pi*tau) ≈ 3183Hz */
    float a = expf(-1.f / (50e-6f * (float)e->rate));
    /* 两个声道都要设系数：只设 [0] 会让右声道 bq_run 恒返回 0（系数全 0），
     * 表现为"默认左右声道不平衡 / 右声道几乎无声"。 */
    for (int ch = 0; ch < 2; ch++)
    {
        bq_t *d = &e->deemph[ch];
        d->b0 = 1.f - a; d->b1 = 0.f; d->b2 = 0.f; d->a1 = -a; d->a2 = 0.f;
    }

    e->gain = powf(10.f, (c->master_db + c->gain_db) / 20.f);
    e->lim_on = c->limiter_on;
    e->lim_thr = powf(10.f, (c->lim_thr_db > 0.f ? 0.f : c->lim_thr_db) / 20.f);
    if (e->lim_thr > 1.f) e->lim_thr = 1.f;
    if (e->lim_thr < 0.05f) e->lim_thr = 0.05f;
    e->dc_on = c->dc_block;
    e->de_on = c->deemph;
    e->os_on = c->oversample;
    e->on = c->eq_on;
    e->dith_on = c->dither;
    e->mono = c->mono;
    e->width = c->width < 0 ? 0 : (c->width > 200 ? 200 : c->width);
}

int eq_process(eq_t *e, int16_t *buf, int frames)
{
    if (!e) return 0;
    float pk[2] = { 0.f, 0.f };
    float wl = (float)e->width / 100.f;
    for (int i = 0; i < frames; i++)
    {
        float l = (float)buf[2 * i + 0] * (1.f / 32768.f);
        float r = (float)buf[2 * i + 1] * (1.f / 32768.f);

        if (e->on)
        {
            for (int b = 0; b < EQ_BANDS; b++)
            {
                l = bq_run(&e->band[b][0], l);
                r = bq_run(&e->band[b][1], r);
            }
        }
        if (e->dc_on)
        {
            float yl = l - e->dc_x1[0] + 0.9985f * e->dc_y1[0];
            float yr = r - e->dc_x1[1] + 0.9985f * e->dc_y1[1];
            e->dc_x1[0] = l; e->dc_y1[0] = yl;
            e->dc_x1[1] = r; e->dc_y1[1] = yr;
            l = yl; r = yr;
        }
        if (e->de_on)
        {
            l = bq_run(&e->deemph[0], l);
            r = bq_run(&e->deemph[1], r);
        }
        l *= e->gain;
        r *= e->gain;
        if (e->mono) { float m = 0.5f * (l + r); l = r = m; }
        else if (e->width != 100)
        {
            float m = 0.5f * (l + r);
            float s = 0.5f * (l - r) * wl;
            l = m + s; r = m - s;
        }
        /* v3.1：删掉旧版那段"伪 2x 过采样"——它在基带上跑半带低通（截止 0.25fs）
         * 再套 tanh，等效把 8kHz 以上砍掉并加软失真，是"lofi 感"的主要来源。 */
        if (e->lim_on)
        {
            float a = fabsf(l) > fabsf(r) ? fabsf(l) : fabsf(r);
            if (a > e->env) e->env += (a - e->env) * 0.35f;      /* attack */
            else e->env += (a - e->env) * 0.0016f;                /* release */
            if (e->env > e->lim_thr)
            {
                float g = e->lim_thr / e->env;
                l *= g; r *= g;
            }
        }
        if (l > 1.f) l = 1.f; else if (l < -1.f) l = -1.f;
        if (r > 1.f) r = 1.f; else if (r < -1.f) r = -1.f;

        float ol = l * 32767.f, or_ = r * 32767.f;
        if (e->dith_on)
        {
            /* TPDF 抖动（±1LSB） */
            e->rng = e->rng * 1664525u + 1013904223u;
            float d1 = (float)((e->rng >> 8) & 0xffff) / 65536.f - 0.5f;
            e->rng = e->rng * 1664525u + 1013904223u;
            float d2 = (float)((e->rng >> 8) & 0xffff) / 65536.f - 0.5f;
            ol += d1 + d2;
            or_ += d1 + d2;
        }
        buf[2 * i + 0] = (int16_t)lrintf(ol);
        buf[2 * i + 1] = (int16_t)lrintf(or_);
        if (fabsf(ol) > pk[0]) pk[0] = fabsf(ol);
        if (fabsf(or_) > pk[1]) pk[1] = fabsf(or_);
    }
    e->peak[0] = (int)pk[0];
    e->peak[1] = (int)pk[1];
    return pk[0] > pk[1] ? (int)pk[0] : (int)pk[1];
}

int eq_peak(eq_t *e, int ch) { return e ? e->peak[ch & 1] : 0; }
float eq_band_freq(int i) { return (i >= 0 && i < EQ_BANDS) ? band_f[i] : 0.f; }

static const char *preset_names[] = {
    "FLAT", "SC-55 CLASSIC", "HALL WIDE", "LIVE ROOM", "BASS BOOST", "VOCAL",
};
int eq_preset_count(void) { return (int)(sizeof(preset_names) / sizeof(preset_names[0])); }
const char *eq_preset_name(int i)
{
    if (i < 0 || i >= eq_preset_count()) return "-";
    return preset_names[i];
}

void eq_load_preset(dac_cfg_t *c, int i)
{
    static const float presets[][EQ_BANDS] = {
        { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
        { 2.0f, 2.5f, 2.0f, 1.0f, 0.f, -0.5f, 0.f, 1.0f, 1.5f, 1.0f },
        { -1.f, -1.5f, -1.f, 0.f, 1.f, 1.5f, 1.5f, 1.f, 0.5f, 0.f },
        { 0.f, 0.5f, 1.f, 1.5f, 1.f, 0.f, 0.5f, 1.f, 1.5f, 1.f },
        { 5.f, 5.f, 4.f, 2.f, 0.f, -0.5f, 0.f, 0.f, 0.f, 0.f },
        { -2.f, -1.5f, -1.f, 0.f, 2.f, 3.f, 3.f, 2.f, 0.5f, -1.f },
    };
    if (i < 0 || i >= eq_preset_count()) return;
    for (int b = 0; b < EQ_BANDS; b++) c->band_db[b] = presets[i][b];
}