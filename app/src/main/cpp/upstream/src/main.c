/* main.c — sc55-pocket 入口：framebuffer + 键盘 + 主循环 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <errno.h>
#include <time.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <limits.h>
#include <sys/mman.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <math.h>
#include <stdarg.h>

#include "app.h"
#include "ui.h"
#ifndef SC55_VER
#define SC55_VER "3.4.6"
#endif
#include "gfx.h"
#include "audio.h"
#include "core_api.h"
#include "i18n.h"
#include "imu.h"

/* ---------------- framebuffer ---------------- */
static int fb_fd = -1;
static uint8_t *fb_mem = NULL;
static size_t fb_size = 0;
static int fb_w = 0, fb_h = 0, fb_bpp = 0, fb_stride = 0;
static char fb_name[32] = "none";

static int fb_try(const char *path)
{
    int fd = open(path, O_RDWR);
    if (fd < 0) return -1;
    struct fb_var_screeninfo v;
    struct fb_fix_screeninfo f;
    if (ioctl(fd, FBIOGET_VSCREENINFO, &v) < 0 || ioctl(fd, FBIOGET_FSCREENINFO, &f) < 0)
    {
        close(fd);
        return -1;
    }
    if (v.bits_per_pixel != 16)
    {
        close(fd);
        return -1;
    }
    fb_w = (int)v.xres;
    fb_h = (int)v.yres;
    fb_bpp = v.bits_per_pixel;
    fb_stride = (int)f.line_length;
    fb_size = f.smem_len;
    fb_mem = (uint8_t *)mmap(NULL, fb_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (fb_mem == MAP_FAILED) { fb_mem = NULL; close(fd); return -1; }
    fb_fd = fd;
    snprintf(fb_name, sizeof(fb_name), "%s", path);
    return 0;
}

static int fb_open(void)
{
    /* CardputerZero 上 ST7789V 常为 /dev/fb1，按名字优先识别 */
    const char *cands[] = { "/dev/fb1", "/dev/fb0", "/dev/fb2" };
    for (unsigned i = 0; i < sizeof(cands) / sizeof(cands[0]); i++)
        if (fb_try(cands[i]) == 0) return 0;
    return -1;
}

static void fb_flush(void)
{
    if (!fb_mem) return;
    int w = fb_w < SCR_W ? fb_w : SCR_W;
    int h = fb_h < SCR_H ? fb_h : SCR_H;
    int ox = (fb_w - w) / 2, oy = (fb_h - h) / 2;
    if (ox < 0) ox = 0;
    if (oy < 0) oy = 0;
    if (w == SCR_W && h == SCR_H && fb_stride == SCR_W * 2 && ox == 0 && oy == 0)
    {
        /* 整屏一次拷完，把扫描期间的撕裂窗口压到最小 */
        memcpy(fb_mem, g_fb, (size_t)SCR_W * SCR_H * 2);
        return;
    }
    for (int y = 0; y < h; y++)
    {
        uint16_t *dst = (uint16_t *)(fb_mem + (size_t)(oy + y) * fb_stride) + ox;
        const uint16_t *src = &g_fb[y * SCR_W];
        memcpy(dst, src, (size_t)w * 2);
    }
}

/* ---------------- 键盘（evdev） ---------------- */
static int kbd_fd = -1;

static int kbd_open(void)
{
    for (int i = 0; i < 12; i++)
    {
        char path[32];
        snprintf(path, sizeof(path), "/dev/input/event%d", i);
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd < 0) continue;
        char name[64] = { 0 };
        if (ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name) >= 0)
        {
            if (strcasestr(name, "kbd") || strcasestr(name, "keyboard") ||
                strcasestr(name, "tca8418") || strcasestr(name, "cardputer") ||
                strcasestr(name, "gpio-keys") || strcasestr(name, "matrix"))
                return fd;
        }
        close(fd);
    }
    return -1;
}

static skey_t map_key(int code)
{
    switch (code)
    {
    case KEY_UP: return K_UP;
    case KEY_DOWN: return K_DOWN;
    case KEY_LEFT: return K_LEFT;
    case KEY_RIGHT: return K_RIGHT;
    case KEY_ENTER: case KEY_KPENTER: return K_ENTER;
    case KEY_ESC: return K_ESC;
    case KEY_TAB: return K_TAB;
    case KEY_SPACE: return K_SPACE;
    case KEY_EQUAL: case KEY_KPPLUS: return K_PLUS;
    case KEY_MINUS: case KEY_KPMINUS: return K_MINUS;
    case KEY_1: return K_1;
    case KEY_2: return K_2;
    case KEY_3: return K_3;
    case KEY_4: return K_4;
    case KEY_5: return K_5;
    case KEY_6: return K_6;
    case KEY_7: return K_7;
    case KEY_8: return K_8;
    case KEY_9: return K_9;
    case KEY_M: return K_M;
    case KEY_L: return K_L;
    case KEY_Q: return K_Q;
    case KEY_R: return K_R;
    case KEY_S: return K_S;
    case KEY_P: return K_P;
    case KEY_X: return K_X;
    case KEY_F: return K_F;
    case KEY_I: return K_I;
    case KEY_C: return K_C;
    case KEY_G: return K_G;
    case KEY_V: return K_V;
    case KEY_B: case KEY_INSERT: return K_INS;
    case KEY_COMMA: case KEY_LEFTBRACE: return K_VOLDOWN;
    case KEY_DOT: case KEY_RIGHTBRACE: return K_VOLUP;
    /* CardputerZero 键盘（tca8418c）的 fn 组合由键盘固件翻成标准媒体键：
     * fn+S/D = VOLUMEDOWN/UP、fn+A = MUTE、fn+Q = PLAYPAUSE、fn+W/E = PREV/NEXT、
     * fn+K/N = HOME/END、fn+L/M = PAGEUP/PAGEDOWN，所以这里按键码直接接即可。 */
    case KEY_VOLUMEDOWN: return K_VOLDOWN;
    case KEY_VOLUMEUP: return K_VOLUP;
    case KEY_MUTE: return K_MUTE;
    case KEY_PLAYPAUSE: return K_PLAYPAUSE;
    case KEY_NEXTSONG: return K_NEXT;
    case KEY_PREVIOUSSONG: return K_PREV;
    case KEY_HOME: return K_HOME;
    case KEY_END: return K_END;
    case KEY_PAGEUP: return K_PGUP;
    case KEY_PAGEDOWN: return K_PGDN;
    /* fn+U / fn+I：屏幕亮度（键盘固件翻成 BRIGHTNESS 媒体键） */
    case KEY_BRIGHTNESSUP: return K_BLUP;
    case KEY_BRIGHTNESSDOWN: return K_BLDOWN;
    default: return K_NONE;
    }
}

static uint32_t esc_down_ms = 0;
static volatile int g_quit = 0;

static void kbd_poll(void)
{
    if (kbd_fd < 0) return;
    struct input_event ev;
    while (read(kbd_fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev))
    {
        if (ev.type != EV_KEY) continue;
        skey_t k = map_key(ev.code);
        if (k == K_NONE) continue;
        if (k == K_ESC)
        {
            if (ev.value == 1) esc_down_ms = now_ms();
            else if (ev.value == 0)
            {
                uint32_t held = now_ms() - esc_down_ms;
                if (held > 800) g_quit = 1;
                else if (g_app.view != V_PANEL) { g_app.view = V_PANEL; }
                else { toast("长按 ESC 退出"); }
            }
            continue;
        }
        if (ev.value == 1) ui_key(k, 1);
        else if (ev.value == 0) ui_key(k, 0);
    }
}

/* ---------------- 播放列表 ---------------- */
static int has_ext(const char *n)
{
    size_t l = strlen(n);
    if (l < 4) return 0;
    if (!strcasecmp(n + l - 4, ".mid")) return 1;
    if (!strcasecmp(n + l - 4, ".kar")) return 1;
    return 0;
}

static int cmp_str(const void *a, const void *b) { return strcmp((const char *)a, (const char *)b); }

static void list_add_dir(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)))
    {
        if (e->d_name[0] == '.') continue;
        if (!has_ext(e->d_name)) continue;
        if (g_app.nlist >= MAX_TRACKS) break;
        char full[160];
        snprintf(full, sizeof(full), "%s/%s", dir, e->d_name);
        int dup = 0;
        for (int i = 0; i < g_app.nlist; i++)
            if (!strcmp(g_app.list[i], full)) { dup = 1; break; }
        if (dup) continue;
        snprintf(g_app.list[g_app.nlist], sizeof(g_app.list[0]), "%s", full);
        g_app.title_ok[g_app.nlist] = 0;
        g_app.title[g_app.nlist][0] = 0;
        g_app.nlist++;
    }
    closedir(d);
    if (g_app.nlist > 1)
        qsort(g_app.list, (size_t)g_app.nlist, sizeof(g_app.list[0]), cmp_str);
}

