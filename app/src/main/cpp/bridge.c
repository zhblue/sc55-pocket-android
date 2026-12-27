/* bridge.c — sc55-pocket Android JNI 桥接与主循环
 * 复用上游 ui/smf/eq/gfx/core_api，替换 fbdev/evdev/ALSA 为
 * ANativeWindow + JNI 输入 + AAudio。
 */
#define _GNU_SOURCE
#include <jni.h>
#include <android/log.h>
#include <android/native_window.h>
#include <android/native_window_jni.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dirent.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/resource.h>
#include <sys/syscall.h>

#include "app.h"
#include "ui.h"
#include "gfx.h"
#include "audio.h"
#include "core_api.h"
#include "i18n.h"
#include "imu.h"

extern unsigned long long nuked_prod_total(void);

#define LOG_TAG "SC55Pocket"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

#define MAX_FAVS 256

static char g_data_dir[512];
static char g_cache_dir[512];
static char g_rom_dir[512];
static char g_midi_dir[512];
static char g_prefs_path[600];
static char g_fav_path[600];

static char g_favs[MAX_FAVS][160];
static int  g_nfavs;
static int  g_filter_fav;

static atomic_int g_running;
static pthread_t g_render_th;
static pthread_mutex_t g_win_mu = PTHREAD_MUTEX_INITIALIZER;
static ANativeWindow *g_window = NULL;

typedef struct { int type; int a; int b; } ev_t;
#define EV_KEY 1
#define EV_TAP 2
#define EV_SHAKE 3
#define EV_Q 256
static ev_t g_q[EV_Q];
static int g_q_head, g_q_tail;
static pthread_mutex_t g_q_mu = PTHREAD_MUTEX_INITIALIZER;

static void q_push(int type, int a, int b)
{
    pthread_mutex_lock(&g_q_mu);
    int next = (g_q_tail + 1) % EV_Q;
    if (next != g_q_head) { g_q[g_q_tail] = (ev_t){type, a, b}; g_q_tail = next; }
    pthread_mutex_unlock(&g_q_mu);
}

static int q_pop(ev_t *out)
{
    pthread_mutex_lock(&g_q_mu);
    int got = 0;
    if (g_q_head != g_q_tail) { *out = g_q[g_q_head]; g_q_head = (g_q_head + 1) % EV_Q; got = 1; }
    pthread_mutex_unlock(&g_q_mu);
    return got;
}

static int has_ext(const char *n)
{
    size_t l = strlen(n);
    if (l < 4) return 0;
    return !strcasecmp(n + l - 4, ".mid") || !strcasecmp(n + l - 4, ".kar");
}

static int cmp_str(const void *a, const void *b) { return strcmp((const char *)a, (const char *)b); }

static void favs_load(void)
{
    g_nfavs = 0;
    FILE *f = fopen(g_fav_path, "r");
    if (!f) return;
    char line[200];
    while (fgets(line, sizeof(line), f) && g_nfavs < MAX_FAVS)
    {
        size_t l = strlen(line);
        while (l && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = 0;
        if (l) snprintf(g_favs[g_nfavs++], sizeof(g_favs[0]), "%s", line);
    }
    fclose(f);
}

static void favs_save(void)
{
    FILE *f = fopen(g_fav_path, "w");
    if (!f) return;
    for (int i = 0; i < g_nfavs; i++) fprintf(f, "%s\n", g_favs[i]);
    fclose(f);
}

static const char *basename_of(const char *p)
{
    const char *b = strrchr(p, '/');
    return b ? b + 1 : p;
}

static int is_fav_name(const char *name)
{
    for (int i = 0; i < g_nfavs; i++)
        if (!strcmp(g_favs[i], name)) return 1;
    return 0;
}

/* ---------------- 播放列表（Android 实现，避免 ext4/FUSE symlink 问题） ---------------- */
void playlist_rebuild(void)
{
    g_filter_fav = g_app.fav_only;
    g_app.nlist = 0;
    memset(g_app.title_ok, 0, sizeof(g_app.title_ok));
    if (!g_app.mididir[0]) return;
    DIR *d = opendir(g_app.mididir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)))
    {
        if (e->d_name[0] == '.') continue;
        if (!has_ext(e->d_name)) continue;
        if (g_filter_fav && !is_fav_name(e->d_name)) continue;
        if (g_app.nlist >= MAX_TRACKS) break;
        snprintf(g_app.list[g_app.nlist], sizeof(g_app.list[0]), "%s/%s", g_app.mididir, e->d_name);
        g_app.title_ok[g_app.nlist] = 0;
        g_app.title[g_app.nlist][0] = 0;
        g_app.nlist++;
    }
    closedir(d);
    if (g_app.nlist > 1)
        qsort(g_app.list, (size_t)g_app.nlist, sizeof(g_app.list[0]), cmp_str);
    if (g_app.list_sel >= g_app.nlist) g_app.list_sel = g_app.nlist ? g_app.nlist - 1 : 0;
    if (g_app.list_sel < 0) g_app.list_sel = 0;
}

