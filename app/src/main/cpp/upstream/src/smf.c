/* smf.c — SMF 0/1 解析 + 调度
 *
 * 1.4.1 重写要点（回放音质 / GS 标准）：
 *   - 事件先按 **绝对 tick** 记录，解析完成后用**全局 tempo map** 统一换算成 ms。
 *     以前每个 track 用自己的 usq（默认 500000=120BPM）换算，格式 1 文件里 tempo
 *     只写在 track 0，其余轨按 120BPM 走 → 各声部互相错位（听起来乱、抢拍、卡）。
 *   - 排序改为 (tick, 解析序号) 全序，同一 tick 的事件严格按文件原顺序发出。
 *     以前 qsort 只比 time、相等即返回 0（不稳定），会把 Program Change/Bank Select
 *     排到 Note On 之后 → 音色错、声部听起来"缺"。
 *   - SysEx 上限从 8 字节提到 512 字节，并支持 F0…F7 多包拼接。
 *     以前 push() 里 `len > 8` 直接丢弃 → 文件里的 GS Reset / GS 参数 / 音色表
 *     (Bulk Dump) 全被丢掉，只剩我们自己发的复位，等于"没有按 GS 标准回放"。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <stdatomic.h>
#include "smf.h"
#include "core_api.h"

/* 音频生产线程会按精确帧时间调用 smf_tick，UI 线程同时可能 pause/seek/切歌。
 * 用一把递归全局锁保护 smf 状态，避免半状态读写导致快进/卡拍。
 * smf_generation 在改变播放时间轴的操作（play/pause/stop/seek）时递增，
 * 音频流水线据此丢弃已经预渲染的旧音频。 */
static pthread_mutex_t g_smf_mu;
static pthread_once_t g_smf_once = PTHREAD_ONCE_INIT;
static atomic_uint g_smf_gen;

static void smf_mu_init(void)
{
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&g_smf_mu, &a);
    pthread_mutexattr_destroy(&a);
}
void smf_lock(void) { pthread_once(&g_smf_once, smf_mu_init); pthread_mutex_lock(&g_smf_mu); }
void smf_unlock(void) { pthread_mutex_unlock(&g_smf_mu); }
unsigned smf_generation(void) { return atomic_load(&g_smf_gen); }
static void smf_bump_generation(void) { atomic_fetch_add(&g_smf_gen, 1); }

#define SMF_LOCK()   do { smf_lock(); } while (0)
#define SMF_UNLOCK() do { smf_unlock(); } while (0)

#define SMF_MAX_MSG   512      /* 单条消息最大字节（SysEx 拼包上限） */

typedef struct {
    uint32_t t_ms;
    uint32_t off;      /* 在 arena 中的偏移 */
    uint32_t seq;      /* 解析顺序，用于同 tick 稳定排序 */
    uint16_t len;
    int16_t  ch;       /* -1 = 无通道 */
} ev_t;

typedef struct { uint32_t tick; uint32_t usq; } tempo_t;

struct smf_s {
    ev_t    *ev;
    uint8_t *arena;
    int      nev, cap;
    size_t   alen, acap;
    uint32_t len_ms;
    uint32_t pos_ms;
    uint64_t last_ms;
    int      playing, paused, loop, ended;
    int      cursor;
    int      transpose, speed;
    int      fmt, ntrk;
    uint8_t  muted[16];
    char     name[64];
    char     err[80];
};

#include "midi_cjk_tables.h"

