/* audio_android.c — Android AAudio 输出（渲染与声卡时钟解耦）
 *
 * 旧实现：audio 线程自己「拉核心渲染 → 立即写 AAudio」。渲染一慢（复音多、
 * 被系统调度抢占、被 UI 绘制抢核），这一块音频就晚出；渲染一快又被 AAudio
 * 阻塞写限回原速 —— 听感上就是速度时快时慢、音高发飘。
 *
 * 新结构：生产者 / 消费者 + 应用层环形缓冲
 *   producer：固定 512 帧（16ms@32k）步进，先用「已渲染帧数」的媒体时间推进
 *             SMF 调度（不再受 UI 20ms 轮询影响），再让引擎渲染，送入 1 秒
 *             环形缓冲；缓冲满则睡眠，不追赶、不超前。
 *   consumer：从环形缓冲取帧 → 重采样（设备不支持 32k 时）→ 去直流 → EQ →
 *             阻塞写入 AAudio。播放节奏完全由声卡时钟决定，渲染抖动由缓冲吸收。
 *   另：seek/暂停/切歌由 smf_generation 通知，同时清空应用层缓冲与核心预渲染，
 *       避免旧音频尾巴先冒出来。
 */
#define _GNU_SOURCE
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <aaudio/AAudio.h>

#include "audio.h"
#include "core_api.h"
#include "app.h"
#include "smf.h"

extern void nuked_flush(void);

#define CHUNK 512             /* 渲染/输出块（核心帧） */
#define CORE_RATE 32000
#define NBUF 16384            /* 重采样中间缓冲（核心帧） */
#define RING_FRAMES 32768     /* 应用层环形缓冲：1.0 秒核心帧 */
#define RING_MASK (RING_FRAMES - 1)
#define PREFILL_FRAMES 8000   /* 起播预垫 250ms */

static audio_stat_t st;
static eq_t *g_eq;
static dac_cfg_t *g_cfg;
static AAudioStream *g_stream = NULL;
static pthread_t g_th;        /* 消费者：写 AAudio */
static pthread_t g_prod_th;   /* 生产者：渲染引擎 → 环形缓冲 */
static atomic_int g_run;
static atomic_int g_pause;
static int g_rate_want = CORE_RATE;
static int g_osc = CORE_RATE;
static int g_open_err = 0;

/* ---------------- 应用层环形缓冲（核心 32000Hz 帧） ---------------- */
static int16_t ring_buf[RING_FRAMES * 2];
static int ring_rd, ring_wr, ring_cnt;
static pthread_mutex_t ring_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t ring_ne = PTHREAD_COND_INITIALIZER;   /* 非空 */
static pthread_cond_t ring_nf = PTHREAD_COND_INITIALIZER;   /* 非满 */
static atomic_uint g_flush_seq = 0;

static void set_thread_prio(int prio)
{
    /* 尝试提升/降低线程优先级；无权限时静默忽略 */
    setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), prio);
}

static void ring_flush_locked(void)
{
    ring_rd = ring_wr = ring_cnt = 0;
    pthread_cond_broadcast(&ring_nf);
}

static int ring_push(const int16_t *src, int frames)
{
    pthread_mutex_lock(&ring_mu);
    while (ring_cnt + frames > RING_FRAMES && atomic_load(&g_run) && !atomic_load(&g_pause))
        pthread_cond_wait(&ring_nf, &ring_mu);
    int pushed = 0;
    if (atomic_load(&g_run) && !atomic_load(&g_pause) && ring_cnt + frames <= RING_FRAMES)
    {
        for (int done = 0; done < frames;)
        {
            int chunk = frames - done;
            int contig = RING_FRAMES - ring_wr;
            if (chunk > contig) chunk = contig;
            memcpy(&ring_buf[ring_wr * 2], &src[done * 2], (size_t)chunk * 4);
            ring_wr = (ring_wr + chunk) & RING_MASK;
            done += chunk;
        }
        ring_cnt += frames;
        pushed = frames;
        pthread_cond_broadcast(&ring_ne);
    }
    pthread_mutex_unlock(&ring_mu);
    return pushed;
}