void playlist_scan(const char *dir)
{
    if (!dir || !*dir) return;
    DIR *probe = opendir(dir);
    if (!probe) return;
    closedir(probe);
    if (!g_app.mididir[0]) snprintf(g_app.mididir, sizeof(g_app.mididir), "%s", dir);
    int saved_sel = g_app.list_sel;
    g_filter_fav = g_app.fav_only;
    playlist_rebuild();
    g_app.list_sel = saved_sel;
    if (g_app.list_sel >= g_app.nlist) g_app.list_sel = g_app.nlist ? g_app.nlist - 1 : 0;
}

int playlist_is_fav(int idx)
{
    if (idx < 0 || idx >= g_app.nlist) return 0;
    return is_fav_name(basename_of(g_app.list[idx]));
}

int playlist_toggle_fav(int idx)
{
    if (idx < 0 || idx >= g_app.nlist) return -1;
    const char *name = basename_of(g_app.list[idx]);
    for (int i = 0; i < g_nfavs; i++)
    {
        if (!strcmp(g_favs[i], name))
        {
            for (int k = i; k + 1 < g_nfavs; k++) memcpy(g_favs[k], g_favs[k + 1], sizeof(g_favs[0]));
            g_nfavs--;
            favs_save();
            return 0;
        }
    }
    if (g_nfavs < MAX_FAVS)
    {
        snprintf(g_favs[g_nfavs++], sizeof(g_favs[0]), "%s", name);
        favs_save();
        return 1;
    }
    return -1;
}

const char *track_title(int idx)
{
    static char base[80];
    if (idx < 0 || idx >= g_app.nlist) return "";
    if (!g_app.title_ok[idx])
    {
        g_app.title_ok[idx] = 1;
        if (!smf_peek_title(g_app.list[idx], g_app.title[idx], sizeof(g_app.title[idx])))
            g_app.title[idx][0] = 0;
    }
    if (g_app.title[idx][0]) return g_app.title[idx];
    const char *p = strrchr(g_app.list[idx], '/');
    snprintf(base, sizeof(base), "%s", p ? p + 1 : g_app.list[idx]);
    char *dot = strrchr(base, '.');
    if (dot && dot != base) *dot = 0;
    return base;
}

void playlist_open(int idx)
{
    if (idx < 0 || idx >= g_app.nlist) return;
    /* 读文件/解析放在锁外，不阻塞音频生产线程 */
    smf_t *s = smf_load(g_app.list[idx]);
    if (!s) { toast("LOAD FAILED"); return; }
    if (smf_error(s)[0]) { toast(smf_error(s)); smf_free(s); return; }

    smf_lock();
    smf_t *old = g_app.cur;
    g_app.cur = NULL;               /* 先摘指针：生产线程不会再 tick 旧对象 */
    if (old) { smf_stop(old); smf_free(old); }
    g_app.cur = s;
    g_app.cur_idx = idx;
    smf_set_speed(s, g_app.speed);
    smf_set_transpose(s, g_app.transpose);
    if (smf_name(s)[0])
    {
        snprintf(g_app.title[idx], sizeof(g_app.title[idx]), "%s", smf_name(s));
        g_app.title_ok[idx] = 1;
    }
    /* all-notes-off / GS Reset / 走带都进同一个 MIDI FIFO，顺序有保证；
     * 以前用 usleep 共 110ms 等引擎只是一个 hack，还白白拖住音频线程。 */
    send_all_notes_off();
    send_gs_reset();
    smf_play(s, g_app.loop);
    smf_unlock();
    toast(track_title(idx));
}