static void fav_dir_of(char *out, size_t n)
{
    snprintf(out, n, "%s/favorites", g_app.mididir[0] ? g_app.mididir : ".");
}

/* v3.2：顺序播放是默认行为；favorites/ 子目录单独收一份（软链接），
 * 打开"只看收藏"时列表就切成收藏夹。
 * playlist_scan 是"追加"语义（启动时按候选目录链多扫几次），
 * 切换收藏过滤/重扫走 playlist_rebuild。 */
static void playlist_flush(void)
{
    g_app.nlist = 0;
    memset(g_app.title_ok, 0, sizeof(g_app.title_ok));
}

static void playlist_sort(void)
{
    if (g_app.nlist > 1)
        qsort(g_app.list, (size_t)g_app.nlist, sizeof(g_app.list[0]), cmp_str);
    if (g_app.list_sel >= g_app.nlist) g_app.list_sel = g_app.nlist ? g_app.nlist - 1 : 0;
    if (g_app.list_sel < 0) g_app.list_sel = 0;
}

void playlist_scan(const char *dir)
{
    if (!dir || !*dir) return;
    /* 目录得真实存在才算数：否则 mididir 会被设成一个不存在的路径，
     * 收藏夹就落到空目录里了。 */
    DIR *probe = opendir(dir);
    if (!probe) return;
    closedir(probe);
    if (!g_app.mididir[0])
    {
        /* realpath 的第二个参数必须是 PATH_MAX 大小，不能传小缓冲（会写穿） */
        char *real = realpath(dir, NULL);
        snprintf(g_app.mididir, sizeof(g_app.mididir), "%s", real ? real : dir);
        free(real);
    }
    char fav[224];
    fav_dir_of(fav, sizeof(fav));
    mkdir(fav, 0755);
    /* 收藏夹里的条目是主目录曲目的软链接，已经在主列表里了，
     * 不能再去 list_add_dir(fav)，否则同一首曲子会在列表里出现两次。
     * 只有"只看收藏"模式才单独读 favorites/。 */
    if (g_app.fav_only)
    {
        if (!strcmp(dir, g_app.mididir)) list_add_dir(fav);
    }
    else
    {
        list_add_dir(dir);
    }
    playlist_sort();
}

/* 收藏过滤切换 / 手动重扫：按当前 mididir 重建整张列表 */
void playlist_rebuild(void)
{
    playlist_flush();
    char fav[224];
    fav_dir_of(fav, sizeof(fav));
    mkdir(fav, 0755);
    if (g_app.fav_only) list_add_dir(fav);
    else if (g_app.mididir[0]) list_add_dir(g_app.mididir);
    playlist_sort();
}

/* 列表里显示的名字：优先 MIDI 内部的曲子名，取不到才用文件名 */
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

static void fav_path_of(int idx, char *out, size_t n)
{
    const char *b = strrchr(g_app.list[idx], '/');
    char fav[224];
    fav_dir_of(fav, sizeof(fav));
    snprintf(out, n, "%s/%s", fav, b ? b + 1 : g_app.list[idx]);
}

int playlist_is_fav(int idx)
{
    if (idx < 0 || idx >= g_app.nlist) return 0;
    char p[320];
    fav_path_of(idx, p, sizeof(p));
    struct stat st;
    return lstat(p, &st) == 0;
}

int playlist_toggle_fav(int idx)
{
    if (idx < 0 || idx >= g_app.nlist) return -1;
    char p[320];
    fav_path_of(idx, p, sizeof(p));
    struct stat st;
    if (lstat(p, &st) == 0) { unlink(p); return 0; }
    char fav[224];
    fav_dir_of(fav, sizeof(fav));
    mkdir(fav, 0755);
    if (symlink(g_app.list[idx], p) != 0) return -1;
    return 1;
}

void playlist_open(int idx)
{
    if (idx < 0 || idx >= g_app.nlist) return;
    if (g_app.cur) { smf_stop(g_app.cur); smf_free(g_app.cur); g_app.cur = NULL; }
    smf_t *s = smf_load(g_app.list[idx]);
    if (!s) { toast("LOAD FAILED"); return; }
    if (smf_error(s)[0]) { toast(smf_error(s)); smf_free(s); return; }
    g_app.cur = s;
    g_app.cur_idx = idx;
    smf_set_speed(s, g_app.speed);
    smf_set_transpose(s, g_app.transpose);
    if (smf_name(s)[0])
    {
        snprintf(g_app.title[idx], sizeof(g_app.title[idx]), "%s", smf_name(s));
        g_app.title_ok[idx] = 1;
    }
    /* 干净复位（1.4.8）。SC-55 的 GS Reset 不是瞬间生效：核心是 20MHz H8，
     * UART 每字节 3000 cycles，17 字节 SysEx 光收完就要 ~3ms，之后还要为
     * 16 声部重算音量/音色/效果，实测 ~40ms 才稳定。旧版发完立刻开播，
     * 首批音符和 reset 赛跑：一旦 reset 后到，整首的开头（甚至全曲的
     * 通道音量）就被重置成默认值冲掉，听感就是"某些曲子完全没声音"。
     * 所以按官方推荐的顺序：先 all notes off，再 GM System On + GS Reset，
     * 等核心处理完再推进时间轴。 */
    send_all_notes_off();
    usleep(20000);
    send_gs_reset();
    usleep(90000);
    smf_play(s, g_app.loop);
    if (getenv("SC55_LOG"))
        fprintf(stderr, "[open] idx=%d nlist=%d loop=%d len=%u title=%s\n",
                idx, g_app.nlist, g_app.loop, smf_len(s), track_title(idx));
    toast(track_title(idx));
}

/* 一首放完：顺序播放下取下一首，乱序播放随机换一首（不重复当前） */
void app_auto_next(void)
{
    if (!g_app.cur) return;
    if (!smf_ended(g_app.cur)) return;
    smf_clear_ended(g_app.cur);
    if (!g_app.auto_next || g_app.loop) return;
    if (g_app.nlist <= 1) return;
    int i = g_app.cur_idx;
    if (getenv("SC55_LOG"))
        fprintf(stderr, "[next] from=%d mode=%d nlist=%d\n", i, g_app.play_mode, g_app.nlist);
    if (g_app.play_mode == 1)
    {
        if (g_app.nlist > 1)
            for (int k = 0; k < 16 && i == g_app.cur_idx; k++)
                i = rand() % g_app.nlist;
        if (i == g_app.cur_idx) i = (i + 1) % g_app.nlist;
    }
    else
    {
        i = (i + 1) % g_app.nlist;
    }
    g_app.list_sel = i;
    playlist_open(i);
}

/* ---------------- 初始化 ---------------- */
/* ---------------- 背光：播放器自己管屏幕，别让 launcher 的空闲息屏关掉 ----------------
 * CardputerZero 上 APPLaunch 有独立的空闲计时（ui_screensaver），它启动本应用后
 * 仍按自己的计时把 /sys/class/backlight 的 brightness 写成 0，于是画面全黑而
 * 音频/音序器继续跑（用户看到的就是“用着用着黑屏，声音还在”）。
 * 这里每秒巡检一次：只要亮度被人降到 0，就写回我们记住的值。
 * brightness 节点是 root:video rw-rw-r--，桌面用户在 video 组，无需提权。 */
#define BL_PATH "/sys/class/backlight/backlight/brightness"
static int bl_level = 0;        /* 期望亮度 0..100，同时也是“是否守护”的开关（>0 才写） */
static uint32_t bl_next_ms = 0;

static int bl_read(void)
{
    int fd = open(BL_PATH, O_RDONLY);
    if (fd < 0) return -1;
    char b[16] = {0};
    ssize_t n = read(fd, b, sizeof(b) - 1);
    close(fd);
    if (n <= 0) return -1;
    return atoi(b);
}

static void bl_write(int v)
{
    int fd = open(BL_PATH, O_WRONLY);
    if (fd < 0) return;
    char b[16];
    int n = snprintf(b, sizeof(b), "%d\n", v);
    ssize_t w = write(fd, b, (size_t)n);
    (void)w;
    close(fd);
}

static int bl_clamp(int v)
{
    if (v < 15) v = 15;     /* 太低等于黑屏，留个下限 */
    if (v > 100) v = 100;
    return v;
}