static int midi_append_utf8(char *out, unsigned long osz, int pos, uint32_t cp)
{
    char buf[4];
    int k = 0;
    if (cp < 0x80) buf[k++] = (char)cp;
    else if (cp < 0x800) { buf[k++] = (char)(0xC0 | (cp >> 6)); buf[k++] = (char)(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) {
        buf[k++] = (char)(0xE0 | (cp >> 12));
        buf[k++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        buf[k++] = (char)(0x80 | (cp & 0x3F));
    } else return -1;
    if ((unsigned long)pos + (unsigned long)k + 1 > osz) return -1;
    memcpy(out + pos, buf, (size_t)k);
    return pos + k;
}

/* Android NDK 的 iconv 不含 Shift-JIS / GB18030，使用内置查表严格解码。 */
static int iconv_try(const char *from, const unsigned char *src, int n, char *out, unsigned long osz)
{
    int sjis = (strcmp(from, "SHIFT_JIS") == 0 || strcmp(from, "CP932") == 0);
    const uint16_t *tbl = sjis ? MIDI_SJIS_TO_UNI : MIDI_GBK_TO_UNI;
    int k = 0;
    for (int i = 0; i < n;)
    {
        unsigned char c = src[i];
        if (c < 0x80)
        {
            k = midi_append_utf8(out, osz, k, c);
            if (k < 0) return -1;
            i++;
            continue;
        }
        if (c < 0x81) return -1;
        if (sjis && c >= 0xA1 && c <= 0xDF)
        {
            uint16_t u = tbl[(c - 0x81) * 256];
            if (u == 0xFFFF) return -1;
            k = midi_append_utf8(out, osz, k, u);
            if (k < 0) return -1;
            i++;
            continue;
        }
        if (i + 1 >= n) return -1;
        unsigned char c2 = src[i + 1];
        if (c2 < 0x40 || c2 == 0x7F || c2 > 0xFC) return -1;
        int idx = (c - 0x81) * 256 + c2;
        uint16_t u = tbl[idx];
        if (u == 0xFFFF) return -1;
        k = midi_append_utf8(out, osz, k, u);
        if (k < 0) return -1;
        i += 2;
    }
    out[k] = 0;
    return k;
}

/* MIDI 里的名字有 ASCII / Shift-JIS / GBK 三种常见编码。先纯 ASCII 直通，
 * 再按 SJIS → GB18030 顺序试，失败则退化成只保留 ASCII，避免显示乱码方块。 */
int midi_text_decode(const unsigned char *src, int n, char *out, unsigned long osz)
{
    if (!out || osz < 2) return 0;
    out[0] = 0;
    if (!src || n <= 0) return 0;
    if (n > 60) n = 60;
    int ascii = 1;
    for (int i = 0; i < n; i++) if (src[i] >= 0x80) { ascii = 0; break; }
    if (ascii)
    {
        int k = 0;
        for (int i = 0; i < n; i++)
        {
            unsigned char c = src[i];
            out[k++] = (c >= 32 && c < 127) ? (char)c : ' ';
        }
        out[k] = 0;
        while (k > 1 && out[k - 1] == ' ') out[--k] = 0;
        return k;
    }
    int got = iconv_try("SHIFT_JIS", src, n, out, osz);
    if (got <= 0) got = iconv_try("GB18030", src, n, out, osz);
    if (got <= 0) got = iconv_try("CP932", src, n, out, osz);
    if (got > 0)
    {
        while (got > 1 && out[got - 1] == ' ') out[--got] = 0;
        return got;
    }
    int k = 0;
    for (int i = 0; i < n && (unsigned long)k + 1 < osz; i++)
    {
        unsigned char c = src[i];
        out[k++] = (c >= 32 && c < 127) ? (char)c : ' ';
    }
    out[k] = 0;
    while (k > 1 && out[k - 1] == ' ') out[--k] = 0;
    return k;
}

/* 只扫文件头取曲子名：不建事件表，列表页按需调用，512 首也不卡。 */
int smf_peek_title(const char *path, char *out, unsigned long osz)
{
    if (!out || osz < 2) return 0;
    out[0] = 0;
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    unsigned char hd[14];
    if (fread(hd, 1, 14, f) != 14 || memcmp(hd, "MThd", 4) != 0) { fclose(f); return 0; }
    int ntrk = (hd[10] << 8) | hd[11];
    if (ntrk <= 0 || ntrk > 64) ntrk = 64;
    char best[64] = "";
    int best_score = -1;
    for (int t = 0; t < ntrk; t++)
    {
        unsigned char ch[8];
        if (fread(ch, 1, 8, f) != 8) break;
        if (memcmp(ch, "MTrk", 4) != 0) break;
        uint32_t len = ((uint32_t)ch[4] << 24) | ((uint32_t)ch[5] << 16) | ((uint32_t)ch[6] << 8) | ch[7];
        if (len == 0 || len > (1u << 22)) break;
        unsigned char *buf = (unsigned char *)malloc(len);
        if (!buf) break;
        if (fread(buf, 1, len, f) != len) { free(buf); break; }

        unsigned long pos = 0;
        int rs = 0, nchan = 0;
        char nm[64] = "";
        while (pos < len)
        {
            while (pos < len && (buf[pos] & 0x80)) pos++;      /* delta */
            if (pos < len) pos++;
            if (pos >= len) break;
            unsigned char st = buf[pos];
            int meta = 0, syx = 0;
            if (st == 0xff) { meta = 1; pos++; rs = 0; }
            else if (st == 0xf0 || st == 0xf7) { syx = 1; pos++; rs = 0; }
            else if (st & 0x80) { rs = st; pos++; }
            else { if (!rs) break; st = (unsigned char)rs; }

            if (meta || syx)
            {
                if (pos >= len) break;
                unsigned char type = meta ? buf[pos++] : 0;
                unsigned long l = 0;
                while (pos < len && (buf[pos] & 0x80)) l = (l << 7) | (buf[pos++] & 0x7f);
                if (pos < len) l = (l << 7) | (buf[pos++] & 0x7f);
                if (pos + l > len) break;
                if (meta && type == 0x03 && l > 0 && !nm[0])
                    midi_text_decode(buf + pos, (int)(l > 60 ? 60 : l), nm, sizeof(nm));
                if (meta && type == 0x2f) break;
                pos += l;
                continue;
            }
            int hi = st & 0xf0;
            int dlen = (hi == 0xc0 || hi == 0xd0) ? 1 : 2;
            nchan++;
            pos += (unsigned long)dlen;
        }
        free(buf);
        if (nm[0])
        {
            int score = nchan;
            /* 常见的轨名占位词不给高分 */
            if (!strcasecmp(nm, "tempo") || !strcasecmp(nm, "conductor") ||
                !strcasecmp(nm, "conductor track") || !strcasecmp(nm, "tempo track") ||
                !strcasecmp(nm, "track 1")) score = -1;
            if (score > best_score)
            {
                best_score = score;
                snprintf(best, sizeof(best), "%s", nm);
            }
        }
    }
    fclose(f);
    if (!best[0]) return 0;
    snprintf(out, osz, "%s", best);
    return (int)strlen(out);
}

static uint32_t rd32(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static uint16_t rd16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }

/* ---- 事件表 ---- */
static int ev_reserve(smf_t *s)
{
    if (s->nev < s->cap) return 1;
    int nc = s->cap ? s->cap * 2 : 8192;
    ev_t *n = (ev_t *)realloc(s->ev, (size_t)nc * sizeof(ev_t));
    if (!n) return 0;
    s->ev = n;
    s->cap = nc;
    return 1;
}

static int arena_push(smf_t *s, const uint8_t *d, int len, uint32_t *off)
{
    if (s->alen + (size_t)len > s->acap)
    {
        size_t nc = s->acap ? s->acap : (size_t)1 << 16;
        while (nc < s->alen + (size_t)len) nc *= 2;
        uint8_t *n = (uint8_t *)realloc(s->arena, nc);
        if (!n) return 0;
        s->arena = n;
        s->acap = nc;
    }
    memcpy(s->arena + s->alen, d, (size_t)len);
    *off = (uint32_t)s->alen;
    s->alen += (size_t)len;
    return 1;
}

/* tick 版入表（ms 在 tempo map 建好后统一换算） */
static void push_tick(smf_t *s, uint32_t tick, const uint8_t *d, int len, int ch, uint32_t seq)
{
    if (len <= 0 || len > SMF_MAX_MSG) return;
    if (!ev_reserve(s)) return;
    uint32_t off = 0;
    if (!arena_push(s, d, len, &off)) return;
    ev_t *e = &s->ev[s->nev++];
    e->t_ms = tick;
    e->off = off;
    e->seq = seq;
    e->len = (uint16_t)len;
    e->ch = (int16_t)ch;
}

/* ---- 排序：tick 优先，同 tick 用 seq 保序 ---- */
static int cmp_ev(const void *a, const void *b)
{
    const ev_t *x = (const ev_t *)a, *y = (const ev_t *)b;
    if (x->t_ms != y->t_ms) return x->t_ms < y->t_ms ? -1 : 1;
    if (x->seq != y->seq) return x->seq < y->seq ? -1 : 1;
    return 0;
}

static int cmp_tempo(const void *a, const void *b)
{
    const tempo_t *x = (const tempo_t *)a, *y = (const tempo_t *)b;
    if (x->tick != y->tick) return x->tick < y->tick ? -1 : 1;
    return 0;
}

/* ---- SysEx 拼接缓冲 ---- */
typedef struct {
    uint8_t buf[SMF_MAX_MSG];
    int     n;
    int     active;
} sysex_acc_t;

static void syx_reset(sysex_acc_t *a) { a->n = 0; a->active = 0; }

static void syx_feed(sysex_acc_t *a, const uint8_t *d, uint32_t l, int *have, uint8_t *out, int *outlen)
{
    *have = 0;
    for (uint32_t i = 0; i < l; i++)
    {
        if (a->n < SMF_MAX_MSG) a->buf[a->n++] = d[i];
        else { syx_reset(a); return; }   /* 超长：丢弃整条 */
    }
    if (a->n >= 2 && a->buf[a->n - 1] == 0xf7)
    {
        memcpy(out, a->buf, (size_t)a->n);
        *outlen = a->n;
        *have = 1;
        syx_reset(a);
    }
}

smf_t *smf_load(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 14 || sz > 8 * 1024 * 1024) { fclose(f); return NULL; }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf || fread(buf, 1, (size_t)sz, f) != (size_t)sz) { free(buf); fclose(f); return NULL; }
    fclose(f);

    if (memcmp(buf, "MThd", 4) != 0) { free(buf); return NULL; }
    smf_t *s = (smf_t *)calloc(1, sizeof(smf_t));
    if (!s) { free(buf); return NULL; }
    s->fmt = (int)rd16(buf + 8);
    s->ntrk = (int)rd16(buf + 10);
    int div = (int)rd16(buf + 12);
    s->speed = 100;
    if (div & 0x8000) { snprintf(s->err, sizeof(s->err), "不支持 SMPTE 时基"); free(buf); return s; }
    if (div <= 0) div = 96;

    /* tempo 表（全局） */
    int tcap = 256, tn = 0;
    tempo_t *tempo = (tempo_t *)malloc((size_t)tcap * sizeof(tempo_t));
    if (!tempo) { free(buf); free(s); return NULL; }
    tempo[tn].tick = 0;
    tempo[tn].usq = 500000;
    tn++;

    long off = 14;
    int tracks = 0;
    uint32_t seq = 0;
    while (off + 8 <= sz && tracks < s->ntrk)
    {
        if (memcmp(buf + off, "MTrk", 4) != 0) break;
        uint32_t tlen = rd32(buf + off + 4);
        off += 8;
        if (off + (long)tlen > sz) break;

        const uint8_t *p = buf + off, *end = buf + off + tlen;
        uint8_t rs = 0;
        uint32_t tick = 0;
        sysex_acc_t syx;
        syx_reset(&syx);

        while (p < end)
        {
            uint32_t delta = 0;
            while (p < end && (*p & 0x80)) { delta = (delta << 7) | (*p & 0x7f); p++; }
            if (p < end) delta = (delta << 7) | (*p & 0x7f), p++;
            tick += delta;
            if (p >= end) break;

            uint8_t st = *p;
            int is_meta = 0, is_sysex = 0;
            if (st >= 0xf0)
            {
                p++;
                if (st == 0xff) is_meta = 1;
                else if (st == 0xf0 || st == 0xf7) is_sysex = 1;
                else { rs = 0; continue; }
                rs = 0;                    /* 系统消息取消 running status */
            }
            else if (st & 0x80) { rs = st; p++; }
            else st = rs;

            if (is_meta)
            {
                if (p >= end) break;
                uint8_t type = *p++;
                uint32_t l = 0;
                while (p < end && (*p & 0x80)) { l = (l << 7) | (*p & 0x7f); p++; }
                if (p < end) l = (l << 7) | (*p & 0x7f), p++;
                if (p + l > end) break;
                if (type == 0x51 && l == 3)
                {
                    /* tempo 是全局量：任何轨里的 tempo 都进同一张表 */
                    uint32_t usq = ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
                    if (usq < 1000) usq = 1000;
                    if (tn == tcap)
                    {
                        int nc = tcap * 2;
                        tempo_t *nt = (tempo_t *)realloc(tempo, (size_t)nc * sizeof(tempo_t));
                        if (nt) { tempo = nt; tcap = nc; }
                    }
                    if (tn < tcap) { tempo[tn].tick = tick; tempo[tn].usq = usq; tn++; }
                }
                else if (type == 0x03 && l > 0 && s->name[0] == 0)
                {
                    midi_text_decode(p, (int)(l > 60 ? 60 : l), s->name, sizeof(s->name));
                }
                else if (type == 0x2f) { p = end; break; }
                p += l;
                continue;
            }
            if (is_sysex)
            {
                uint32_t l = 0;
                while (p < end && (*p & 0x80)) { l = (l << 7) | (*p & 0x7f); p++; }
                if (p < end) l = (l << 7) | (*p & 0x7f), p++;
                if (p + l > end) break;

                if (st == 0xf0)
                {
                    syx_reset(&syx);
                    syx.buf[0] = 0xf0;      /* 消息必须带 F0 头，否则核心当成通道消息 */
                    syx.n = 1;
                    syx.active = 1;
                }
                else if (!syx.active)
                {
                    p += l;          /* 孤立的 F7 续包：忽略 */
                    continue;
                }

                uint8_t msg[SMF_MAX_MSG];
                int mlen = 0, have = 0;
                syx_feed(&syx, p, l, &have, msg, &mlen);
                if (have)
                {
                    /* F0 ... F7 完整一条 */
                    push_tick(s, tick, msg, mlen, -1, seq++);
                }
                p += l;
                continue;
            }

            /* 通道消息 */
            uint8_t hi = st & 0xf0;
            int ch = st & 0x0f;
            uint8_t d[3];
            int n = 1;
            d[0] = st;
            if (hi == 0xc0 || hi == 0xd0) { if (p < end) d[n++] = *p++; }
            else { if (p + 1 < end) { d[n++] = p[0]; d[n++] = p[1]; p += 2; } else { p = end; break; } }
            push_tick(s, tick, d, n, ch, seq++);
        }
        off += (long)tlen;
        tracks++;
    }
    free(buf);

    if (s->nev == 0)
    {
        free(tempo);
        snprintf(s->err, sizeof(s->err), "没有可播放事件");
        return s;
    }

    /* 稳定全序：tick → 解析序号 */
    qsort(s->ev, (size_t)s->nev, sizeof(ev_t), cmp_ev);
    qsort(tempo, (size_t)tn, sizeof(tempo_t), cmp_tempo);

    /* 用全局 tempo map 把 tick 换算成 ms（事件与 tempo 表都按 tick 升序，一次扫描） */
    {
        double ms = 0.0;
        uint32_t cur_tick = 0;
        uint32_t usq = 500000;
        int ti = 0;
        /* 先把 tick=0 处的最后一条 tempo 吃掉 */
        while (ti < tn && tempo[ti].tick == 0) { usq = tempo[ti].usq; ti++; }
        for (int i = 0; i < s->nev; i++)
        {
            uint32_t t = s->ev[i].t_ms;      /* 暂存 tick */
            /* 推进 tempo 表到 t */
            while (ti < tn && tempo[ti].tick <= t)
            {
                uint32_t tc = tempo[ti].tick;
                if (tc > cur_tick)
                {
                    ms += (double)(tc - cur_tick) * (double)usq / (1000.0 * (double)div);
                    cur_tick = tc;
                }
                usq = tempo[ti].usq;
                ti++;
            }
            if (t > cur_tick)
            {
                ms += (double)(t - cur_tick) * (double)usq / (1000.0 * (double)div);
                cur_tick = t;
            }
            s->ev[i].t_ms = (uint32_t)(ms + 0.5);
        }
        s->len_ms = s->ev[s->nev - 1].t_ms + 1500;
    }
    free(tempo);
    s->ntrk = tracks;
    return s;
}

