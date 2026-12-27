/* audio.c — ALSA 输出线程
 *
 * 设计要点（1.2.x 音频链路重构）：
 *  1) 优先原生输出：ES8389 支持 8k–96k，SC-55 核心是 64000Hz，
 *     直接 64000 出到 hw → 完全跳过重采样（旧版 64000→48000 的插值/滤波
 *     就是“音色发糊、发毛刺”的来源）。只有设备拒绝原生率时才降级重采样。
 *  2) 每块 512 帧、ALSA 缓冲 200ms：把调度抖动吸收掉，避免小块频繁欠载。
 *  3) 欠载不再插零：保持最后一个样本 + 指数淡出，恢复时 64 帧淡入。
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <pthread.h>
#include <unistd.h>
#include <dlfcn.h>

#include "audio.h"
#include "core_api.h"

typedef struct snd_pcm snd_pcm_t;
typedef long snd_pcm_sframes_t;
typedef struct snd_pcm_hw_params snd_pcm_hw_params_t;

#define FMT_S16_LE  2
#define FMT_S24_3LE 32
#define FMT_S32_LE  10

#define CHUNK 512

static struct {
    void *lib;
    int (*pcm_open)(snd_pcm_t **, const char *, int, int);
    int (*pcm_set_params)(snd_pcm_t *, int, int, unsigned, unsigned, int, unsigned);
    snd_pcm_sframes_t (*pcm_writei)(snd_pcm_t *, const void *, unsigned long);
    int (*pcm_recover)(snd_pcm_t *, int, int);
    int (*pcm_drain)(snd_pcm_t *);
    int (*pcm_close)(snd_pcm_t *);
    int (*pcm_prepare)(snd_pcm_t *);
    const char *(*strerror)(int);
} A;

static audio_stat_t st;
static eq_t *g_eq;
static dac_cfg_t *g_cfg;
static snd_pcm_t *g_pcm;
static pthread_t g_th;
static volatile int g_run, g_pause;
static int g_rate_want = 64000, g_bits_want = 24;
static int g_osc = 64000;

/* 重采样中间缓冲（仅降级路径使用） */
#define NBUF 16384
static int16_t nbuf[NBUF * 2];
static int nlen;
static double npos;
static int16_t holdL, holdR;
static float env = 1.0f;
static int ramp;

static int16_t out[CHUNK * 2];
static unsigned char pcm24[CHUNK * 6];
static int32_t pcm32[CHUNK * 2];

/* 抗混叠低通（RBJ 2 阶 Butterworth），只在实际降采样时启用 */
static struct { float b0, b1, b2, a1, a2; float x1[2], x2[2], y1[2], y2[2]; } aa;

static void aa_init(double fs, double fc)
{
    double w0 = 2.0 * 3.14159265358979323846 * fc / fs;
    double cw = cos(w0), sw = sin(w0);
    double q = 0.7071067811865476;
    double alpha = sw / (2.0 * q);
    double b0 = (1.0 - cw) / 2.0, b1 = 1.0 - cw, b2 = (1.0 - cw) / 2.0;
    double a0 = 1.0 + alpha, a1 = -2.0 * cw, a2 = 1.0 - alpha;
    aa.b0 = (float)(b0 / a0); aa.b1 = (float)(b1 / a0); aa.b2 = (float)(b2 / a0);
    aa.a1 = (float)(a1 / a0); aa.a2 = (float)(a2 / a0);
    for (int c = 0; c < 2; c++) { aa.x1[c] = aa.x2[c] = aa.y1[c] = aa.y2[c] = 0.f; }
}

static void aa_run(int16_t *buf, int frames)
{
    for (int i = 0; i < frames; i++)
    {
        for (int c = 0; c < 2; c++)
        {
            float x = (float)buf[i * 2 + c];
            float y = aa.b0 * x + aa.b1 * aa.x1[c] + aa.b2 * aa.x2[c]
                      - aa.a1 * aa.y1[c] - aa.a2 * aa.y2[c];
            aa.x2[c] = aa.x1[c]; aa.x1[c] = x;
            aa.y2[c] = aa.y1[c]; aa.y1[c] = y;
            int32_t o = (int32_t)y;
            buf[i * 2 + c] = (int16_t)(o > 32767 ? 32767 : (o < -32768 ? -32768 : o));
        }
    }
}