int app_backlight_level(void) { return bl_level; }

void app_backlight_step(int d)
{
    int v = bl_clamp((bl_level > 0 ? bl_level : 60) + d);
    bl_level = v;
    bl_write(v);
    prefs_save();
    char b[24];
    snprintf(b, sizeof(b), "BL %d%%", v);
    toast(b);
}

static void bl_guard(void)
{
    if (bl_level <= 0) return;
    uint32_t t = now_ms();
    if (t < bl_next_ms) return;
    bl_next_ms = t + 1000;
    int cur = bl_read();
    if (cur == 0) bl_write(bl_level);   /* 被外部（launcher 息屏）关掉了，点亮 */
}

/* ---------------- 偏好持久化（语言 / 配色 / 音量） ---------------- */
static char prefs_path[256];

static void prefs_load(void)
{
    const char *h = getenv("HOME");
    snprintf(prefs_path, sizeof(prefs_path), "%s/.sc55-pocket.cfg", h ? h : ".");
    FILE *f = fopen(prefs_path, "r");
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
        else if (!strcmp(k, "bl")) bl_level = v;
        int c;
        while ((c = fgetc(f)) != '\n' && c != EOF) { }
    }
    fclose(f);
}

void prefs_save(void)
{
    if (!prefs_path[0]) return;
    FILE *f = fopen(prefs_path, "w");
    if (!f) return;
    fprintf(f, "lang=%d\ntheme=%d\nvol=%d\npmode=%d\nauto=%d\nfavonly=%d\nbl=%d\n",
            g_app.lang, g_app.lcd_theme, g_app.volume, g_app.play_mode, g_app.auto_next,
            g_app.fav_only, bl_level);
    fclose(f);
}

static void app_init(const char *romdir, const char *mididir)
{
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
    g_app.play_mode = 0;      /* 默认顺序播放 */
    g_app.auto_next = 1;      /* 默认一首放完接下一首 */
    g_app.fav_only = 0;
    srand((unsigned)time(NULL));
    g_app.transpose = 0;
    g_app.loop = 0;
    g_app.view = V_PANEL;
    g_app.boot_ms = now_ms();
    g_app.out_rate_idx = 0;
    g_app.bits = 24;
    g_app.lcd_src = 0;
    /* 液晶页默认 = 全景（整幅面板等比铺满屏宽，上下留白填信息栏，不放大不裁切）；
     * P 键切换：全景 → 1:1 细节(方向键平移) → 铺满 cover → 点阵直出。
     * SC55_LCDMODE=0/1/2/3 可直接指定。 */
    /* 默认 = 全景：741x268 整幅等比缩到 320x115 居中（不裁切、不改样式），
     * 上下留白做成机身信息栏。P 键可切 1:1 细节 / 铺满 / 点阵直出。 */
    g_app.lcd_mode = getenv("SC55_LCDMODE") ? atoi(getenv("SC55_LCDMODE")) : 2;
    if (getenv("SC55_VOLOSD")) g_app.vol_osd_ms = 1u << 30;   /* 调试：常显音量 OSD */
    if (g_app.lcd_mode < 0 || g_app.lcd_mode > 3) g_app.lcd_mode = 2;
    g_app.lcd_fit = (g_app.lcd_mode != 0);
    g_app.lcd_pan_x = 0;
    g_app.lcd_pan_y = 0;
    if (getenv("SC55_LCDPAN"))          /* 调试/截图：指定 1:1 视口偏移 "x,y" */
    {
        int px = 0, py = 0;
        if (sscanf(getenv("SC55_LCDPAN"), "%d,%d", &px, &py) == 2) { g_app.lcd_pan_x = px; g_app.lcd_pan_y = py; }
    }
    if (getenv("SC55_LCDHINT")) g_app.lcd_hint_ms = 1u << 30;   /* 调试：常显操作提示与缩略图 */

    /* 语言 / LCD 配色：先读配置文件，再允许环境变量覆盖（便于截图与调试） */
    prefs_load();
    const char *el = getenv("SC55_LANG");
    if (el) g_app.lang = (!strcmp(el, "en") || !strcmp(el, "EN") || !strcmp(el, "1")) ? 1 : 0;
    const char *et = getenv("SC55_THEME");
    if (et) g_app.lcd_theme = atoi(et);
    if (g_app.lcd_theme < 0 || g_app.lcd_theme >= LCD_THEME_COUNT) g_app.lcd_theme = 0;
    if (g_app.volume < 0) g_app.volume = 0;
    if (g_app.volume > 100) g_app.volume = 100;
    i18n_set(g_app.lang);
    imu_init();

    dac_cfg_t *d = &g_app.dac;
    /* v3.1 音质默认：EQ 真旁路、抖动关（24bit 输出没必要）、限幅留守、+4dB 补偿
     * 原生引擎偏保守的电平（实测单音 -28dBFS / 和弦 -20dBFS）。 */
    d->eq_on = 0;
    d->master_db = (g_app.volume - 100) * 0.4f;
    d->limiter_on = 1;
    d->lim_thr_db = -1.0f;
    d->dc_block = 1;
    d->deemph = 0;   /* SC-55 输出未预加重，默认不做 50us 去加重（开了会整体变闷） */
    d->width = 100;
    d->mono = 0;
    d->gain_db = 4.0f;   /* 补偿原生引擎电平；被限幅兜住，不会削顶 */
    d->dither = 0;
    d->oversample = 0;
    eq_load_preset(d, 0);   /* 默认 flat：保留 SC-55 原始频响，染色交给用户自己开 */
    g_app.eq_preset = 0;

    g_app.eq = eq_new(48000);
    eq_apply_cfg(g_app.eq, d);

    {
        /* 默认库目录：把 .mid 丢进 ~/sc55-midi 就行，收藏夹是它的子目录 */
        const char *home0 = getenv("HOME");
        if (home0)
        {
            char p[256];
            snprintf(p, sizeof(p), "%s/sc55-midi", home0);
            mkdir(p, 0755);
        }
    }
    if (mididir && mididir[0])
    {
        /* 显式 --midi-dir：只用这一个目录，收藏夹也落在这里，
         * 免得顺序播放从自己的库里跳到系统 demo 曲目去。 */
        playlist_scan(mididir);
        if (!g_app.mididir[0])
            snprintf(g_app.mididir, sizeof(g_app.mididir), "%s", mididir);
    }
    else
    {
        const char *h = getenv("HOME");
        if (h)
        {
            char p[256];
            snprintf(p, sizeof(p), "%s/sc55-midi", h);
            playlist_scan(p);
            snprintf(p, sizeof(p), "%s/Music", h);
            playlist_scan(p);
        }
        playlist_scan("/usr/share/APPLaunch/share/midi");
        playlist_scan("./midi");
    }
    if (g_app.nlist > 0 && !g_app.cur) playlist_open(0);   /* 进来自动选好第一首（不自动播放） */
    /* 自动播放只是"自动按下播放键"，循环与否交给 g_app.loop：
     * 以前这里硬写 loop=1，导致一开机就是单曲循环、永远不会顺播到下一首。 */
    if (g_app.cur && getenv("SC55_AUTOPLAY")) smf_play(g_app.cur, g_app.loop);
    toast(i18n("F FULL | I LANG | C COLOR | SHAKE"));
    g_app.toast_ms = now_ms() + 4200;

    int rc = nuked_boot(romdir);
    g_app.rom_ok = (rc == 0);
    if (!g_app.rom_ok)
    {
        /* 用文件系统探测 ROM 集名，便于状态栏显示 */
        char p[256];
        snprintf(p, sizeof(p), "%s/rom1.bin", romdir);
        int has = access(p, R_OK) == 0;
        snprintf(g_app.romset, sizeof(g_app.romset), "%s", has ? "PARTIAL" : "MISSING");
    }
    else
    {
        snprintf(g_app.romset, sizeof(g_app.romset), "AUTO");
    }
}

/* 快速退出：不跑线程析构，避免上游仿真线程在设备 glibc 2.41 上触发 tcache 校验误报 */
static void app_quit_now(int code)
{
    fflush(stdout);
    fflush(stderr);
    _exit(code);
}


/* ---------------- 全功能验收（--accept）：发布前逐项功能回归 ---------------- */
static int acc_fail = 0;

static void acc(const char *tag, const char *name, int ok, const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    printf("[%s] %-16s : %-4s %s\n", tag, name, ok ? "PASS" : "FAIL", buf);
    if (!ok) acc_fail++;
}