void smf_free(smf_t *s)
{
    if (!s) return;
    SMF_LOCK();
    free(s->ev);
    free(s->arena);
    free(s);
    SMF_UNLOCK();
}

static const uint8_t *ev_data(smf_t *s, const ev_t *e) { return s->arena + e->off; }

static void all_notes_off(void)
{
    for (int ch = 0; ch < 16; ch++)
    {
        uint8_t m1[3] = { (uint8_t)(0xb0 | ch), 123, 0 };
        uint8_t m2[3] = { (uint8_t)(0xb0 | ch), 120, 0 };
        nuked_midi(m1, 3);
        nuked_midi(m2, 3);
    }
}

void smf_play(smf_t *s, int loop)
{
    if (!s) return;
    SMF_LOCK();
    s->loop = loop;
    s->ended = 0;
    s->playing = 1;
    s->paused = 0;
    s->pos_ms = 0;
    s->last_ms = 0;
    s->cursor = 0;
    smf_bump_generation();
    SMF_UNLOCK();
}

void smf_pause(smf_t *s, int on)
{
    if (!s) return;
    SMF_LOCK();
    s->paused = on;
    if (on) all_notes_off();
    smf_bump_generation();
    SMF_UNLOCK();
}

void smf_stop(smf_t *s)
{
    if (!s) return;
    SMF_LOCK();
    s->playing = 0;
    s->paused = 0;
    s->pos_ms = 0;
    s->last_ms = 0;
    all_notes_off();
    smf_bump_generation();
    SMF_UNLOCK();
}