void app_auto_next(void)
{
    smf_lock();
    smf_t *cur = g_app.cur;
    if (!cur || !smf_ended(cur))
    {
        smf_unlock();
        return;
    }
    smf_clear_ended(cur);
    if (!g_app.auto_next || g_app.loop || g_app.nlist <= 1)
    {
        smf_unlock();
        return;
    }
    int i;
    if (g_app.play_mode == 1)
    {
        i = rand() % g_app.nlist;
        if (i == g_app.cur_idx) i = (i + 1) % g_app.nlist;
    }
    else i = (g_app.cur_idx + 1) % g_app.nlist;
    g_app.list_sel = i;
    smf_unlock();
    playlist_open(i);
}

void prefs_save(void)
{
    if (!g_prefs_path[0]) return;
    FILE *f = fopen(g_prefs_path, "w");
    if (!f) return;
    fprintf(f, "lang=%d\ntheme=%d\nvol=%d\npmode=%d\nauto=%d\nfavonly=%d\n",
            g_app.lang, g_app.lcd_theme, g_app.volume, g_app.play_mode,
            g_app.auto_next, g_app.fav_only);
    fclose(f);
}

static void prefs_load(void)
{
    FILE *f = fopen(g_prefs_path, "r");
    if (!f) return;
    char k[32];
    int v;
    while (fscanf(f, "%31[^=]=%d", k, &v) == 2)
    {
        if (!strcmp(k, "lang")) g_app.lang = v ? 1 : 0;
        else if (!strcmp(k, "theme")) g_app.lcd_theme = v;
        else if (!strcmp(k, "vol")) g_app.volume = v;
        else if (!strcmp(k, "pmode")) g_app.play_mode = v ? 1 : 0;
        else if (!strcmp(k, "auto")) g_app.auto_next = v ? 1 : 0;
        else if (!strcmp(k, "favonly")) g_app.fav_only = v ? 1 : 0;
        int c;
        while ((c = fgetc(f)) != '\n' && c != EOF) { }
    }
    fclose(f);
}

void app_backlight_step(int d)
{
    char b[40];
    snprintf(b, sizeof(b), "BL %+d", d);
    toast(b);
}
int app_backlight_level(void) { return 100; }

/* ---------------- 多面板布局（竖屏：主视图 + PLAY + EQ 纵向拼接） ---------------- */
#define COMP_GAP 4
#define COMP_MAX_PANELS 3
#define COMP_MAX_H (SCR_H * COMP_MAX_PANELS + COMP_GAP * (COMP_MAX_PANELS - 1))

static uint16_t g_comp[SCR_W * COMP_MAX_H];
static int g_panels[COMP_MAX_PANELS] = { V_PANEL, V_PLAY, V_EQ };
static int g_npanels = 1;
static pthread_mutex_t g_layout_mu = PTHREAD_MUTEX_INITIALIZER;

static int draw_composite(void)
{
    int panels[COMP_MAX_PANELS], n;
    pthread_mutex_lock(&g_layout_mu);
    n = g_npanels;
    for (int i = 0; i < n; i++) panels[i] = g_panels[i];
    pthread_mutex_unlock(&g_layout_mu);
    if (n < 1) { n = 1; panels[0] = g_app.view; }
    if (n > COMP_MAX_PANELS) n = COMP_MAX_PANELS;
    int yoff = 0;
    for (int i = 0; i < n; i++)
    {
        /* 第 0 格永远是当前主视图（含音量 OSD），后续为附加面板 */
        if (i == 0) ui_draw();
        else ui_draw_view(panels[i]);
        for (int y = 0; y < SCR_H; y++)
            memcpy(&g_comp[(size_t)(yoff + y) * SCR_W], &g_fb[(size_t)y * SCR_W],
                   SCR_W * sizeof(uint16_t));
        yoff += SCR_H;
        if (i + 1 < n)
        {
            memset(&g_comp[(size_t)yoff * SCR_W], 0, (size_t)COMP_GAP * SCR_W * sizeof(uint16_t));
            yoff += COMP_GAP;
        }
    }
    return yoff;
}