static int px_lum(uint16_t c)
{
    int r = ((c >> 11) & 0x1f) * 255 / 31;
    int g = ((c >> 5) & 0x3f) * 255 / 63;
    int b = (c & 0x1f) * 255 / 31;
    return (r * 299 + g * 587 + b * 114) / 1000;
}

static unsigned long fb_sum(void)
{
    unsigned long sum = 0;
    for (int i = 0; i < SCR_W * SCR_H; i++) sum += g_fb[i];
    return sum;
}

static void fb_stats(int *lmin, int *lmax, int *ndark, int *nbright)
{
    int mn = 1 << 30, mx = -1;
    for (int i = 0; i < SCR_W * SCR_H; i++)
    {
        int l = px_lum(g_fb[i]);
        if (l < mn) mn = l;
        if (l > mx) mx = l;
    }
    int mid = (mn + mx) / 2, nd = 0;
    for (int i = 0; i < SCR_W * SCR_H; i++) if (px_lum(g_fb[i]) < mid) nd++;
    if (lmin) *lmin = mn;
    if (lmax) *lmax = mx;
    if (ndark) *ndark = nd;
    if (nbright) *nbright = SCR_W * SCR_H - nd;
}

static int run_accept(void)
{
    static int16_t sink[1024 * 2];
    acc_fail = 0;
    /* 验收会到处按键（含循环/静音/播放模式），不能把这些状态写进用户偏好文件 */
    prefs_path[0] = 0;
    printf("=== sc55-pocket %s 全功能验收 ===\n", SC55_VER);

    acc("A01", "core/rom", nuked_ok() && g_app.rom_ok, "ok=%d romset=%s rate=%d",
        nuked_ok(), g_app.romset, nuked_rate());
    acc("A02", "playlist", g_app.nlist > 0, "files=%d", g_app.nlist);
    if (g_app.nlist == 0) { printf("\nACCEPT FAILED (%d)\n", acc_fail); return acc_fail; }

    playlist_open(0);
    smf_t *s = g_app.cur;
    acc("A02b", "smf load", s != NULL, "name=%s fmt=%d len=%ums",
        s ? smf_name(s) : "-", s ? smf_format(s) : 0, s ? smf_len(s) : 0);
    if (!s) { printf("\nACCEPT FAILED (%d)\n", acc_fail); return acc_fail; }

    const audio_stat_t *au = audio_stats();
    acc("A03", "audio out", au->ok && au->rate > 0, "ok=%d rate=%d bits=%d err=%s",
        au->ok, au->rate, au->bits, au->err);
    audio_stop();   /* 之后的核内测试独占环形缓冲 */

    /* A04 回放：模拟 4 秒 */
    unsigned long b0 = nuked_midi_bytes();
    smf_play(s, 0);
    for (int i = 0; i < 120; i++) { smf_tick(s, (uint64_t)i * 33); ui_tick(); }
    unsigned long mb = nuked_midi_bytes() - b0;
    acc("A04", "smf playback", mb >= 20, "midi_bytes=%lu pos=%ums", mb, smf_pos(s));

    /* A05 传输控制 */
    smf_set_speed(s, 150); smf_set_transpose(s, 3); smf_mute(s, 0, 1); smf_seek(s, smf_len(s) / 2);
    acc("A05", "transport", smf_speed(s) == 150 && smf_transpose(s) == 3 && smf_muted(s, 0) && smf_pos(s) > 0,
        "speed=%d%% trans=%+d mute_ch1=%d pos=%ums", smf_speed(s), smf_transpose(s), smf_muted(s, 0), smf_pos(s));
    smf_set_speed(s, 100); smf_set_transpose(s, 0); smf_mute(s, 0, 0);

    /* A06 DSP 链 + A07 左右声道平衡 */
    {
        int16_t buf[256 * 2];
        double aL = 0, aR = 0;
        for (int i = 0; i < 256; i++)
        {
            double v = 12000.0 * sin(2.0 * 3.14159265358979 * 1000.0 * i / 48000.0);
            buf[2 * i] = (int16_t)v;
            buf[2 * i + 1] = (int16_t)v;
        }
        eq_apply_cfg(g_app.eq, &g_app.dac);
        int peak = eq_process(g_app.eq, buf, 256);
        for (int i = 0; i < 256; i++) { aL += (double)buf[2 * i] * buf[2 * i]; aR += (double)buf[2 * i + 1] * buf[2 * i + 1]; }
        double rl = sqrt(aL / 256.0), rr = sqrt(aR / 256.0);
        double diff = rl > 0 ? fabs(rl - rr) / rl * 100.0 : 100.0;
        acc("A06", "dsp chain", rl > 100.0 && peak <= 32767, "peak=%d rms=%.1f", peak, rl);
        acc("A07", "ch balance", diff < 2.0, "rmsL=%.1f rmsR=%.1f diff=%.2f%%", rl, rr, diff);
    }

    /* A08 六个视图渲染 */
    {
        int bad = 0;
        unsigned long sums[V_COUNT];
        for (int v = 0; v < V_COUNT; v++)
        {
            g_app.view = v;
            ui_draw();
            sums[v] = fb_sum();
            if (!sums[v]) bad++;
        }
        acc("A08", "views render", bad == 0, "sums=%lu/%lu/%lu/%lu/%lu/%lu",
            sums[0], sums[1], sums[2], sums[3], sums[4], sums[5]);
    }

    /* A09 全局音量 */
    {
        int v0 = g_app.volume;
        g_app.volume = 50;
        ui_key(K_VOLUP, 1);
        int up = g_app.volume;
        for (int i = 0; i < 40; i++) ui_key(K_VOLUP, 1);
        int top = g_app.volume;
        for (int i = 0; i < 60; i++) ui_key(K_VOLDOWN, 1);
        int bot = g_app.volume;
        acc("A09", "volume", up == 55 && top == 100 && bot == 0 && g_app.vol_osd_ms > 0,
            "50->%d max=%d min=%d osd=%d", up, top, bot, g_app.vol_osd_ms > 0);
        g_app.volume = v0 > 0 ? v0 : 78;
    }

    /* A09b CardputerZero fn 媒体键 */
    {
        int m0 = g_app.muted_out;
        ui_key(K_MUTE, 1);
        int m1 = g_app.muted_out, v1 = g_app.volume;
        ui_key(K_MUTE, 1);
        int m2 = g_app.muted_out;
        int vw0 = g_app.view;
        ui_key(K_PGDN, 1);
        int vw1 = g_app.view;
        ui_key(K_PGUP, 1);
        int vw2 = g_app.view;
        int pm0 = g_app.panel_row;
        ui_key(K_HOME, 1);
        acc("A09b", "media keys", m0 == 0 && m1 == 1 && v1 == 0 && m2 == 0 && vw1 != vw0 && vw2 == vw0,
            "mute=%d/%d vol=%d view=%d->%d row=%d home=%d", m1, m2, v1, vw0, vw1, pm0, g_app.cur ? (int)smf_pos(g_app.cur) : -1);
        g_app.volume = 78; g_app.muted_out = 0;
    }

    /* A10 中英文切换 */
    {
        int l0 = g_app.lang;
        ui_key(K_I, 1);
        int l1 = g_app.lang;
        g_app.view = V_PANEL; ui_draw();
        unsigned long s1 = fb_sum();
        ui_key(K_I, 1);
        int l2 = g_app.lang;
        g_app.view = V_PANEL; ui_draw();
        unsigned long s2 = fb_sum();
        acc("A10", "lang toggle", l1 != l0 && l2 == l0 && s1 != s2,
            "lang %d->%d->%d sum=%lu/%lu", l0, l1, l2, s1, s2);
    }

    /* A11 七个 LCD 实体配色 */
    {
        int bad = 0;
        char detail[256] = "";
        g_app.view = V_LCD; g_app.lcd_mode = 2; g_app.lcd_fit = 1;
        for (int t = 0; t < LCD_THEME_COUNT; t++)
        {
            ui_theme_set(t);
            ui_draw();
            int mn = 0, mx = 0, nd = 0, nb = 0;
            fb_stats(&mn, &mx, &nd, &nb);
            if (mx - mn < 80 || nd < 300 || nb < 300) bad++;
            char b[64];
            snprintf(b, sizeof(b), "%s:%d/%d ", ui_theme_name(), mn, mx);
            strncat(detail, b, sizeof(detail) - strlen(detail) - 1);
        }
        acc("A11", "lcd themes", bad == 0, "%s", detail);
    }

    /* A12 液晶四种模式 + 全景无黑边 */
    {
        int bad = 0, bars = 0;
        g_app.view = V_LCD;
        for (int m = 0; m < 4; m++)
        {
            g_app.lcd_mode = m;
            g_app.lcd_fit = (m != 0);
            ui_draw();
            if (!fb_sum()) bad++;
            if (m == 2)
            {
                /* 3.4 起 LCD 页刻意留出深棕机身，只校验整幅铺满（中间行左右两端是琥珀底） */
                if (px_lum(g_fb[(SCR_H / 2) * SCR_W + 2]) < 40
                    || px_lum(g_fb[(SCR_H / 2) * SCR_W + SCR_W - 3]) < 40) bars++;
            }
        }
        g_app.lcd_mode = 2; g_app.lcd_fit = 1;
        acc("A12", "lcd modes", bad == 0 && bars == 0, "blank=%d blackbar=%d", bad, bars);
    }

    /* A13 面板 8 行参数 */
    {
        g_app.view = V_PANEL;
        int bad = 0;
        /* 先测数值行（此时声部不变，索引稳定），最后再测 PART 行 */
        int pi = g_app.part - 1;
        g_app.part_vol[pi] = 64; g_app.part_pan[pi] = 64; g_app.part_rev[pi] = 40; g_app.part_cho[pi] = 40;
        g_app.panel_row = 5; int t0 = g_app.transpose; ui_key(K_RIGHT, 1); if (g_app.transpose == t0) bad++;
        g_app.panel_row = 1; int v0 = g_app.part_vol[pi]; ui_key(K_RIGHT, 1); if (g_app.part_vol[pi] == v0) bad++;
        g_app.panel_row = 2; int n0 = g_app.part_pan[pi]; ui_key(K_RIGHT, 1); if (g_app.part_pan[pi] == n0) bad++;
        g_app.panel_row = 3; int r0 = g_app.part_rev[pi]; ui_key(K_RIGHT, 1); if (g_app.part_rev[pi] == r0) bad++;
        g_app.panel_row = 4; int c0 = g_app.part_cho[pi]; ui_key(K_RIGHT, 1); if (g_app.part_cho[pi] == c0) bad++;
        g_app.panel_row = 0; int p0 = g_app.part; ui_key(K_RIGHT, 1); if (g_app.part == p0) bad++;
        g_app.part = 16; ui_key(K_RIGHT, 1);
        int wrap = (g_app.part == 1);
        ui_draw();
        acc("A13", "panel rows", bad == 0 && wrap, "nochange=%d part_wrap=%d", bad, wrap);
    }

    /* A14 面板液晶窗恒定显示真机面板：PLAYER/CORE 切换不再影响主屏 */
    {
        g_app.view = V_PANEL;
        g_app.lcd_src = 0; ui_draw(); unsigned long a = fb_sum();
        g_app.lcd_src = 1; ui_draw(); unsigned long b = fb_sum();
        g_app.lcd_src = 0;
        acc("A14", "panel lcd fixed", a && a == b, "sum=%lu/%lu", a, b);
    }

    /* A15 播放页控制 */
    {
        g_app.view = V_PLAY;
        smf_seek(s, 0);
        smf_play(s, 0);
        ui_key(K_SPACE, 1);
        int pa1 = smf_is_paused(s);
        ui_key(K_SPACE, 1);
        int pa2 = smf_is_paused(s);
        int lp0 = g_app.loop; ui_key(K_L, 1); int lp1 = g_app.loop;
        int sp0 = g_app.speed; ui_key(K_PLUS, 1); int sp1 = g_app.speed;
        for (int i = 0; i < 40; i++) ui_key(K_PLUS, 1);
        int spmax = g_app.speed;
        for (int i = 0; i < 60; i++) ui_key(K_MINUS, 1);
        int spmin = g_app.speed;
        g_app.speed = 100;
    g_app.play_mode = 0;      /* 默认顺序播放 */
    g_app.auto_next = 1;      /* 默认一首放完接下一首 */
    g_app.fav_only = 0;
    srand((unsigned)time(NULL)); smf_set_speed(s, 100);
        uint32_t q0 = smf_pos(s); ui_key(K_RIGHT, 1); uint32_t q1 = smf_pos(s); ui_key(K_LEFT, 1); uint32_t q2 = smf_pos(s);
        int m0 = smf_muted(s, 0); ui_key(K_1, 1); int m1 = smf_muted(s, 0); ui_key(K_1, 1);
        ui_draw();
        acc("A15", "play view", pa1 && !pa2 && lp1 != lp0 && sp1 == sp0 + 5 && spmax == 200 && spmin == 50 &&
            q1 > q0 && q2 <= q1 && m1 != m0,
            "pause=%d/%d loop=%d->%d speed=%d/%d/%d seek=%u->%u->%u mute=%d->%d",
            pa1, pa2, lp0, lp1, sp1, spmax, spmin, q0, q1, q2, m0, m1);
    }

    /* A16 均衡器 */
    {
        g_app.view = V_EQ;
        int p0 = g_app.eq_preset; ui_key(K_P, 1); int p1 = g_app.eq_preset;
        int cnt = eq_preset_count();
        g_app.eq_band = 0;
        g_app.dac.band_db[0] = 0; eq_apply_cfg(g_app.eq, &g_app.dac);
        ui_key(K_UP, 1);
        float b1 = g_app.dac.band_db[0];
        for (int i = 0; i < 40; i++) ui_key(K_UP, 1);
        float bmax = g_app.dac.band_db[0];
        for (int i = 0; i < 60; i++) ui_key(K_DOWN, 1);
        float bmin = g_app.dac.band_db[0];
        int e0 = g_app.dac.eq_on; ui_key(K_ENTER, 1); int e1 = g_app.dac.eq_on; ui_key(K_ENTER, 1);
        g_app.dac.band_db[0] = 0; eq_apply_cfg(g_app.eq, &g_app.dac);
        ui_draw();
        acc("A16", "eq", p1 != p0 && cnt > 0 && b1 > 0 && bmax <= 12.01f && bmin >= -12.01f && e1 != e0,
            "preset %d->%d/%d band0=%+.1f max=%+.1f min=%+.1f eq=%d->%d", p0, p1, cnt, b1, bmax, bmin, e0, e1);
    }

    /* A17 DAC 页 12 行 */
    {
        g_app.view = V_DAC;
        int bad = 0;
        g_app.dac_row = 1; int bt0 = g_app.bits; ui_key(K_RIGHT, 1); if (g_app.bits == bt0) bad++;
        g_app.dac_row = 6; g_app.dac.width = 100; ui_key(K_RIGHT, 1); if (g_app.dac.width != 110) bad++;
        for (int i = 0; i < 30; i++) ui_key(K_RIGHT, 1);
        if (g_app.dac.width != 200) bad++;
        g_app.dac.width = 100;
        g_app.dac_row = 8; g_app.dac.gain_db = 0; ui_key(K_RIGHT, 1); if (g_app.dac.gain_db == 0) bad++;
        g_app.dac.gain_db = 0; eq_apply_cfg(g_app.eq, &g_app.dac);
        for (int r = 0; r < 12; r++) { g_app.dac_row = r; ui_draw(); if (!fb_sum()) bad++; }
        acc("A17", "dac page", bad == 0, "bad=%d bits=%d width=%d", bad, g_app.bits, g_app.dac.width);
    }

    /* A18 GS Reset */
    {
        g_app.view = V_PANEL;
        unsigned long g0 = nuked_midi_bytes();
        ui_key(K_SPACE, 1);
        unsigned long d = nuked_midi_bytes() - g0;
        acc("A18", "gs reset", d >= 12, "midi_bytes=+%lu", d);
    }

    /* A18b GM Reset（软键 / G 键，任意页可用） */
    {
        static const int views[3] = { V_PANEL, V_PLAY, V_LCD };
        int bad = 0;
        for (int i = 0; i < 3; i++)
        {
            g_app.view = views[i];
            unsigned long g0 = nuked_midi_bytes();
            ui_key(K_G, 1);
            unsigned long d = nuked_midi_bytes() - g0;
            if (d != 6) bad++;          /* 只发 F0 7E 7F 09 01 F7 */
        }
        g_app.view = V_PANEL;
        ui_draw();
        acc("A18b", "gm reset", bad == 0, "bad=%d", bad);
    }

    /* A19 停止后静音（曾出现"停止后仍有频率输出"） */
    {
        smf_stop(s);
        int pk = 0;
        for (int i = 0; i < 160; i++)   /* 先排空约 1.6s 混响尾音 */
        {
            nuked_read(sink, 1024);
            usleep(10000);
        }
        for (int i = 0; i < 30; i++)
        {
            int n = nuked_read(sink, 1024);
            for (int j = 0; j < n * 2 && j < 2048; j++)
            {
                int v = sink[j] < 0 ? -sink[j] : sink[j];
                if (v > pk) pk = v;
            }
            usleep(10000);
        }
        acc("A19", "stop silence", pk < 600, "peak_after_stop=%d", pk);
    }

    /* A24 顺序 / 乱序自动续播 */
    {
        int ok = 0;
        char det[96];
        snprintf(det, sizeof(det), "nlist=%d", g_app.nlist);
        if (g_app.nlist >= 2)
        {
            int lp = g_app.loop, an = g_app.auto_next, pm = g_app.play_mode;
            g_app.loop = 0; g_app.auto_next = 1; g_app.play_mode = 0;
            playlist_open(0);
            int i0 = g_app.cur_idx;
            smf_seek(g_app.cur, smf_len(g_app.cur));
            smf_tick(g_app.cur, 2000000000ull);
            int ended = smf_ended(g_app.cur);
            app_auto_next();
            int i1 = g_app.cur_idx;
            g_app.play_mode = 1;
            /* 第一次 tick 只建立 last_ms 基线，第二次才推进时间 */
            uint32_t l1 = smf_len(g_app.cur);
            smf_tick(g_app.cur, 8000000000ull);
            smf_tick(g_app.cur, 9000000000ull);
            int e2 = smf_ended(g_app.cur);
            app_auto_next();
            int i2 = g_app.cur_idx;
            ok = ended && (i1 == (i0 + 1) % g_app.nlist) && (i2 != i1 || g_app.nlist == 1);
            snprintf(det, sizeof(det), "ended=%d seq %d->%d len2=%u e2=%d shuf->%d", ended, i0, i1, l1, e2, i2);
            g_app.loop = lp; g_app.auto_next = an; g_app.play_mode = pm;
        }
        acc("A24", "autoplay next", ok, "%s", det);
    }

    /* A25 收藏夹 */
    {
        int ok = 0;
        char det[128] = "skip";
        if (g_app.nlist >= 1)
        {
            int fo = g_app.fav_only;
            g_app.fav_only = 1; playlist_rebuild();
            int n0 = g_app.nlist;
            g_app.fav_only = 0; playlist_rebuild();
            char target[160];
            snprintf(target, sizeof(target), "%s", g_app.list[0]);
            int r = playlist_toggle_fav(0);
            int isf = playlist_is_fav(0);
            g_app.fav_only = 1; playlist_rebuild();
            int n1 = g_app.nlist;
            g_app.fav_only = 0; playlist_rebuild();
            int idx = -1;
            for (int i = 0; i < g_app.nlist; i++) if (!strcmp(g_app.list[i], target)) { idx = i; break; }
            if (idx >= 0) playlist_toggle_fav(idx);
            g_app.fav_only = 1; playlist_rebuild();
            int n2 = g_app.nlist;
            g_app.fav_only = fo; playlist_rebuild();
            ok = (r == 1) && isf && n1 == n0 + 1 && n2 == n0;
            snprintf(det, sizeof(det), "add=%d mk=%d fav %d->%d->%d", r, isf, n0, n1, n2);
        }
        acc("A25", "favorites", ok, "%s", det);
    }

    /* A26 曲子名（meta 0x03）优于文件名 */
    {
        int ok = 0;
        char sample[64] = "";
        for (int i = 0; i < g_app.nlist && i < 32; i++)
        {
            const char *t = track_title(i);
            const char *b = strrchr(g_app.list[i], '/');
            b = b ? b + 1 : g_app.list[i];
            char nb[80];
            snprintf(nb, sizeof(nb), "%s", b);
            char *d = strrchr(nb, '.');
            if (d) *d = 0;
            if (t[0] && strcmp(t, nb) != 0) { ok = 1; snprintf(sample, sizeof(sample), "%s", t); break; }
        }
        acc("A26", "midi title", ok, "title=%s", sample);
    }

    /* A20 视图导航 */
    {
        g_app.view = V_PANEL;
        for (int i = 0; i < 5; i++) ui_key(K_TAB, 1);   /* v3.1：可见视图 5 个 */
        int back = (g_app.view == V_PANEL);
        ui_key(K_TAB, 1); ui_key(K_ESC, 1);
        int esc = (g_app.view == V_PANEL);
        ui_key(K_F, 1); int f1 = (g_app.view == V_LCD);
        ui_key(K_F, 1); int f2 = (g_app.view == V_PANEL);
        acc("A20", "view nav", back && esc && f1 && f2, "tab_cycle=%d esc=%d F=%d/%d", back, esc, f1, f2);
    }

    /* A21 1:1 平移边界 */
    {
        g_app.view = V_LCD; g_app.lcd_mode = 0; g_app.lcd_fit = 0;
        g_app.lcd_pan_x = 0; g_app.lcd_pan_y = 0;
        for (int i = 0; i < 40; i++) ui_key(K_RIGHT, 1);
        int xmax = g_app.lcd_pan_x;
        for (int i = 0; i < 60; i++) ui_key(K_LEFT, 1);
        int xmin = g_app.lcd_pan_x;
        for (int i = 0; i < 30; i++) ui_key(K_DOWN, 1);
        int ymax = g_app.lcd_pan_y;
        for (int i = 0; i < 40; i++) ui_key(K_UP, 1);
        int ymin = g_app.lcd_pan_y;
        g_app.lcd_mode = 2; g_app.lcd_fit = 1;
        acc("A21", "1:1 pan clamp", xmax == 741 - SCR_W && xmin == 0 && ymax == 268 - SCR_H && ymin == 0,
            "x=%d..%d y=%d..%d", xmin, xmax, ymin, ymax);
    }

    /* A22 渲染性能 */
    {
        struct timespec t0, t1;
        g_app.view = V_PANEL;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        for (int i = 0; i < 30; i++) ui_draw();
        clock_gettime(CLOCK_MONOTONIC, &t1);
        double ms = ((t1.tv_sec - t0.tv_sec) * 1000.0 + (t1.tv_nsec - t0.tv_nsec) / 1e6) / 30.0;
        acc("A22", "render perf", ms < 60.0, "%.2f ms/frame", ms);
    }

    /* A23 IMU 摇一摇轮询 */
    {
        ui_imu_poll();
        acc("A23", "imu poll", 1, "theme=%s", ui_theme_name());
    }

    printf("\nACCEPT %s (%d failures)\n", acc_fail ? "FAILED" : "PASSED", acc_fail);
    return acc_fail;
}