/* 取至多 want 帧；若不足则等待最多 wait_ms（有数据即返回实际帧数） */
static int ring_pop(int16_t *dst, int want, int wait_ms)
{
    pthread_mutex_lock(&ring_mu);
    if (ring_cnt < want && wait_ms > 0 && atomic_load(&g_run) && !atomic_load(&g_pause))
    {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += (long)wait_ms * 1000000L;
        if (ts.tv_nsec >= 1000000000L) { ts.tv_sec += 1; ts.tv_nsec -= 1000000000L; }
        while (ring_cnt < want && atomic_load(&g_run) && !atomic_load(&g_pause))
        {
            if (pthread_cond_timedwait(&ring_ne, &ring_mu, &ts) != 0) break;
        }
    }
    int n = ring_cnt < want ? ring_cnt : want;
    for (int done = 0; done < n;)
    {
        int chunk = n - done;
        int contig = RING_FRAMES - ring_rd;
        if (chunk > contig) chunk = contig;
        memcpy(&dst[done * 2], &ring_buf[ring_rd * 2], (size_t)chunk * 4);
        ring_rd = (ring_rd + chunk) & RING_MASK;
        done += chunk;
    }
    ring_cnt -= n;
    if (n > 0) pthread_cond_broadcast(&ring_nf);
    pthread_mutex_unlock(&ring_mu);
    return n;
}

/* ---------------- 生产者：精确节拍渲染 ---------------- */
static void *producer_thread(void *arg)
{
    (void)arg;
    set_thread_prio(-8);
    int16_t tmp[CHUNK * 2];
    uint64_t media_frames = 0;          /* 已渲染并进入缓冲的核心帧 = 引擎媒体时间 */
    unsigned last_gen = smf_generation();
    int in_pause = 0;

    while (atomic_load(&g_run))
    {
        if (atomic_load(&g_pause))
        {
            if (!in_pause)
            {
                in_pause = 1;
                /* 暂停：丢弃已预渲染音频，恢复后不会先冒出暂停前的尾巴 */
                pthread_mutex_lock(&ring_mu);
                ring_flush_locked();
                pthread_mutex_unlock(&ring_mu);
                nuked_flush();
                atomic_fetch_add(&g_flush_seq, 1);
            }
            usleep(5000);
            continue;
        }
        in_pause = 0;

        unsigned gen = smf_generation();
        if (gen != last_gen)
        {
            last_gen = gen;
            pthread_mutex_lock(&ring_mu);
            ring_flush_locked();
            pthread_mutex_unlock(&ring_mu);
            nuked_flush();
            atomic_fetch_add(&g_flush_seq, 1);
        }

        /* 先用「引擎当前媒体时间」推进 SMF 调度，再渲染这块音频：
         * 事件与音频样本按 16ms 块严格对齐，不再受 UI 线程 20ms 轮询抖动影响。 */
        uint64_t mt = media_frames * 1000ull / CORE_RATE;
        smf_lock();
        if (g_app.cur) smf_tick(g_app.cur, mt);
        smf_unlock();

        int got = nuked_read(tmp, CHUNK);
        if (got <= 0) { usleep(1000); continue; }
        int pushed = ring_push(tmp, got);
        if (pushed < got) continue;     /* 停机/暂停时没写入，不推进媒体时间 */
        media_frames += (uint64_t)got;
    }
    return NULL;
}

/* ---------------- 消费者：重采样 + DAC 链 + AAudio ---------------- */
static int16_t nbuf[NBUF * 2];
static int nlen;
static double npos;
static int16_t holdL, holdR;
static float env = 1.0f;
static int ramp;
static int16_t out[CHUNK * 2];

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

static AAudioStream *try_open_rate(int rate)
{
    AAudioStreamBuilder *builder = NULL;
    AAudioStream *stream = NULL;
    if (AAudio_createStreamBuilder(&builder) != AAUDIO_OK || !builder) return NULL;

    AAudioStreamBuilder_setDirection(builder, AAUDIO_DIRECTION_OUTPUT);
    AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_I16);
    AAudioStreamBuilder_setChannelCount(builder, 2);
    AAudioStreamBuilder_setSampleRate(builder, rate);
#if __ANDROID_API__ >= 28
    AAudioStreamBuilder_setUsage(builder, AAUDIO_USAGE_MEDIA);
    AAudioStreamBuilder_setContentType(builder, AAUDIO_CONTENT_TYPE_MUSIC);
#endif
    AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setSharingMode(builder, AAUDIO_SHARING_MODE_EXCLUSIVE);

    aaudio_result_t r = AAudioStreamBuilder_openStream(builder, &stream);
    if (r != AAUDIO_OK || !stream)
    {
        AAudioStreamBuilder_setSharingMode(builder, AAUDIO_SHARING_MODE_SHARED);
        AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_NONE);
        r = AAudioStreamBuilder_openStream(builder, &stream);
        if (r != AAUDIO_OK) { stream = NULL; g_open_err = (int)r; }
        else g_open_err = 0;
    }
    AAudioStreamBuilder_delete(builder);
    if (stream)
    {
        /* AAudio 自身缓冲保持小（几倍 burst）：抖动由应用层 1 秒环形缓冲吸收，
         * 这样 seek/切歌/暂停的响应也更快。 */
        int32_t cap = AAudioStream_getBufferCapacityInFrames(stream);
        int32_t burst = AAudioStream_getFramesPerBurst(stream);
        int32_t want = burst > 0 ? burst * 4 : rate / 25;
        if (want > cap) want = cap;
        if (want >= 128) AAudioStream_setBufferSizeInFrames(stream, want);
        AAudioStream_requestStart(stream);
    }
    return stream;
}