/* ---------------- 触摸屏交互：把逻辑坐标映射到上游按键/状态 ---------------- */
static void handle_tap_view(int view, int x, int y, int is_main)
{
    if (x < 0) x = 0;
    if (x >= SCR_W) x = SCR_W - 1;
    if (y < 0) y = 0;
    if (y >= SCR_H) y = SCR_H - 1;
    switch (view)
    {
    case V_PLAY:
        if (x < 176 && y >= 27 && y < 147)
        {
            int rows = 7;
            int first = (g_app.list_sel >= rows) ? g_app.list_sel - rows + 1 : 0;
            int idx = first + (y - 28) / 17;
            if (idx >= 0 && idx < g_app.nlist)
            {
                if (idx == g_app.list_sel) ui_key_view(K_ENTER, 1, V_PLAY);
                else g_app.list_sel = idx;
            }
        }
        else if (x >= 182 && y >= 74 && y < 88)
        {
            int bi = (x - 184) / 26;
            if (bi == 0) { if (g_app.cur) smf_seek(g_app.cur, 0); }
            else if (bi == 1) ui_key_view(K_LEFT, 1, V_PLAY);
            else if (bi == 2) ui_key_view(K_SPACE, 1, V_PLAY);
            else if (bi == 3) { if (g_app.cur) smf_stop(g_app.cur); }
            else ui_key_view(K_RIGHT, 1, V_PLAY);
        }
        else if (x >= 182 && y >= 118)
        {
            int col = (x - 184) / 16;
            int row = (y - 118) / 16;
            int ch = col + row * 8;
            if (ch >= 0 && ch < 16 && g_app.cur)
                smf_mute(g_app.cur, ch, !smf_muted(g_app.cur, ch));
        }
        else if (y < 26 && x >= 60 && x < 94) ui_key_view(K_P, 1, V_PLAY);
        else if (y < 26 && x >= 94 && x < 128) ui_key_view(K_X, 1, V_PLAY);
        break;
    case V_EQ:
        if (y >= 30 && y < 100)
        {
            int band = (x - 10) / 30;
            if (band >= 0 && band < EQ_BANDS)
            {
                g_app.eq_band = band;
                ui_key_view(y < 66 ? K_UP : K_DOWN, 1, V_EQ);
            }
        }
        else if (y >= 120) ui_key_view(K_ENTER, 1, V_EQ);
        break;
    case V_DAC:
        if (y >= 34 && y < 156)
        {
            g_app.dac_row = (y - 34) / 10;
            if (g_app.dac_row < 0) g_app.dac_row = 0;
            if (g_app.dac_row > 11) g_app.dac_row = 11;
            ui_key_view(x < SCR_W / 2 ? K_LEFT : K_RIGHT, 1, V_DAC);
        }
        break;
    case V_PANEL:
        if (y < 26) { if (is_main) ui_key(K_TAB, 1); }
        else if (x < SCR_W / 2) ui_key_view(K_UP, 1, V_PANEL);
        else ui_key_view(K_DOWN, 1, V_PANEL);
        break;
    case V_LCD:
        ui_key_view(K_P, 1, V_LCD);
        break;
    default:
        if (is_main) ui_key(K_TAB, 1);
        break;
    }
}