/* 欠载兜底：保持最后一个样本并淡出，绝不插硬零（那是爆音来源） */
static void fill_fade(int from, int to)
{
    for (int i = from; i < to; i++)
    {
        env *= 0.9990f;
        if (env < 0.0005f) env = 0.0f;
        out[2 * i]     = (int16_t)((float)holdL * env);
        out[2 * i + 1] = (int16_t)((float)holdR * env);
    }
}

static void *audio_thread(void *arg)
{
    (void)arg;
    int out_rate = g_osc;
    int core_rate = nuked_rate();
    int direct = (out_rate == core_rate);
    double step = direct ? 1.0 : (double)core_rate / (double)out_rate;
    npos = 2.0;
    nlen = 0;

    while (g_run)
    {
        if (g_pause) { usleep(20000); continue; }

        int under = 0;

        if (direct)
        {
            /* 原生率：直接从核心环形缓冲取 CHUNK 帧，零重采样 */
            int got = nuked_read(out, CHUNK);
            if (got < 0) got = 0;
            if (got < CHUNK)
            {
                under = 1;
                st.xrun++;
                if (got > 0) { holdL = out[2 * (got - 1)]; holdR = out[2 * (got - 1) + 1]; }
                fill_fade(got, CHUNK);
                ramp = 0;
            }
            else
            {
                if (ramp < 64)
                {
                    for (int i = 0; i < CHUNK; i++)
                    {
                        if (ramp < 64) { env += 0.0156f; ramp++; if (env > 1.f) env = 1.f; }
                        out[2 * i]     = (int16_t)((float)out[2 * i] * env);
                        out[2 * i + 1] = (int16_t)((float)out[2 * i + 1] * env);
                    }
                }
                holdL = out[2 * (CHUNK - 1)];
                holdR = out[2 * (CHUNK - 1) + 1];
            }
        }
        else
        {
            /* 降级路径：三次插值重采样 */
            if (npos > 4096.0)
            {
                int drop = (int)npos - 2;
                if (drop > nlen) drop = nlen;
                memmove(nbuf, &nbuf[drop * 2], (size_t)(nlen - drop) * 2 * sizeof(int16_t));
                nlen -= drop;
                npos -= drop;
            }

            int need = (int)(npos + step * (double)CHUNK) + 3;
            while (nlen < need)
            {
                int want = need - nlen;
                if (want > NBUF - nlen) want = NBUF - nlen;
                if (want <= 0) break;
                int got = nuked_read(&nbuf[nlen * 2], want);
                if (got <= 0) break;
                if (aa.b0 > 0.f) aa_run(&nbuf[nlen * 2], got);
                nlen += got;
            }

            if (nlen < need)
            {
                under = 1;
                st.xrun++;
                fill_fade(0, CHUNK);
                ramp = 0;
            }
            else
            {
                for (int i = 0; i < CHUNK; i++)
                {
                    int idx = (int)npos;
                    if (idx < 1) idx = 1;
                    if (idx + 2 >= nlen) idx = nlen - 3;
                    if (idx < 1) { out[2 * i] = holdL; out[2 * i + 1] = holdR; npos += step; continue; }
                    float t = (float)(npos - (double)idx);
                    for (int ch = 0; ch < 2; ch++)
                    {
                        float y0 = nbuf[(idx - 1) * 2 + ch];
                        float y1 = nbuf[idx * 2 + ch];
                        float y2 = nbuf[(idx + 1) * 2 + ch];
                        float y3 = nbuf[(idx + 2) * 2 + ch];
                        float a = -0.5f * y0 + 1.5f * y1 - 1.5f * y2 + 0.5f * y3;
                        float b = y0 - 2.5f * y1 + 2.f * y2 - 0.5f * y3;
                        float c = -0.5f * y0 + 0.5f * y2;
                        float v = ((a * t + b) * t + c) * t + y1;
                        out[2 * i + ch] = (int16_t)(v > 32767.f ? 32767.f : (v < -32768.f ? -32768.f : v));
                    }
                    npos += step;
                }
                if (ramp < 64)
                {
                    for (int i = 0; i < CHUNK; i++)
                    {
                        if (ramp < 64) { env += 0.0156f; ramp++; if (env > 1.f) env = 1.f; }
                        out[2 * i]     = (int16_t)((float)out[2 * i] * env);
                        out[2 * i + 1] = (int16_t)((float)out[2 * i + 1] * env);
                    }
                }
                holdL = out[2 * (CHUNK - 1)];
                holdR = out[2 * (CHUNK - 1) + 1];
            }
        }

        /* DAC 链：去直流高通（~6Hz），滤掉 SC-55 DAC 空闲的 +512LSB 偏置 */
        {
            static float x1[2], y1[2];
            const float R = 0.99949f;   /* 64000Hz 下约 6Hz */
            for (int i = 0; i < CHUNK; i++)
            {
                for (int ch = 0; ch < 2; ch++)
                {
                    float x = (float)out[2 * i + ch];
                    float y = x - x1[ch] + R * y1[ch];
                    x1[ch] = x;
                    y1[ch] = y;
                    int32_t o = (int32_t)y;
                    out[2 * i + ch] = (int16_t)(o > 32767 ? 32767 : (o < -32768 ? -32768 : o));
                }
            }
        }

        if (g_eq) eq_process(g_eq, out, CHUNK);

        const void *p;
        if (g_bits_want == 24)
        {
            for (int i = 0; i < CHUNK * 2; i++)
            {
                int32_t s = (int32_t)out[i] << 8;   /* 16 -> 24 bit */
                pcm24[i * 3 + 0] = (unsigned char)(s & 0xff);
                pcm24[i * 3 + 1] = (unsigned char)((s >> 8) & 0xff);
                pcm24[i * 3 + 2] = (unsigned char)((s >> 16) & 0xff);
            }
            p = pcm24;
        }
        else if (g_bits_want == 32)
        {
            for (int i = 0; i < CHUNK * 2; i++) pcm32[i] = (int32_t)out[i] << 16;  /* 16 -> 32 bit */
            p = pcm32;
        }
        else p = out;

        if (g_pcm && A.pcm_writei)
        {
            snd_pcm_sframes_t w = A.pcm_writei(g_pcm, p, (unsigned long)CHUNK);
            if (w < 0)
            {
                st.xrun++;
                st.underrun = under;
                if (A.pcm_recover) A.pcm_recover(g_pcm, (int)w, 1);
                usleep(2000);
            }
            else st.frames += (unsigned long)w;
        }
        else
        {
            usleep((useconds_t)((long)CHUNK * 1000000L / out_rate));
        }
        st.underrun = under;
        st.fifo = nuked_fifo();
    }
    return NULL;
}