static int find_index(smf_t *s, uint32_t ms);

void smf_seek(smf_t *s, uint32_t ms)
{
    if (!s) return;
    SMF_LOCK();
    if (ms > s->len_ms) ms = s->len_ms;
    s->pos_ms = ms;
    s->cursor = find_index(s, ms);
    s->ended = 0;
    all_notes_off();
    smf_bump_generation();
    SMF_UNLOCK();
}

static int find_index(smf_t *s, uint32_t ms)
{
    int lo = 0, hi = s->nev - 1, r = s->nev;
    while (lo <= hi)
    {
        int mid = (lo + hi) / 2;
        if (s->ev[mid].t_ms > ms) { r = mid; hi = mid - 1; }
        else lo = mid + 1;
    }
    return r;
}

void smf_tick(smf_t *s, uint64_t now)
{
    if (!s) return;
    SMF_LOCK();
    if (!s->playing) { SMF_UNLOCK(); return; }
    if (s->last_ms == 0) s->last_ms = now;
    if (now < s->last_ms) now = s->last_ms;   /* 时钟源回退保护，避免 dt 下溢把进度甩飞 */
    uint64_t dt = now - s->last_ms;
    s->last_ms = now;

    if (!s->paused)
    {
        s->pos_ms += (uint32_t)((double)dt * (double)s->speed / 100.0);
    }

    while (s->cursor < s->nev && s->ev[s->cursor].t_ms <= s->pos_ms)
    {
        ev_t *e = &s->ev[s->cursor++];
        const uint8_t *src = ev_data(s, e);
        uint8_t hi = src[0] & 0xf0;
        int ch = e->ch;
        if (ch >= 0 && ch < 16 && s->muted[ch] && hi != 0x80)
        {
            if (hi != 0xb0) continue;      /* 静音声道只放行控制器 */
        }
        if (src[0] >= 0xf0)                /* SysEx：不转调、不裁剪 */
        {
            nuked_midi(src, e->len);
            continue;
        }
        uint8_t d[3];
        int n = e->len;
        if (n > 3) n = 3;
        memcpy(d, src, (size_t)n);
        if (s->transpose && n >= 3 && (hi == 0x80 || hi == 0x90))
        {
            int nn = (int)d[1] + s->transpose;
            if (nn < 0) nn = 0;
            if (nn > 127) nn = 127;
            d[1] = (uint8_t)nn;
        }
        nuked_midi(d, n);
    }

    if (s->pos_ms >= s->len_ms)
    {
        if (s->loop)
        {
            s->pos_ms = 0;
            s->cursor = 0;
            all_notes_off();
        }
        else
        {
            s->playing = 0;
            s->ended = 1;
            all_notes_off();
        }
    }
    SMF_UNLOCK();
}