/* 复合画面坐标（320 x 总高度）→ 命中的面板槽位与面板内坐标 */
static void handle_tap_comp(int cx, int cy)
{
    int panels[COMP_MAX_PANELS], n;
    pthread_mutex_lock(&g_layout_mu);
    n = g_npanels;
    for (int i = 0; i < n; i++) panels[i] = g_panels[i];
    pthread_mutex_unlock(&g_layout_mu);
    if (n < 1) return;
    if (n > COMP_MAX_PANELS) n = COMP_MAX_PANELS;
    if (cx < 0) cx = 0;
    if (cx >= SCR_W) cx = SCR_W - 1;
    int slot = cy / (SCR_H + COMP_GAP);
    int ly = cy - slot * (SCR_H + COMP_GAP);
    if (slot < 0 || slot >= n || ly < 0 || ly >= SCR_H) return;   /* 落在分隔黑条上 */
    int view = (slot == 0) ? g_app.view : panels[slot];
    handle_tap_view(view, cx, ly, slot == 0);
}

/* ---------------- 渲染 / 音序主循环 ---------------- */
static void blit_window(ANativeWindow *win, const uint16_t *src, int sw, int sh)
{
    int winW = ANativeWindow_getWidth(win);
    int winH = ANativeWindow_getHeight(win);
    if (winW <= 0 || winH <= 0) return;

    /* 在窗口原生分辨率上做最近邻放大：点阵字保持锐利，避免 GPU 双线性发虚；
     * 宽度封顶 1600，避免超高分辨率屏占用过多 CPU/内存。 */
    const int MAX_BW = 1600;
    int bw = winW;
    int bh = (int)((long long)winW * sh / sw);
    if (bw > MAX_BW)
    {
        bw = MAX_BW;
        bh = (int)((long long)MAX_BW * sh / sw);
    }
    if (bh < 1) bh = 1;
    if (ANativeWindow_setBuffersGeometry(win, bw, bh, WINDOW_FORMAT_RGBA_8888) != 0) return;
    ANativeWindow_Buffer buf;
    if (ANativeWindow_lock(win, &buf, NULL) != 0) return;
    const int W = buf.width, H = buf.height;
    if (W <= 0 || H <= 0 || !buf.bits || W > 4096 || H > 4096)
    {
        ANativeWindow_unlockAndPost(win);
        return;
    }
    uint32_t *dst = (uint32_t *)buf.bits;

    static int last_w = -1, last_h = -1;
    static int xmap[4096], ymap[4096];
    if (W != last_w || H != last_h)
    {
        for (int x = 0; x < W; x++) xmap[x] = x * sw / W;
        for (int y = 0; y < H; y++) ymap[y] = y * sh / H;
        last_w = W; last_h = H;
    }

    for (int y = 0; y < H; y++)
    {
        const uint16_t *srow = &src[(size_t)ymap[y] * sw];
        uint32_t *row = dst + (size_t)y * (size_t)buf.stride;
        for (int x = 0; x < W; x++)
        {
            uint16_t c = srow[xmap[x]];
            uint32_t r = (c >> 11) & 0x1f, g = (c >> 5) & 0x3f, b = c & 0x1f;
            /* WINDOW_FORMAT_RGBA_8888 在小端内存里的字节序是 R,G,B,A，
             * 对应 uint32 位域 A<<24 | B<<16 | G<<8 | R。
             * 之前按 0xAARRGGBB 写（r 在 bit16、b 在 bit0），R/B 通道正好对调：
             * 琥珀底(255,154,24) 显示成冰蓝，冰蓝主题显示成琥珀。 */
            row[x] = 0xff000000u | ((b * 255u / 31u) << 16)
                     | ((g * 255u / 63u) << 8) | (r * 255u / 31u);
        }
    }
    ANativeWindow_unlockAndPost(win);
}