/* 依次尝试：请求率 → 48000 → 44100 */
static int open_device(int want_rate)
{
    static const char *devs[] = {
        "hw:CARD=ES8389Audio,DEV=0",
        "hw:1,0",
        "plughw:CARD=ES8389Audio,DEV=0",
        "plughw:1,0",
        "default",
        "pulse",
        "plughw:0,0",
        NULL
    };
    static const int rates[] = { 0, 48000, 44100 };   /* 0 = 请求率 */
    const char *envDev = getenv("SC55_ALSA_DEV");

    for (int attempt = 0; attempt < 3; attempt++)
    {
        for (int di = 0; !g_pcm; di++)
        {
            const char *dev = envDev ? (di == 0 ? envDev : NULL) : devs[di];
            if (!dev) break;
            for (int ri = 0; ri < 3; ri++)
            {
                int rate = rates[ri] ? rates[ri] : want_rate;
                if (ri && rate == want_rate) continue;
                if (A.pcm_open(&g_pcm, dev, 0 /*PLAYBACK*/, 0) < 0)
                {
                    g_pcm = NULL;
                    snprintf(st.err, sizeof(st.err), "open(%s) 失败", dev);
                    break;   /* 设备打不开，换下一个设备 */
                }
                /* ES8389 这类 codec 常只吃 S32_LE，按 prefer → 32 → 24 → 16 依次试 */
                int ok = 0;
                const int prefer = g_bits_want;
                const int order[4] = { prefer, 32, 24, 16 };
                for (int bi = 0; bi < 4 && !ok; bi++)
                {
                    const int bits = order[bi];
                    if (bi > 0 && bits == prefer) continue;
                    if (bits == 32)
                    {
                        if (A.pcm_set_params(g_pcm, FMT_S32_LE, 4, 2, (unsigned)rate, 1, 200000) >= 0)
                        { ok = 1; g_bits_want = 32; st.bits = 32; }
                    }
                    else if (bits == 24)
                    {
                        if (A.pcm_set_params(g_pcm, FMT_S24_3LE, 3, 2, (unsigned)rate, 1, 200000) >= 0)
                        { ok = 1; g_bits_want = 24; st.bits = 24; }
                    }
                    else if (A.pcm_set_params(g_pcm, FMT_S16_LE, 2, 2, (unsigned)rate, 1, 200000) >= 0)
                    { ok = 1; g_bits_want = 16; st.bits = 16; }
                }
                if (ok)
                {
                    g_osc = rate;
                    st.rate = rate;
                    snprintf(st.dev, sizeof(st.dev), "%s", dev);
                    fprintf(stderr, "[audio] dev=%s rate=%d bits=%d\n", dev, rate, st.bits);
                    return 1;
                }
                A.pcm_close(g_pcm);
                g_pcm = NULL;
            }
        }
        if (!g_pcm)
        {
            snprintf(st.err, sizeof(st.err), "无可用输出设备");
            if (getenv("SC55_AUDIODBG")) fprintf(stderr, "[audio] attempt %d\n", attempt + 1);
            usleep(400000);
        }
    }
    return 0;
}