/* 优先核心原生 32000 Hz 直出，设备拒绝时依次回退 48000 / 44100（含三次插值重采样） */
static AAudioStream *open_stream(int rate)
{
    const int candidates[3] = { rate, 48000, 44100 };
    for (int i = 0; i < 3; i++)
    {
        if (i > 0 && (candidates[i] == candidates[0] || candidates[i] == candidates[i - 1])) continue;
        AAudioStream *s = try_open_rate(candidates[i]);
        if (s) return s;
    }
    return NULL;
}

/* 写满 frames 帧；返回实际写入帧数，负值为 AAudio 错误码 */
static int write_frames(AAudioStream *s, const int16_t *buf, int frames)
{
    int off = 0, stalls = 0;
    while (off < frames)
    {
        aaudio_result_t w = AAudioStream_write(s, buf + (size_t)off * 2, (int32_t)(frames - off), 200000000);
        if (w > 0) { off += (int)w; stalls = 0; continue; }
        if (w == 0)
        {
            if (++stalls > 8) break;
            usleep(1000);
            continue;
        }
        return (int)w;   /* 负错误码 */
    }
    return off;
}

static void wait_prefill(void)
{
    /* 起播前等环形缓冲攒到 250ms，最多等 2 秒（引擎极慢/无 ROM 时也不卡死） */
    for (int i = 0; i < 400; i++)
    {
        pthread_mutex_lock(&ring_mu);
        int c = ring_cnt;
        pthread_mutex_unlock(&ring_mu);
        if (c >= PREFILL_FRAMES || !atomic_load(&g_run) || atomic_load(&g_pause)) break;
        usleep(5000);
    }
}