static void *render_thread(void *arg)
{
    (void)arg;
    /* 界面绘制让出优先级，别跟音频线程抢大核 */
    setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 5);
    uint32_t fps_t = now_ms();
    int frames = 0;
    while (atomic_load(&g_running))
    {
        uint32_t t0 = now_ms();
        ev_t ev;
        while (q_pop(&ev))
        {
            if (ev.type == EV_KEY) ui_key((skey_t)ev.a, ev.b);
            else if (ev.type == EV_TAP) handle_tap_comp(ev.a, ev.b);
            else if (ev.type == EV_SHAKE) ui_theme_next();
        }
        /* MIDI 调度已移到音频生产线程，按样本时间精确推进；
         * UI 线程这里只处理「放完自动下一曲」。 */
        app_auto_next();
        ui_tick();
        int comp_h = draw_composite();
        pthread_mutex_lock(&g_win_mu);
        ANativeWindow *win = g_window;
        if (win) ANativeWindow_acquire(win);
        pthread_mutex_unlock(&g_win_mu);
        if (win) { blit_window(win, g_comp, SCR_W, comp_h); ANativeWindow_release(win); }
        frames++;
        if (t0 - fps_t >= 1000) { g_app.fps = frames; frames = 0; fps_t = t0; }
        uint32_t spent = now_ms() - t0;
        if (spent < 20) usleep((20 - spent) * 1000);
    }
    return NULL;
}

/* ---------------- 初始化 / 重启 ---------------- */
static void app_reset(const char *romdir, const char *mididir)
{
    if (atomic_load(&g_running))
    {
        atomic_store(&g_running, 0);
        pthread_join(g_render_th, NULL);
    }
    audio_stop();
    if (g_app.cur) { smf_stop(g_app.cur); smf_free(g_app.cur); g_app.cur = NULL; }
    if (nuked_ok()) nuked_stop();

    memset(&g_app, 0, sizeof(g_app));
    for (int i = 0; i < 16; i++)
    {
        g_app.part_vol[i] = 100;
        g_app.part_pan[i] = 64;
        g_app.part_rev[i] = 40;
        g_app.part_cho[i] = 0;
    }
    g_app.part = 1;
    g_app.volume = 78;
    g_app.speed = 100;
    g_app.play_mode = 0;
    g_app.auto_next = 1;
    g_app.fav_only = 0;
    srand((unsigned)time(NULL));
    g_app.transpose = 0;
    g_app.loop = 0;
    g_app.view = V_PANEL;
    g_app.boot_ms = now_ms();
    g_app.out_rate_idx = 0;
    g_app.bits = 16;
    g_app.lcd_src = 0;
    g_app.lcd_mode = 2;
    g_app.lcd_fit = 1;
    g_app.lcd_pan_x = 0;
    g_app.lcd_pan_y = 0;

    prefs_load();
    if (g_app.lcd_theme < 0 || g_app.lcd_theme >= LCD_THEME_COUNT) g_app.lcd_theme = 0;
    if (g_app.volume < 0) g_app.volume = 0;
    if (g_app.volume > 100) g_app.volume = 100;
    i18n_set(g_app.lang);
    imu_init();

    dac_cfg_t *d = &g_app.dac;
    d->eq_on = 0;
    d->master_db = (g_app.volume - 100) * 0.4f;
    d->limiter_on = 1;
    d->lim_thr_db = -1.0f;
    d->dc_block = 1;
    d->deemph = 0;
    d->width = 100;
    d->mono = 0;
    d->gain_db = 12.0f;   /* Android 端整体偏小：默认前级增益拉满(+12dB)，限幅器兜底 */
    d->dither = 0;
    d->oversample = 0;
    eq_load_preset(d, 0);
    g_app.eq_preset = 0;
    g_app.eq = eq_new(48000);
    eq_apply_cfg(g_app.eq, d);

    favs_load();
    if (mididir && mididir[0]) playlist_scan(mididir);

    /* 先启动核心，让第一首曲子的 GS Reset 能真正送进引擎 */
    int rc = nuked_boot(romdir ? romdir : g_rom_dir);
    g_app.rom_ok = (rc == 0);
    snprintf(g_app.romset, sizeof(g_app.romset), "%s", g_app.rom_ok ? "AUTO" :
             (access((romdir ? romdir : g_rom_dir), R_OK) == 0 ? "PARTIAL" : "MISSING"));
    LOGI("nuked_boot rc=%d rom=%s midpoint=%s", rc, romdir ? romdir : g_rom_dir,
         mididir ? mididir : "-");

    if (g_app.nlist > 0) playlist_open(0);
    audio_start(g_app.eq, &g_app.dac, nuked_rate(), g_app.bits);
    {
        const audio_stat_t *as = audio_stats();
        if (as && as->ok) g_app.bits = as->bits;
    }
    toast("SC-55 POCKET ANDROID");
    g_app.toast_ms = now_ms() + 3500;
    atomic_store(&g_running, 1);
    pthread_create(&g_render_th, NULL, render_thread, NULL);
}