int smf_playing(smf_t *s) { if (!s) return 0; SMF_LOCK(); int v = s->playing; SMF_UNLOCK(); return v; }
int  smf_ended(smf_t *s) { if (!s) return 0; SMF_LOCK(); int v = s->ended; SMF_UNLOCK(); return v; }
void smf_clear_ended(smf_t *s) { if (!s) return; SMF_LOCK(); s->ended = 0; SMF_UNLOCK(); }
int smf_is_paused(smf_t *s) { if (!s) return 0; SMF_LOCK(); int v = s->paused; SMF_UNLOCK(); return v; }
uint32_t smf_pos(smf_t *s) { if (!s) return 0; SMF_LOCK(); uint32_t v = s->pos_ms; SMF_UNLOCK(); return v; }
uint32_t smf_len(smf_t *s) { if (!s) return 0; SMF_LOCK(); uint32_t v = s->len_ms; SMF_UNLOCK(); return v; }
int smf_format(smf_t *s) { return s ? s->fmt : 0; }
int smf_ntracks(smf_t *s) { return s ? s->ntrk : 0; }
const char *smf_name(smf_t *s) { return s ? s->name : ""; }
const char *smf_error(smf_t *s) { return s ? s->err : ""; }
void smf_set_transpose(smf_t *s, int v) { if (!s) return; SMF_LOCK(); s->transpose = v; SMF_UNLOCK(); }
int smf_transpose(smf_t *s) { if (!s) return 0; SMF_LOCK(); int v = s->transpose; SMF_UNLOCK(); return v; }
void smf_set_speed(smf_t *s, int v) { if (!s) return; SMF_LOCK(); s->speed = v < 25 ? 25 : (v > 400 ? 400 : v); SMF_UNLOCK(); }
int smf_speed(smf_t *s) { if (!s) return 100; SMF_LOCK(); int v = s->speed; SMF_UNLOCK(); return v; }
void smf_mute(smf_t *s, int ch, int on)
{
    if (!s || ch < 0 || ch >= 16) return;
    SMF_LOCK();
    s->muted[ch] = (uint8_t)(on ? 1 : 0);
    all_notes_off();
    SMF_UNLOCK();
}
int smf_muted(smf_t *s, int ch) { if (!s || ch < 0 || ch >= 16) return 0; SMF_LOCK(); int v = s->muted[ch]; SMF_UNLOCK(); return v; }