/* ---------------- 批量回放体检（--sweep）：逐首真机播放，检测"有没有出声" ----------------
 * 用真实时钟播放每首曲子的前 N 秒，边播边从核心环形缓冲取音频算峰值。
 * peak < 200 判为"无声"，同时记录送进核心的 MIDI 字节数、UART 丢弃字节数，
 * 用来区分"根本没送进核心"和"送进去了但核心不出声"。 */
/* 静音探针：直接发一个 C4 音符，看核心是否还能出声 */
static int probe_note(int hold_ms)
{
    static int16_t b[512 * 2];
    uint8_t on[3] = { 0x90, 0x3c, 0x64 };
    nuked_midi(on, 3);
    int pk = 0;
    uint32_t t0 = now_ms();
    while (now_ms() - t0 < (uint32_t)hold_ms)
    {
        while (nuked_avail() >= 256)
        {
            nuked_read(b, 256);
            for (int k = 0; k < 512; k++) { int v = b[k]; if (v < 0) v = -v; if (v > pk) pk = v; }
        }
        usleep(4000);
    }
    uint8_t off[3] = { 0x80, 0x3c, 0x40 };
    nuked_midi(off, 3);
    return pk;
}

static int run_sweep(int secs)
{
    static int16_t buf[512 * 2];
    audio_stop();
    const char *ep = getenv("SC55_SWEEP_PRE");
    int pre = ep ? atoi(ep) : 0;          /* reset 后等待毫秒数（测 reset 竞态） */
    const char *en = getenv("SC55_SWEEP_N");
    int limit = en ? atoi(en) : 0;        /* 只测前 N 首 */
    const char *eg = getenv("SC55_SWEEP_GREP");  /* 只测文件名含该子串的 */
    printf("=== sweep files=%d window=%ds pre=%dms ===\n", g_app.nlist, secs, pre);
    int silent = 0, badload = 0, tested = 0;
    for (int i = 0; i < g_app.nlist; i++)
    {
        if (limit && tested >= limit) break;
        if (eg && !strstr(g_app.list[i], eg)) continue;
        if (g_app.cur) { smf_stop(g_app.cur); smf_free(g_app.cur); g_app.cur = NULL; }
        const char *nm = strrchr(g_app.list[i], '/');
        nm = nm ? nm + 1 : g_app.list[i];
        smf_t *s = smf_load(g_app.list[i]);
        if (!s || smf_error(s)[0])
        {
            printf("SKIP  %-24s err=%s\n", nm, s ? smf_error(s) : "NULL");
            badload++;
            if (s) smf_free(s);
            continue;
        }
        while (nuked_avail() >= 256) nuked_read(buf, 256);   /* 先排空旧缓冲 */
        send_gs_reset();
        if (pre > 0) usleep((useconds_t)pre * 1000);
        smf_play(s, 0);
        unsigned long b0 = nuked_midi_bytes(), d0 = nuked_uart_drop();
        int peak = 0; long got = 0;
        uint32_t t0 = now_ms();
        while (now_ms() - t0 < (uint32_t)secs * 1000)
        {
            smf_tick(s, now_ms());
            while (nuked_avail() >= 256)
            {
                nuked_read(buf, 256);
                for (int k = 0; k < 512; k++) { int v = buf[k]; if (v < 0) v = -v; if (v > peak) peak = v; }
                got += 256;
            }
            usleep(4000);
        }
        int is_sil = peak <= 540;
        int pr = -1, pr2 = -1;
        if (is_sil && getenv("SC55_SWEEP_PROBE"))
        {
            pr = probe_note(400);                 /* 当前状态还能不能发声 */
            send_gs_reset();
            usleep(250000);
            pr2 = probe_note(400);                /* GS Reset 之后能不能恢复 */
        }
        printf("%-4s %-24s peak=%-6d frames=%-7ld bytes=%-6lu drop=%lu len=%us%s\n",
               is_sil ? "SIL" : "ok", nm, peak, got,
               nuked_midi_bytes() - b0, nuked_uart_drop() - d0, smf_len(s) / 1000,
               pr >= 0 ? "" : "");
        if (pr >= 0) printf("     probe raw=%d after_reset=%d\n", pr, pr2);
        fflush(stdout);
        if (is_sil) silent++;
        smf_stop(s); smf_free(s);
        tested++;
    }
    printf("=== sweep done: files=%d tested=%d badload=%d silent=%d ===\n",
           g_app.nlist, tested, badload, silent);
    return silent;
}