/* ---------------- JNI ---------------- */
static void copy_jstring(JNIEnv *env, jstring s, char *dst, size_t n)
{
    if (!s) { dst[0] = 0; return; }
    const char *p = (*env)->GetStringUTFChars(env, s, NULL);
    if (!p) { dst[0] = 0; return; }
    snprintf(dst, n, "%s", p);
    (*env)->ReleaseStringUTFChars(env, s, p);
}

JNIEXPORT void JNICALL
Java_com_sc55_pocket_NativeBridge_nativeInit(JNIEnv *env, jclass cls,
                                             jstring dataDir, jstring cacheDir,
                                             jstring romDir, jstring midiDir)
{
    (void)cls;
    copy_jstring(env, dataDir, g_data_dir, sizeof(g_data_dir));
    copy_jstring(env, cacheDir, g_cache_dir, sizeof(g_cache_dir));
    copy_jstring(env, romDir, g_rom_dir, sizeof(g_rom_dir));
    copy_jstring(env, midiDir, g_midi_dir, sizeof(g_midi_dir));
    setenv("SC55_CACHE_DIR", g_cache_dir, 1);
    snprintf(g_prefs_path, sizeof(g_prefs_path), "%s/sc55-pocket.cfg", g_data_dir);
    snprintf(g_fav_path, sizeof(g_fav_path), "%s/favorites.txt", g_data_dir);
    app_reset(g_rom_dir, g_midi_dir);
}

JNIEXPORT void JNICALL
Java_com_sc55_pocket_NativeBridge_nativeReboot(JNIEnv *env, jclass cls,
                                               jstring romDir, jstring midiDir)
{
    (void)cls;
    char r[512], m[512];
    copy_jstring(env, romDir, r, sizeof(r));
    copy_jstring(env, midiDir, m, sizeof(m));
    if (r[0]) snprintf(g_rom_dir, sizeof(g_rom_dir), "%s", r);
    if (m[0]) snprintf(g_midi_dir, sizeof(g_midi_dir), "%s", m);
    app_reset(g_rom_dir, g_midi_dir);
}

JNIEXPORT void JNICALL
Java_com_sc55_pocket_NativeBridge_nativeSetSurface(JNIEnv *env, jclass cls, jobject surface)
{
    (void)cls;
    ANativeWindow *win = surface ? ANativeWindow_fromSurface(env, surface) : NULL;
    pthread_mutex_lock(&g_win_mu);
    if (g_window) ANativeWindow_release(g_window);
    g_window = win;
    pthread_mutex_unlock(&g_win_mu);
}

JNIEXPORT void JNICALL
Java_com_sc55_pocket_NativeBridge_nativeKey(JNIEnv *env, jclass cls, jint key, jint down)
{
    (void)env; (void)cls;
    q_push(EV_KEY, key, down);
}

JNIEXPORT void JNICALL
Java_com_sc55_pocket_NativeBridge_nativeTap(JNIEnv *env, jclass cls, jint x, jint y)
{
    (void)env; (void)cls;
    q_push(EV_TAP, x, y);
}

JNIEXPORT void JNICALL
Java_com_sc55_pocket_NativeBridge_nativeShake(JNIEnv *env, jclass cls)
{
    (void)env; (void)cls;
    q_push(EV_SHAKE, 0, 0);
}