static void *audio_thread(void *arg)
{
    (void)arg;
    set_thread_prio(-16);
    int out_rate = g_osc;
    int core_rate = nuked_rate();
    if (core_rate <= 0) core_rate = CORE_RATE;
    int direct = (out_rate == core_rate);
    double step = direct ? 1.0 : (double)core_rate / (double)out_rate;
    npos = 2.0;
    nlen = 0;
    env = 0.0f;          /* 起播从静音淡入，避免第一块爆音 */
    ramp = 0;
    holdL = holdR = 0;
    unsigned seen_flush = atomic_load(&g_flush_seq);

    wait_prefill();

    while (atomic_load(&g_run))
    {
        /* seek / 暂停 / 切歌：丢弃本地重采样残留，旧音频不会先冒出来 */
        unsigned fs = atomic_load(&g_flush_seq);
        if (fs != seen_flush)
        {
            seen_flush = fs;
            nlen = 0;
            npos = 2.0;
            holdL = holdR = 0;
            env = 0.0f;
            ramp = 0;
        }

        if (atomic_load(&g_pause))
        {
            memset(out, 0, sizeof(out));
            if (g_stream) write_frames(g_stream, out, CHUNK);
            else usleep(20000);
            continue;
        }

        int under = 0;
        if (!g_stream)
        {
            g_stream = open_stream(g_rate_want);
            if (g_stream)
            {
                out_rate = AAudioStream_getSampleRate(g_stream);
                if (out_rate <= 0) out_rate = g_rate_want;
                g_osc = out_rate;
                st.rate = out_rate;
                core_rate = nuked_rate();
                if (core_rate <= 0) core_rate = CORE_RATE;
                direct = (out_rate == core_rate);
                step = direct ? 1.0 : (double)core_rate / (double)out_rate;
                if (out_rate > 0 && core_rate > out_rate) aa_init((double)core_rate, (double)out_rate * 0.45);
                else aa.b0 = 0.f;
                snprintf(st.dev, sizeof(st.dev), "AAudio:%d", out_rate);
                st.err[0] = 0;
                st.ok = 1;
                npos = 2.0;
                nlen = 0;
            }
            else
            {
                snprintf(st.err, sizeof(st.err), "AAudio open failed (%d)", g_open_err);
                st.ok = 0;
                usleep(400000);
                continue;
            }
        }

        if (direct)
        {
            int got = ring_pop(out, CHUNK, 12);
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
            if (npos > 4096.0)
            {
                int drop = (int)npos - 2;
                if (drop > nlen) drop = nlen;
                memmove(nbuf, &nbuf[drop * 2], (size_t)(nlen - drop) * 2 * sizeof(int16_t));
                nlen -= drop;
                npos -= drop;
            }
            int need = (int)(npos + step * (double)CHUNK) + 3;
            for (int tries = 0; nlen < need && tries < 4; tries++)
            {
                int want = need - nlen;
                if (want > NBUF - nlen) want = NBUF - nlen;
                if (want <= 0) break;
                int got = ring_pop(&nbuf[nlen * 2], want, 8);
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

        /* 去直流高通（~6Hz），滤掉 SC-55 DAC 空闲偏置 */
        {
            static float x1[2], y1[2];
            const float R = (core_rate > 0) ? (1.0f - (float)(2.0 * 3.14159265 * 6.0 / core_rate)) : 0.9994f;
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

        int w = write_frames(g_stream, out, CHUNK);
        if (w < 0)
        {
            st.xrun++;
            st.underrun = under;
            /* 设备切换/断连等：关闭后下一轮重开 */
            AAudioStream_close(g_stream);
            g_stream = NULL;
            st.ok = 0;
            st.err[0] = 0;
            snprintf(st.err, sizeof(st.err), "stream error %d, reopening", w);
            usleep(2000);
        }
        else
        {
            st.frames += (unsigned long)w;
        }
        st.underrun = under;
        pthread_mutex_lock(&ring_mu);
        st.fifo = (int)((long)ring_cnt * 100 / RING_FRAMES);
        pthread_mutex_unlock(&ring_mu);
    }
    return NULL;
}

int audio_start(eq_t *eq, dac_cfg_t *cfg, int want_rate, int want_bits)
{
    (void)want_bits;
    if (atomic_load(&g_run)) return st.ok;
    memset(&st, 0, sizeof(st));
    g_eq = eq;
    g_cfg = cfg;
    g_rate_want = want_rate > 0 ? want_rate : nuked_rate();
    if (g_rate_want <= 0) g_rate_want = CORE_RATE;
    g_osc = g_rate_want;
    st.rate = g_rate_want;
    st.bits = 16;
    st.core_rate = nuked_rate();
    if (st.core_rate <= 0) st.core_rate = CORE_RATE;
    strcpy(st.dev, "AAudio");

    if (g_osc > 0 && st.core_rate > g_osc) aa_init((double)st.core_rate, (double)g_osc * 0.45);
    else aa.b0 = 0.f;

    npos = 2.0; nlen = 0; env = 0.0f; ramp = 0; holdL = holdR = 0;
    pthread_mutex_lock(&ring_mu);
    ring_flush_locked();
    ring_rd = ring_wr = ring_cnt = 0;
    pthread_mutex_unlock(&ring_mu);
    atomic_store(&g_flush_seq, 0);

    atomic_store(&g_pause, 0);
    atomic_store(&g_run, 1);
    if (pthread_create(&g_prod_th, NULL, producer_thread, NULL) != 0)
    {
        atomic_store(&g_run, 0);
        snprintf(st.err, sizeof(st.err), "pthread_create failed");
        return 0;
    }
    if (pthread_create(&g_th, NULL, audio_thread, NULL) != 0)
    {
        atomic_store(&g_run, 0);
        pthread_mutex_lock(&ring_mu);
        pthread_cond_broadcast(&ring_ne);
        pthread_cond_broadcast(&ring_nf);
        pthread_mutex_unlock(&ring_mu);
        pthread_join(g_prod_th, NULL);
        snprintf(st.err, sizeof(st.err), "pthread_create failed");
        return 0;
    }
    return 1;
}

void audio_stop(void)
{
    if (!atomic_exchange(&g_run, 0)) return;
    pthread_mutex_lock(&ring_mu);
    pthread_cond_broadcast(&ring_ne);
    pthread_cond_broadcast(&ring_nf);
    pthread_mutex_unlock(&ring_mu);
    pthread_join(g_prod_th, NULL);
    pthread_join(g_th, NULL);
    if (g_stream)
    {
        AAudioStream_requestStop(g_stream);
        AAudioStream_close(g_stream);
        g_stream = NULL;
    }
    atomic_store(&g_pause, 0);
    st.ok = 0;
}

void audio_pause(int on)
{
    atomic_store(&g_pause, on ? 1 : 0);
    pthread_mutex_lock(&ring_mu);
    pthread_cond_broadcast(&ring_ne);
    pthread_cond_broadcast(&ring_nf);
    pthread_mutex_unlock(&ring_mu);
}
int audio_paused(void) { return atomic_load(&g_pause); }
const audio_stat_t *audio_stats(void) { return &st; }
int audio_xrun_count(void) { return (int)st.xrun; }
int audio_out_rate(void) { return st.rate; }
int audio_out_bits(void) { return st.bits; }