int audio_start(eq_t *eq, dac_cfg_t *cfg, int want_rate, int want_bits)
{
    memset(&st, 0, sizeof(st));
    g_eq = eq;
    g_cfg = cfg;
    g_rate_want = want_rate > 0 ? want_rate : nuked_rate();
    g_bits_want = want_bits > 0 ? want_bits : 24;
    g_osc = g_rate_want;
    st.rate = g_rate_want;
    st.bits = g_bits_want;
    st.core_rate = nuked_rate();
    strcpy(st.dev, "default");

    A.lib = dlopen("libasound.so.2", RTLD_NOW);
    if (!A.lib) A.lib = dlopen("libasound.so", RTLD_NOW);
    if (A.lib)
    {
        A.pcm_open = (int (*)(snd_pcm_t **, const char *, int, int))dlsym(A.lib, "snd_pcm_open");
        A.pcm_set_params = (int (*)(snd_pcm_t *, int, int, unsigned, unsigned, int, unsigned))dlsym(A.lib, "snd_pcm_set_params");
        A.pcm_writei = (snd_pcm_sframes_t (*)(snd_pcm_t *, const void *, unsigned long))dlsym(A.lib, "snd_pcm_writei");
        A.pcm_recover = (int (*)(snd_pcm_t *, int, int))dlsym(A.lib, "snd_pcm_recover");
        A.pcm_drain = (int (*)(snd_pcm_t *))dlsym(A.lib, "snd_pcm_drain");
        A.pcm_close = (int (*)(snd_pcm_t *))dlsym(A.lib, "snd_pcm_close");
        A.pcm_prepare = (int (*)(snd_pcm_t *))dlsym(A.lib, "snd_pcm_prepare");
        A.strerror = (const char *(*)(int))dlsym(A.lib, "snd_strerror");
    }

    if (A.lib && A.pcm_open && A.pcm_set_params) open_device(g_rate_want);
    else snprintf(st.err, sizeof(st.err), "未找到 libasound.so.2");

    /* 只有真的降采样才限带：截止取输出率的 0.45 倍；原生率直通就不滤波 */
    if (g_osc > 0 && st.core_rate > g_osc) aa_init((double)st.core_rate, (double)g_osc * 0.45);
    else aa.b0 = 0.f;

    st.ok = g_pcm != NULL;

    /* 起播前垫起 ~300ms，避免开机就欠载 */
    if (g_pcm)
    {
        extern int nuked_avail(void);
        int want = st.core_rate / 3;
        for (int i = 0; i < 1500; i++)
        {
            if (nuked_avail() >= want) break;
            usleep(1000);
        }
    }

    g_run = 1;
    g_pause = 0;
    if (pthread_create(&g_th, NULL, audio_thread, NULL) != 0) { g_run = 0; return 0; }
    return st.ok;
}

void audio_stop(void)
{
    if (!g_run) return;
    g_run = 0;
    pthread_join(g_th, NULL);
    if (g_pcm && A.pcm_drain) A.pcm_drain(g_pcm);
    if (g_pcm && A.pcm_close) A.pcm_close(g_pcm);
    g_pcm = NULL;
}

void audio_pause(int on) { g_pause = on; }
int audio_paused(void) { return g_pause; }
const audio_stat_t *audio_stats(void) { return &st; }
int audio_xrun_count(void) { return (int)st.xrun; }
int audio_out_rate(void) { return st.rate; }
int audio_out_bits(void) { return st.bits; }