JNIEXPORT void JNICALL
Java_com_sc55_pocket_NativeBridge_nativeSetLayout(JNIEnv *env, jclass cls, jintArray views)
{
    (void)cls;
    int n = views ? (int)(*env)->GetArrayLength(env, views) : 1;
    if (n < 1) n = 1;
    if (n > COMP_MAX_PANELS) n = COMP_MAX_PANELS;
    jint tmp[COMP_MAX_PANELS] = { 0 };
    if (views) (*env)->GetIntArrayRegion(env, views, 0, n, tmp);
    pthread_mutex_lock(&g_layout_mu);
    for (int i = 0; i < n; i++)
        g_panels[i] = (tmp[i] >= 0 && tmp[i] < V_COUNT) ? (int)tmp[i] : V_PANEL;
    g_npanels = n;
    pthread_mutex_unlock(&g_layout_mu);
}

JNIEXPORT void JNICALL
Java_com_sc55_pocket_NativeBridge_nativePause(JNIEnv *env, jclass cls, jint paused)
{
    (void)env; (void)cls;
    audio_pause(paused);
}

JNIEXPORT void JNICALL
Java_com_sc55_pocket_NativeBridge_nativeShutdown(JNIEnv *env, jclass cls)
{
    (void)env; (void)cls;
    if (atomic_exchange(&g_running, 0)) pthread_join(g_render_th, NULL);
    audio_stop();
    pthread_mutex_lock(&g_win_mu);
    if (g_window) { ANativeWindow_release(g_window); g_window = NULL; }
    pthread_mutex_unlock(&g_win_mu);
    if (g_app.cur) { smf_stop(g_app.cur); smf_free(g_app.cur); g_app.cur = NULL; }
    if (nuked_ok()) nuked_stop();
}

JNIEXPORT jstring JNICALL
Java_com_sc55_pocket_NativeBridge_nativeRomError(JNIEnv *env, jclass cls)
{
    (void)cls;
    char buf[1024] = { 0 };
    const char *p = getenv("SC55_ROM_ERROR");
    if (p) snprintf(buf, sizeof(buf), "%s", p);
    return (*env)->NewStringUTF(env, buf);
}

JNIEXPORT jobjectArray JNICALL
Java_com_sc55_pocket_NativeBridge_nativeStats(JNIEnv *env, jclass cls)
{
    (void)cls;
    char title[256] = "";
    if (g_app.cur_idx >= 0 && g_app.cur_idx < g_app.nlist)
        snprintf(title, sizeof(title), "%s", track_title(g_app.cur_idx));
    const audio_stat_t *a = audio_stats();
    char vals[14][64];
    snprintf(vals[0],  sizeof(vals[0]),  "%d", g_app.rom_ok);
    snprintf(vals[1],  sizeof(vals[1]),  "%d", g_app.nlist);
    snprintf(vals[2],  sizeof(vals[2]),  "%d", g_app.view);
    snprintf(vals[3],  sizeof(vals[3]),  "%d", a ? a->rate : 0);
    snprintf(vals[4],  sizeof(vals[4]),  "%d", a ? a->bits : 0);
    snprintf(vals[5],  sizeof(vals[5]),  "%d", g_app.fps);
    snprintf(vals[6],  sizeof(vals[6]),  "%s", title);
    snprintf(vals[7],  sizeof(vals[7]),  "%d", a ? a->ok : 0);
    snprintf(vals[8],  sizeof(vals[8]),  "%lu", a ? a->xrun : 0ul);
    snprintf(vals[9],  sizeof(vals[9]),  "%d", g_app.lang);
    snprintf(vals[10], sizeof(vals[10]), "%d", g_app.lcd_theme);
    snprintf(vals[11], sizeof(vals[11]), "%d", g_app.cur ? smf_playing(g_app.cur) : 0);
    snprintf(vals[12], sizeof(vals[12]), "%d", g_app.cur ? smf_is_paused(g_app.cur) : 0);
    snprintf(vals[13], sizeof(vals[13]), "%s", a && a->err[0] ? a->err : "");
    jobjectArray arr = (*env)->NewObjectArray(env, 14, (*env)->FindClass(env, "java/lang/String"), NULL);
    for (int i = 0; i < 14; i++)
    {
        jstring s = (*env)->NewStringUTF(env, vals[i]);
        (*env)->SetObjectArrayElement(env, arr, i, s);
        (*env)->DeleteLocalRef(env, s);
    }
    return arr;
}