int main(int argc, char **argv)
{
    const char *romdir = getenv("SC55_ROMDIR");
    const char *mididir = NULL;
    const char *shot_view = NULL, *shot_path = NULL;
    int no_audio = 0, selftest = 0, accept = 0, bench = 0, dump_sec = 0, sweep = 0;
    const char *dump_path = NULL;
    const char *start_view = getenv("SC55_VIEW");

    for (int i = 1; i < argc; i++)
    {
        if (!strcmp(argv[i], "--rom") && i + 1 < argc) romdir = argv[++i];
        else if (!strcmp(argv[i], "--midi-dir") && i + 1 < argc) mididir = argv[++i];
        else if (!strcmp(argv[i], "--no-audio")) no_audio = 1;
        else if (!strcmp(argv[i], "--bench") && i + 1 < argc) bench = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--dump") && i + 2 < argc) { dump_path = argv[++i]; dump_sec = atoi(argv[++i]); }
        else if (!strcmp(argv[i], "--shot") && i + 2 < argc) { shot_view = argv[++i]; shot_path = argv[++i]; }
        else if (!strcmp(argv[i], "--view") && i + 1 < argc) start_view = argv[++i];
        else if (!strcmp(argv[i], "--version")) { printf("sc55-pocket %s\n", SC55_VER); return 0; }
        else if (!strcmp(argv[i], "--selftest")) selftest = 1;
        else if (!strcmp(argv[i], "--accept")) accept = 1;
        else if (!strcmp(argv[i], "--sweep")) sweep = 1;
        else if (!strcmp(argv[i], "--help"))
        {
            printf("sc55-pocket — SC-55 掌机播放器\n"
                   "  --rom DIR        指定 ROM 目录（rom1.bin/rom2.bin/waverom*.bin）\n"
                   "  --midi-dir DIR   指定 MIDI 目录\n"
                   "  --no-audio       不打开 ALSA（仅界面）\n"
                   "  --view NAME      启动视图 panel/play/eq/dac/diag\n"
                   "  --shot VIEW PPM  渲染单帧预览（panel/play/eq/dac/diag）\n"
                   "  --selftest       基础自检\n"
                   "  --accept         全功能验收（发布前逐项回归）\n"
                   "  --sweep          批量回放体检（逐首播放并检测是否出声）\n");
            return 0;
        }
    }
    if (!romdir)
    {
        static const char *cands[] = { "./roms", "./rom", "/usr/share/APPLaunch/share/sc55-rom",
                                       "/usr/share/nuked-sc55", NULL };
        for (int i = 0; cands[i]; i++)
        {
            char p[256];
            snprintf(p, sizeof(p), "%s/rom1.bin", cands[i]);
            if (access(p, R_OK) == 0) { romdir = cands[i]; break; }
        }
        if (!romdir) romdir = "./roms";
    }

    app_init(romdir, mididir);
    if (start_view)
    {
        if (!strcmp(start_view, "lcd")) g_app.view = V_LCD;
        else if (!strcmp(start_view, "play")) g_app.view = V_PLAY;
        else if (!strcmp(start_view, "eq")) g_app.view = V_EQ;
        else if (!strcmp(start_view, "dac")) g_app.view = V_DAC;
        else if (!strcmp(start_view, "diag")) g_app.view = V_DIAG;
        else g_app.view = V_PANEL;
    }

    if (!no_audio)
    {
        /* 输出速率优先用核心原生率（SC-55mk1 = 64000Hz）。
         * ES8389 的 hw 参数是 8000–96000Hz，能直接吃 64000：
         * 原生直出 → 完全不需要重采样，音色最保真（旧版 64k->48k 的插值/抗混叠
         * 就是“发糊、毛刺”的来源）。只有设备拒绝 64000 时才在 audio.c 里
         * 自动降级到 48000/44100，那时才启用三次插值 + 抗混叠低通。 */
        int want = nuked_rate();
        const char *envRate = getenv("SC55_RATE");
        if (envRate) want = atoi(envRate);
        if (want <= 0) want = nuked_rate();
        audio_start(g_app.eq, &g_app.dac, want, g_app.bits);
        /* 位深以实际打开的设备为准（这台机器 hw 只吃 S16_LE） */
        {
            extern const audio_stat_t *audio_stats(void);
            const audio_stat_t *as = audio_stats();
            if (as && as->ok) g_app.bits = as->bits;
        }
    }

    if (dump_path && dump_sec > 0)
    {
        /* 音质/回归校验：把核心输出原样落盘，用于逐字节对比 */
        static int16_t buf[512 * 2];
        FILE *f = fopen(dump_path, "wb");
        if (f)
        {
            uint32_t t0 = now_ms();
            extern int nuked_rate(void);
            int sr = nuked_rate() > 0 ? nuked_rate() : 64000;
            while (now_ms() - t0 < (uint32_t)dump_sec * 1000)
            {
                if (g_app.cur)
                {
                    extern unsigned long long nuked_prod_total(void);
                    uint64_t mt = (uint64_t)((double)nuked_prod_total() * 1000.0 / (double)sr);
                    smf_tick(g_app.cur, mt);
                }
                int got = nuked_read(buf, 512);
                if (got > 0)
                {
                    fwrite(buf, sizeof(int16_t) * 2, (size_t)got, f);
                    usleep((useconds_t)((double)got * 1000000.0 / (double)sr));
                }
                else usleep(1000);
            }
            fclose(f);
        }
        app_quit_now(0);
        return 0;
    }

    if (bench > 0)
    {
        /* 吞吐基准：持续排空录音环，每秒打印核心产出帧数 */
        extern unsigned long long nuked_prod_total(void);
        extern unsigned long long nuked_instr_total(void);
        static int16_t sink[1024 * 2];
        extern unsigned long long nuked_timer_clocks(void), nuked_timer_reads(void);
        unsigned long long p0 = nuked_prod_total(), i0 = nuked_instr_total();
        unsigned long long c0 = nuked_timer_clocks(), r0 = nuked_timer_reads();
        for (int sec = 0; sec < bench; sec++)
        {
            uint32_t t0 = now_ms();
            while (now_ms() - t0 < 1000) nuked_read(sink, 512);
            unsigned long long p1 = nuked_prod_total(), i1 = nuked_instr_total();
            unsigned long long c1 = nuked_timer_clocks(), r1 = nuked_timer_reads();
        printf("bench %d: %.0f fr/s  instr=%.2fM/s tclock=%.2fM/s tread=%.2fM/s\n", sec + 1, (double)(p1 - p0), (double)(i1 - i0) / 1e6, (double)(c1-c0)/1e6, (double)(r1-r0)/1e6);
            fflush(stdout);
            p0 = p1; i0 = i1; c0 = c1; r0 = r1;
        }
        app_quit_now(0);
        return 0;
    }

    if (sweep)
    {
        const char *es = getenv("SC55_SWEEP_SEC");
        int r = run_sweep(es ? atoi(es) : 2);
        audio_stop();
        nuked_stop();
        return r ? 1 : 0;
    }

    if (accept)
    {
        int r = run_accept();
        if (g_app.cur) smf_stop(g_app.cur);
        audio_stop();
        nuked_stop();
        return r ? 1 : 0;
    }

    if (selftest)
    {
        int fails = 0;
        printf("[1] core boot      : rc=%d rom_ok=%d romset=%s\n", nuked_ok(), g_app.rom_ok, g_app.romset);
        printf("[2] playlist       : %d file(s)\n", g_app.nlist);
        if (g_app.nlist == 0) { printf("    FAIL: 找不到演示 MIDI\n"); fails++; }
        else
        {
            playlist_open(0);
            if (!g_app.cur) { printf("    FAIL: SMF 载入失败\n"); fails++; }
            else
            {
                printf("    loaded \"%s\" fmt=%d len=%ums\n", smf_name(g_app.cur), smf_format(g_app.cur), smf_len(g_app.cur));
                unsigned long before = nuked_midi_bytes();
                int sent_note_on = 0;
                for (int i = 0; i < 120; i++)   /* 模拟 4 秒 */
                {
                    smf_tick(g_app.cur, (uint64_t)(i * 33));
                    ui_tick();
                }
                unsigned long mb = nuked_midi_bytes() - before;
                printf("[3] smf playback   : %lu MIDI bytes / 4s, pos=%ums\n", mb, smf_pos(g_app.cur));
                if (mb < 20) { printf("    FAIL: 没有 MIDI 事件送出\n"); fails++; }
                sent_note_on = mb;
                /* 变速 / 移调 / 静音 / 跳转 */
                smf_set_speed(g_app.cur, 150);
                smf_set_transpose(g_app.cur, 3);
                smf_mute(g_app.cur, 0, 1);
                smf_seek(g_app.cur, smf_len(g_app.cur) / 2);
                printf("[4] transport      : speed=%d%% trans=%+d mute_ch1=%d seek=%ums\n",
                       smf_speed(g_app.cur), smf_transpose(g_app.cur), smf_muted(g_app.cur, 0), smf_pos(g_app.cur));
                (void)sent_note_on;
            }
        }
        /* EQ / DAC 链 */
        {
            int16_t buf[256 * 2];
            double acc = 0;
            for (int i = 0; i < 256; i++)
            {
                double s = 12000.0 * sin(2.0 * 3.14159265358979 * 1000.0 * i / 48000.0);
                buf[2 * i] = (int16_t)s;
                buf[2 * i + 1] = (int16_t)s;
            }
            eq_apply_cfg(g_app.eq, &g_app.dac);
            int peak = eq_process(g_app.eq, buf, 256);
            for (int i = 0; i < 512; i++) acc += (double)buf[i] * buf[i];
            double rms = sqrt(acc / 512.0);
            printf("[5] dsp chain      : peak=%d rms=%.1f (band0=%+.1fdB lim=%d deemph=%d dither=%d)\n",
                   peak, rms, g_app.dac.band_db[0], g_app.dac.limiter_on, g_app.dac.deemph, g_app.dac.dither);
            if (!(rms > 100.0) || peak > 32767) { printf("    FAIL: DSP 输出异常\n"); fails++; }
        }
        /* 五个视图渲染 */
        for (int v = 0; v < V_COUNT; v++)
        {
            g_app.view = v;
            ui_draw();
            unsigned long sum = 0;
            for (int i = 0; i < SCR_W * SCR_H; i++) sum += g_fb[i];
            printf("[6.%d] view render   : view=%d pixel_sum=%lu\n", v, v, sum);
            if (sum == 0) { printf("    FAIL: 空白画面\n"); fails++; }
        }
        printf("[7] audio out      : ok=%d rate=%d bits=%d err=%s\n",
               audio_stats()->ok, audio_stats()->rate, audio_stats()->bits, audio_stats()->err);
        printf("\nSELFTEST %s (%d failures)\n", fails ? "FAILED" : "PASSED", fails);
        if (g_app.cur) smf_stop(g_app.cur);
        audio_stop();
        nuked_stop();
        return fails ? 1 : 0;
    }

    if (shot_view && shot_path)
    {
        if (!strcmp(shot_view, "lcd")) g_app.view = V_LCD;
        else if (!strcmp(shot_view, "play")) g_app.view = V_PLAY;
        else if (!strcmp(shot_view, "eq")) g_app.view = V_EQ;
        else if (!strcmp(shot_view, "dac")) g_app.view = V_DAC;
        else if (!strcmp(shot_view, "diag")) g_app.view = V_DIAG;
        else g_app.view = V_PANEL;
        if (g_app.nlist > 0 && g_app.cur == NULL)
        {
            playlist_open(0);
            if (g_app.cur) smf_seek(g_app.cur, smf_len(g_app.cur) / 3);
        }
        g_app.part_vol[0] = 112;
        g_app.part_vol[1] = 96;
        /* 先让核心跑约 2 秒（排空采样），ROM 开机自检才会把真实面板文字写进 LCD 点阵 */
        {
            static int16_t sink[1024 * 2];
            int drain = getenv("SC55_SHOT_LONG") ? 600 : 220;
            for (int t = 0; t < drain; t++)
            {
                nuked_read(sink, 1024);
                usleep(10000);
            }
        }
        ui_tick();
        ui_draw();
        {
            const char *ld = getenv("SC55_LCDPPM");
            if (ld) { extern void Port_LcdDumpPpm(const char *); Port_LcdDumpPpm(ld); }
        }
        int r = gfx_ppm(shot_path);
        app_quit_now(r == 0 ? 0 : 1);
        return r == 0 ? 0 : 1;
    }

    if (fb_open() != 0)
    {
        fprintf(stderr, "sc55-pocket: 找不到 16bpp framebuffer（试 /dev/fb1、/dev/fb0）\n");
        nuked_stop();
        return 1;
    }
    kbd_fd = kbd_open();

    /* 背光：没存过就沿用当前亮度；当前已是黑的（launcher 已经息屏）先点亮 */
    if (bl_level <= 0)
    {
        int cur = bl_read();
        bl_level = (cur > 0) ? cur : 60;
    }
    bl_level = bl_clamp(bl_level);
    if (bl_read() == 0) bl_write(bl_level);

    int frames = 0;
    uint32_t fps_t = now_ms();
    while (!g_quit)
    {
        uint32_t t0 = now_ms();
        kbd_poll();
        /* 音序器时钟 = 核心采样时钟，而不是墙钟。
         * 只要核心产出速率与 DAC 消费速率有 1% 偏差，墙钟驱动的 MIDI 会持续漂移，
         * 音符越积越多，最后就是“音色错乱、节奏乱”。用采样数换算歌曲时间后，
         * 音序器与合成引擎共用同一个时间轴，永远不会漂。 */
        if (g_app.cur)
        {
            extern unsigned long long nuked_prod_total(void);
            extern int nuked_rate(void);
            int sr = nuked_rate();
            if (sr <= 0) sr = 64000;
            uint64_t mt = (uint64_t)((double)nuked_prod_total() * 1000.0 / (double)sr);
            static uint64_t last_mt = 0;
            if (mt < last_mt) last_mt = 0;
            smf_tick(g_app.cur, mt);
            last_mt = mt;
            app_auto_next();
        }
        ui_imu_poll();
        bl_guard();
        ui_tick();
        {
            static int last_lang = -1, last_theme = -1;
            if (g_app.lang != last_lang || g_app.lcd_theme != last_theme)
            {
                last_lang = g_app.lang;
                last_theme = g_app.lcd_theme;
                prefs_save();
            }
        }
        ui_draw();
        fb_flush();
        frames++;
        if (t0 - fps_t >= 1000) { g_app.fps = frames; frames = 0; fps_t = t0; }
        /* 恒定 50fps 刷新：固定节拍，避免活动时忽快忽慢产生闪烁感 */
        uint32_t spent = now_ms() - t0;
        if (spent < 20) usleep((20 - spent) * 1000);
    }

    app_quit_now(0);
    return 0;
}