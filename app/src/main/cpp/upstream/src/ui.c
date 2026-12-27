/* ui.c — SC-55 掌机界面（320x170）：真机面板皮肤 + 播放器 + EQ + DAC + 诊断 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <math.h>
#include "ui.h"
#include "gfx.h"
#include "audio.h"
#include "core_api.h"
#include "i18n.h"
#include "imu.h"

app_t g_app;

/* ---- 所有绘制/提示文案自动过一遍语言表（未命中原样输出） ---- */
#define gfx_text(x, y, s, c)    gfx_text(x, y, i18n(s), c)
#define gfx_text2(x, y, s, c)   gfx_text2(x, y, i18n(s), c)
#define gfx_text_r(x, y, s, c)  gfx_text_r(x, y, i18n(s), c)
#define gfx_text_c(x, y, s, c)  gfx_text_c(x, y, i18n(s), c)
#define gfx_text_fit(x, y, s, mw, c)   gfx_text_fit(x, y, i18n(s), mw, c)
#define gfx_textr_fit(xr, y, s, mw, c) gfx_textr_fit(xr, y, i18n(s), mw, c)
#define gfx_textc_fit(xc, y, s, mw, c) gfx_textc_fit(xc, y, i18n(s), mw, c)

/* ---- LCD 实体配色主题（摇一摇 / C 键切换） ---- */
typedef struct {
    const char *name;      /* 显示名（走 i18n 表） */
    uint16_t    dark;      /* 暗端（点阵底色） */
    uint16_t    bright;    /* 亮端（点亮像素） */
    int         identity;  /* 1 = 不改色（原厂琥珀） */
} lcd_theme_t;

static const lcd_theme_t g_themes[LCD_THEME_COUNT] = {
    { "AMBER",       0, 0, 1 },
    { "JADE",        RGB565(0, 24, 10),    RGB565(126, 255, 150), 0 },
    { "ICE BLUE",    RGB565(6, 16, 30),    RGB565(150, 228, 255), 0 },
    { "VIOLET",      RGB565(18, 6, 32),    RGB565(206, 152, 255), 0 },
    { "CRIMSON",     RGB565(28, 4, 6),     RGB565(255, 118, 92),  0 },
    { "PAPER WHITE", RGB565(22, 22, 22),   RGB565(242, 240, 232), 0 },
    { "NEON PINK",   RGB565(14, 0, 20),    RGB565(255, 96, 220),  0 },
};

static uint16_t g_tlut[32];
static int      g_tlut_theme = -1;
static int      g_theme_gen;   /* 主题代次，供缓存失效 */

/* 预计算 32 级亮度 -> RGB565 查表 */
static void theme_prepare(void)
{
    if (g_tlut_theme == g_app.lcd_theme) return;
    const lcd_theme_t *t = &g_themes[g_app.lcd_theme % LCD_THEME_COUNT];
    int r0 = (t->dark >> 11) & 0x1f, g0 = (t->dark >> 5) & 0x3f, b0 = t->dark & 0x1f;
    int r1 = (t->bright >> 11) & 0x1f, g1 = (t->bright >> 5) & 0x3f, b1 = t->bright & 0x1f;
    for (int i = 0; i < 32; i++)
    {
        int r = r0 + (r1 - r0) * i / 31;
        int g = g0 + (g1 - g0) * i / 31;
        int b = b0 + (b1 - b0) * i / 31;
        g_tlut[i] = (uint16_t)((r << 11) | (g << 5) | b);
    }
    g_tlut_theme = g_app.lcd_theme;
    g_theme_gen++;
}

/* 源像素（BGRA）按主题亮度重映射 */
static inline uint16_t theme_px(uint32_t p)
{
    if (g_themes[g_app.lcd_theme % LCD_THEME_COUNT].identity)
        return RGB565(p & 0xff, (p >> 8) & 0xff, (p >> 16) & 0xff);
    int lum = (int)(p & 0xff) * 77 + (int)((p >> 8) & 0xff) * 150 + (int)((p >> 16) & 0xff) * 29;
    return g_tlut[(lum >> 11) & 31];
}

const char *ui_theme_name(void) { return g_themes[g_app.lcd_theme % LCD_THEME_COUNT].name; }

void ui_theme_set(int idx)
{
    idx %= LCD_THEME_COUNT;
    if (idx < 0) idx += LCD_THEME_COUNT;
    g_app.lcd_theme = idx;
    theme_prepare();
    toast(ui_theme_name());
}

void ui_theme_next(void) { ui_theme_set(g_app.lcd_theme + 1); }

void ui_lang_set(int lang)
{
    i18n_set(lang);
    g_app.lang = i18n_get();
    toast(g_app.lang ? "EN" : "中文");
}

void ui_lang_toggle(void) { ui_lang_set(g_app.lang ? 0 : 1); }

int ui_theme_get(void) { return g_app.lcd_theme % LCD_THEME_COUNT; }

/* 摇一摇换配色（每帧调用，内部带 900ms 冷却） */
void ui_imu_poll(void)
{
    if (!imu_ok()) return;
    if (imu_tick()) ui_theme_next();
}

/* ---------------- GM 音色名（截断到 10 字符，用于 LCD 显示） ---------------- */
static const char *gm_names[128] = {
    "Piano 1","Piano 2","Piano 3","Honky-tonk","E.Piano 1","E.Piano 2","Harpsichord","Clav.",
    "Celesta","Glockensp","Music Box","Vibraphone","Marimba","Xylophone","TubularBel","Dulcimer",
    "DrawOrg1","Perc.Org","Rock Org","ChurchOrg","Reed Organ","Accordion","Harmonica","TangoAcc",
    "NylonGtr","SteelGtr","Jazz Gtr","Clean Gtr","Mute Gtr","Overdrive","Dist.Gtr","GtrHarmo",
    "AcouBass","FingrBass","PickBass","Fretless","SlapBass1","SlapBass2","SynBass1","SynBass2",
    "Violin","Viola","Cello","ContraBass","TremoloStr","Pizzicato","Harp","Timpani",
    "StringEns1","StringEns2","SynString","ChoirAahs","VoiceOohs","SynVoice","Orch.Hit","Trumpet",
    "Trombone","Tuba","MuteTrumpt","FrenchHorn","BrassSect","SynBrass1","SynBrass2","Sax Soprano",
    "Sax Alto","Sax Tenor","SaxBaritone","Oboe","EnglishHrn","Bassoon","Clarinet","Piccolo",
    "Flute","Recorder","PanFlute","BlownBottl","Shakuhachi","Whistle","Ocarina","SquareLead",
    "Saw Lead","SynCalli","ChiffLead","Charang","VoiceLead","Fifths","Bass+Lead","NewAgePad",
    "Warm Pad","PolySynth","Choir Pad","Bowed Pad","Metal Pad","Halo Pad","Sweep Pad","Ice Rain",
    "Soundtrack","Crystal","Atmosphere","Brightness","Goblins","Echo Drops","Sci-Fi","Sitar",
    "Banjo","Shamisen","Koto","Kalimba","Bagpipe","Fiddle","Shanai","TinkleBell",
    "Agogo","SteelDrum","Woodblock","Taiko","MelodTom","SynthDrum","ReverseCym","GtrFretNz",
    "BreathNz","Seashore","Bird","Telephone","Helicopter","Applause","Gunshot","GS Drum",
};

static const char *gm_name(int prog)
{
    if (prog < 0) prog = 0;
    if (prog > 127) prog = 127;
    return gm_names[prog];
}

uint32_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000ull + ts.tv_nsec / 1000000ull);
}

void toast(const char *msg)
{
    snprintf(g_app.toast, sizeof(g_app.toast), "%s", msg);
    g_app.toast_ms = now_ms() + 1500;
}

/* toast 文案自动过语言表（放在函数定义之后，避免与函数名冲突） */
#define toast(s) toast(i18n(s))

/* ---------------- MIDI 输出到核心 ---------------- */
static void send3(uint8_t a, uint8_t b, uint8_t c)
{
    uint8_t m[3] = { a, b, c };
    nuked_midi(m, 3);
}
void send_gm_reset(void)
{
    /* GM1 System On：把核心拉回 GM 基线（16 声部、ch10 鼓、GM 音色映射） */
    static const uint8_t gm[] = { 0xf0,0x7e,0x7f,0x09,0x01,0xf7 };
    nuked_midi(gm, (int)sizeof(gm));
    toast("GM RST");
}
void send_gs_reset(void)
{
    /* 先 GM System On（给 GM 文件兜底），再 GS Reset —— GS 是超集，最后状态一定是
     * GS 模式：16 声部、ch10 鼓、混响/合唱按 GS 默认。顺序反了会退回 GM1，
     * 声部映射和效果器参数就跟文件里的 GS 设置对不上了。 */
    static const uint8_t gm[] = { 0xf0,0x7e,0x7f,0x09,0x01,0xf7 };
    static const uint8_t gs[] = { 0xf0,0x41,0x10,0x42,0x12,0x40,0x00,0x7f,0x00,0x41,0xf7 };
    nuked_midi(gm, (int)sizeof(gm));
    nuked_midi(gs, (int)sizeof(gs));
    toast("GS RST");
}
void send_all_notes_off(void)
{
    for (int ch = 0; ch < 16; ch++) { send3((uint8_t)(0xb0 | ch), 123, 0); }
}
static int part_ch(int part) { return (part == 10) ? 9 : (part < 10 ? part - 1 : part - 1); }
void send_part_volume(int part, int v) { send3((uint8_t)(0xb0 | part_ch(part)), 7, (uint8_t)v); }
void send_part_pan(int part, int v) { send3((uint8_t)(0xb0 | part_ch(part)), 10, (uint8_t)v); }
void send_part_reverb(int part, int v) { send3((uint8_t)(0xb0 | part_ch(part)), 91, (uint8_t)v); }
void send_part_chorus(int part, int v) { send3((uint8_t)(0xb0 | part_ch(part)), 93, (uint8_t)v); }
void send_part_key(int part, int semis)
{
    int ch = part_ch(part);
    int v = semis + 64;
    if (v < 0) v = 0;
    if (v > 127) v = 127;
    /* RPN 2 = Coarse Tuning */
    send3((uint8_t)(0xb0 | ch), 101, 0);
    send3((uint8_t)(0xb0 | ch), 100, 2);
    send3((uint8_t)(0xb0 | ch), 6, (uint8_t)v);
    send3((uint8_t)(0xb0 | ch), 38, 0);
    send3((uint8_t)(0xb0 | ch), 101, 127);
    send3((uint8_t)(0xb0 | ch), 100, 127);
}

/* ---------------- 通用绘制辅助 ---------------- */
static void panel_bg(void)
{
    gfx_vgrad(0, 12, SCR_W, 142, C_BODY_L, C_BODY_D);
    /* 细密横纹：模拟机身塑料拉丝 */
    for (int y = 14; y < 153; y += 3) gfx_hline(0, y, SCR_W, RGB565(54, 53, 50));
    gfx_hline(0, 12, SCR_W, RGB565(80, 78, 73));
    gfx_hline(0, 152, SCR_W, C_EDGE);
}

static void button_box(int x, int y, int w, int h, const char *label, int active, int small)
{
    uint16_t bg = active ? C_DARK : C_BODY_D;
    uint16_t fg = active ? C_ORANGE : C_TEXT;
    gfx_rrect(x, y, w, h, 2, C_EDGE, bg);
    gfx_hline(x + 1, y + 1, w - 2, active ? C_DARK2 : C_BODY_L);
    gfx_hline(x + 1, y + h - 2, w - 2, active ? C_DARK : RGB565(30, 30, 28));
    if (!label) return;
    const char *t = i18n(label);
    int fh = small ? 10 : 12;
    int tw = small ? gfx_textsw(t) : gfx_textw(t, 1);
    if (tw > w - 4) tw = w - 4;
    int ty = y + (h - fh) / 2;
    if (small) gfx_texts_fit(x + (w - tw) / 2, ty, t, w - 4, fg);
    else       gfx_text_fit(x + (w - tw) / 2, ty, t, w - 4, fg);
}

/* ---------------- 状态条 / 标签栏 ---------------- */
static void draw_topbar(int show_toast)
{
    gfx_fill(0, 0, SCR_W, 12, C_DARK);
    gfx_hline(0, 11, SCR_W, C_EDGE);
    const audio_stat_t *a = audio_stats();
    char buf[48];
    int x = 3;
    gfx_texts(x, 1, "SC-55", C_ORANGE);
    x += gfx_textsw("SC-55") + 5;
    gfx_texts(x, 1, "POCKET", C_TEXT_D);
    x += gfx_textsw("POCKET") + 7;
    if (a->ok) snprintf(buf, sizeof(buf), "%d/%db", a->rate, a->bits);
    else snprintf(buf, sizeof(buf), "no-dac");
    int rw = gfx_textsw(buf);
    gfx_textsr_fit(SCR_W - 4, 1, buf, SCR_W - 8, a->ok ? C_TEXT : C_ORANGE);
    snprintf(buf, sizeof(buf), "%s %s", g_app.rom_ok ? "ROM" : "NO-ROM", g_app.romset);
    gfx_texts_fit(x, 1, buf, SCR_W - 6 - rw - x - 6, g_app.rom_ok ? C_LED_G : C_LED_R);
    if (show_toast && g_app.toast[0] && now_ms() < g_app.toast_ms)
    {
        int w = gfx_textsw(g_app.toast) + 8;
        if (w > SCR_W - 8) w = SCR_W - 8;
        gfx_rrect(160 - w / 2, 13, w, 12, 3, C_DARK, C_DARK);
        gfx_textsc_fit(160, 14, g_app.toast, w - 6, C_ORANGE);
    }
}

/* 可见视图顺序：LCD 只在 F 全屏里出现，Tab / PageUp / PageDown 都按这 5 个循环 */
static const int VIEW_ORDER[5] = { V_PANEL, V_PLAY, V_EQ, V_DAC, V_DIAG };

static int view_step(int v, int dir)
{
    int i = 0;
    for (int k = 0; k < 5; k++) if (VIEW_ORDER[k] == v) i = k;
    i = (i + dir + 5) % 5;
    return VIEW_ORDER[i];
}

/* v3.1：LCD 不再单占一个 tab（F 一键全屏即可），5 个 tab 更宽松 */
static void draw_tabs(int active_view)
{
    static const char *names[5] = { "PANEL", "PLAY", "EQ", "DAC", "DIAG" };
    static const int    views[5] = { V_PANEL, V_PLAY, V_EQ, V_DAC, V_DIAG };
    gfx_fill(0, 154, SCR_W, 16, C_DARK);
    gfx_hline(0, 154, SCR_W, C_EDGE);
    int w = SCR_W / 5;
    for (int i = 0; i < 5; i++)
    {
        int x = i * w;
        int active = (views[i] == active_view) || (views[i] == V_PANEL && active_view == V_LCD);
        if (active) gfx_fill(x + 1, 155, w - 2, 14, C_DARK2);
        gfx_textc_fit(x + w / 2, 156, names[i], w - 6, active ? C_ORANGE : C_TEXT_D);
        if (active) gfx_fill(x + 10, 168, w - 20, 2, C_ORANGE);
    }
}

/* ---------------- LCD 窗口 ---------------- */
static void lcd_text_line(int x, int y, const char *s, uint16_t c)
{
    gfx_text(x, y, s, c);
}

static void lcd_player_page(int x, int y, int w, int h)
{
    gfx_fill(x, y, w, h, C_LCD_BG);
    for (int yy = 0; yy < h; yy += 2) gfx_hline(x, y + yy, w, RGB565(14, 22, 16));

    char l[4][20];
    for (int i = 0; i < 4; i++) l[i][0] = 0;
    smf_t *s = g_app.cur;
    int part = g_app.part;
    int vol = g_app.part_vol[part - 1];
    int pan = g_app.part_pan[part - 1];

    switch (g_app.lcd_page & 7)
    {
    case 0:
        snprintf(l[0], 20, "SC-55 CANVAS");
        snprintf(l[1], 20, "PART%02d %.8s", part, gm_name(0));
        snprintf(l[2], 20, "VOL%3d PAN %s", vol,
                 pan < 60 ? "L" : (pan > 68 ? "R" : "C"));
        if (s && smf_playing(s))
            snprintf(l[3], 20, "%s %02d:%02d", smf_is_paused(s) ? "PAUSE" : "PLAY ",
                     (int)(smf_pos(s) / 60000), (int)((smf_pos(s) / 1000) % 60));
        else
            snprintf(l[3], 20, "STOP READY");
        break;
    case 1:
        snprintf(l[0], 20, "== PART ==");
        for (int i = 0; i < 3; i++)
        {
            int q = ((part - 1 + i) % 16) + 1;
            snprintf(l[i + 1], 20, "P%02d %.6s%3d", q, gm_name(0), g_app.part_vol[q - 1]);
        }
        break;
    case 2:
        snprintf(l[0], 20, "== INST ==");
        for (int i = 0; i < 3; i++)
        {
            int q = ((part - 1 + i) % 16) + 1;
            snprintf(l[i + 1], 20, "P%02d %.9s", q, gm_name(0));
        }
        break;
    case 3:
        snprintf(l[0], 20, "== LEVEL ==");
        for (int i = 0; i < 3; i++)
        {
            int q = ((part - 1 + i) % 16) + 1;
            int n = g_app.part_vol[q - 1] / 13;
            char bar[12];
            for (int k = 0; k < 8; k++) bar[k] = k < n ? '|' : '.';
            bar[8] = 0;
            snprintf(l[i + 1], 20, "P%02d[%s]", q, bar);
        }
        break;
    case 4:
        snprintf(l[0], 20, "== PANPOT ==");
        for (int i = 0; i < 3; i++)
        {
            int q = ((part - 1 + i) % 16) + 1;
            int v = g_app.part_pan[q - 1];
            char tb[8];
            if (v < 60) snprintf(tb, sizeof(tb), "L%02d", 64 - v);
            else if (v > 68) snprintf(tb, sizeof(tb), "R%02d", v - 64);
            else snprintf(tb, sizeof(tb), "CNT");
            snprintf(l[i + 1], 20, "P%02d PAN %s", q, tb);
        }
        break;
    case 5:
        snprintf(l[0], 20, "== EFX ==");
        snprintf(l[1], 20, "REV%3d CHO%3d", g_app.part_rev[part - 1], g_app.part_cho[part - 1]);
        snprintf(l[2], 20, "SPEED %3d%%", g_app.speed);
        snprintf(l[3], 20, "TRANS %+3d", g_app.transpose);
        break;
    case 6:
        snprintf(l[0], 20, "== PLAYER ==");
        snprintf(l[1], 20, "SPEED %d%%", g_app.speed);
        snprintf(l[2], 20, "TRANS %+d", g_app.transpose);
        snprintf(l[3], 20, "LOOP %s", g_app.loop ? "ON" : "OFF");
        break;
    default:
        snprintf(l[0], 20, "== INFO ==");
        snprintf(l[1], 20, "ROM %.9s", g_app.rom_ok ? g_app.romset : "MISSING");
        snprintf(l[2], 20, "%dHz %dbit", audio_stats()->rate, audio_stats()->bits);
        snprintf(l[3], 20, "EQ%s DAC%s", g_app.dac.eq_on ? "ON " : "OFF", g_app.dac.limiter_on ? "ON" : "OF");
        break;
    }
    for (int i = 0; i < 4; i++)
    {
        if (!l[i][0]) continue;
        gfx_text2n(x + 3, y + 4 + i * 16, l[i], 13, i == 0 ? C_LCD_HI : C_LCD_AMB);
    }
}


/* 把 ALSA 设备长串压成 "CARD/DEV"，避免右对齐时压到左列文字 */
static void dev_short(const char *dev, char *out, size_t n)
{
    const char *c = strstr(dev, "CARD=");
    const char *d = strstr(dev, "DEV=");
    if (c)
    {
        c += 5;
        size_t k = 0;
        while (*c && *c != ',' && k < n - 1) out[k++] = *c++;
        out[k] = 0;
        /* 去掉 M5 常见的 "Audio" 尾巴 */
        if (k > 5 && strcmp(out + k - 5, "Audio") == 0) { k -= 5; out[k] = 0; }
        if (d)
        {
            size_t l = strlen(out);
            snprintf(out + l, n - l, "/%s", d + 4);
        }
        return;
    }
    snprintf(out, n, "%s", dev);
}

/* 整幅点阵显示：741x268 -> 247x89（1:3 面积合并）
 * LCD 是双色点阵（点之间有 1px 缝），"取中心像素"会周期性踩到缝隙 → 竖条纹闪烁；
 * 单纯平均又会糊成灰。这里按 3x3 块做二值多数表决再上色：既没有条纹，也没有插值糊边。 */
static void blit_lcd_win(int dx, int dy, int dw, int dh, int sx0, int sy0, int sw, int sh)
{
    int lw = 0, lh = 0, stride = 0;
    const uint32_t *px = nuked_lcd(&lw, &lh, &stride);
    if (!px || dw <= 0 || dh <= 0) return;
    if (sw <= 0 || sh <= 0) return;
    if (sx0 + sw > lw) sw = lw - sx0;
    if (sy0 + sh > lh) sh = lh - sy0;
    if (sw <= 0 || sh <= 0) return;
    /* 整帧亮度范围（抽样），用于把双色 LCD 归一化 */
    int lmin = 255 * 3, lmax = 0;
    for (int y = 0; y < lh; y += 7)
    {
        const uint32_t *row = px + (size_t)y * stride;
        for (int x = 0; x < lw; x += 7)
        {
            uint32_t p = row[x];
            int l = (int)(p & 0xff) + (int)((p >> 8) & 0xff) + (int)((p >> 16) & 0xff);
            if (l < lmin) lmin = l;
            if (l > lmax) lmax = l;
        }
    }
    if (lmax - lmin < 16) lmax = lmin + 16;
    /* 取两种颜色作为"暗/亮"端点（点阵是双色，用端点插值即可得到平滑抗锯齿缩放）
     * 面积平均 + 端点插值：不会像二值化那样把 5x5 点块之间的缝抹掉导致笔画糊成一片。 */
    uint32_t col_dark = 0, col_light = 0x00ffffff;
    int dmin = 1 << 30, dmax = -1;
    for (int y = 0; y < lh; y += 5)
    {
        const uint32_t *row = px + (size_t)y * stride;
        for (int x = 0; x < lw; x += 5)
        {
            uint32_t p = row[x];
            int l = (int)(p & 0xff) + (int)((p >> 8) & 0xff) + (int)((p >> 16) & 0xff);
            if (l < dmin) { dmin = l; col_dark = p; }
            if (l > dmax) { dmax = l; col_light = p; }
        }
    }
    uint8_t dr = col_dark & 0xff, dg = (col_dark >> 8) & 0xff, db = (col_dark >> 16) & 0xff;
    uint8_t lr = col_light & 0xff, lg = (col_light >> 8) & 0xff, lb = (col_light >> 16) & 0xff;
    for (int yy = 0; yy < dh; yy++)
    {
        int ys = sy0 + yy * sh / dh;
        int ye = sy0 + (yy + 1) * sh / dh;
        if (ye <= ys) ye = ys + 1;
        if (ye > lh) ye = lh;
        for (int xx = 0; xx < dw; xx++)
        {
            int xs = sx0 + xx * sw / dw;
            int xe = sx0 + (xx + 1) * sw / dw;
            if (xe <= xs) xe = xs + 1;
            if (xe > lw) xe = lw;
            unsigned ar = 0, ag = 0, ab = 0;
            int cnt = 0;
            for (int y = ys; y < ye; y++)
            {
                const uint32_t *row = px + (size_t)y * stride;
                for (int x = xs; x < xe; x++)
                {
                    uint32_t p = row[x];
                    ar += p & 0xff; ag += (p >> 8) & 0xff; ab += (p >> 16) & 0xff;
                    cnt++;
                }
            }
            if (!cnt) continue;
            int l = (int)((ar + ag + ab) / cnt);
            int t = (l - lmin) * 255 / (lmax - lmin);
            if (t < 0) t = 0; if (t > 255) t = 255;
            /* 轻微 S 曲线提对比，字口更实 */
            t = t < 128 ? (t * t / 128) : (255 - (255 - t) * (255 - t) / 128);
            uint32_t r = (uint32_t)(dr + (lr - dr) * t / 255);
            uint32_t g2 = (uint32_t)(dg + (lg - dg) * t / 255);
            uint32_t b2 = (uint32_t)(db + (lb - db) * t / 255);
            gfx_px(dx + xx, dy + yy, theme_px(r | (g2 << 8) | (b2 << 16)));
        }
    }
}

/* LCD 缓冲端点色 / 亮度范围 / 墨量图（全局，供各绘制路径共用） */
#define LCD_MAP_MAX 8192
static uint8_t  lcd_map[LCD_MAP_MAX];
static int      lcd_map_w, lcd_map_h;
static uint32_t lcd_col_dark, lcd_col_light;
static int      lcd_lmin, lcd_lmax;

/* 前置声明（实现分散在文件后部） */
static int      lcd_inkmap(void);
static int      lcd_avg_scale(int dx, int dy, int dw, int dh, int ss);
static uint16_t lcd_ink_color(uint32_t cd, uint32_t cl, uint8_t inkv);
static uint16_t lcd_glass(void);
static uint16_t lcd_mix(uint8_t inkv);
static void     blit_lcd_map2x(int x0, int y0);
static void     blit_lcd_crisp(int x0, int y0, int dw, int dh);
static void     blit_lcd_box(int x0, int y0, int dw, int dh);

/* ROM 缓冲的端点色与亮度范围（一次扫描，200ms 缓存）。
 * 1:1 直出不做任何重采样，只把原始像素的亮度换算成"墨量"再套主题配色，
 * 这样每个 ROM 像素仍然正好等于 1 个屏幕像素，点阵 5px 点 + 1px 缝原样保留。 */
static int lcd_endpoints(void)
{
    if (getenv("SC55_NOINK")) return 0;          /* 调试：模拟端点标定失败 */
    static unsigned long long ct = 0;
    int lw = 0, lh = 0, stride = 0;
    const uint32_t *px = nuked_lcd(&lw, &lh, &stride);
    if (!px || lw < 8 || lh < 8) return 0;
    if (ct && now_ms() - ct < 200) return 1;
    ct = now_ms();
    int lmin = 1 << 30, lmax = -1;
    uint32_t cd = 0, cl = 0x00ffffff;
    for (int y = 0; y < lh; y += 2)
    {
        const uint32_t *row = px + (size_t)y * stride;
        for (int x = 0; x < lw; x += 2)
        {
            uint32_t q = row[x];
            int l = (int)(q & 0xff) + (int)((q >> 8) & 0xff) + (int)((q >> 16) & 0xff);
            if (l < lmin) { lmin = l; cd = q; }
            if (l > lmax) { lmax = l; cl = q; }
        }
    }
    if (lmax - lmin < 16) return 0;
    lcd_lmin = lmin; lcd_lmax = lmax;
    lcd_col_dark = cd; lcd_col_light = cl;
    return 1;
}

static inline uint8_t lcd_ink_of(uint32_t q)
{
    int lo = lcd_lmin + (lcd_lmax - lcd_lmin) / 8;
    int hi = lcd_lmax - (lcd_lmax - lcd_lmin) / 8;
    if (hi <= lo) return 0;
    int l = (int)(q & 0xff) + (int)((q >> 8) & 0xff) + (int)((q >> 16) & 0xff);
    int ink = (hi - l) * 255 / (hi - lo);
    if (ink < 0) ink = 0;
    if (ink > 255) ink = 255;
    return (uint8_t)ink;
}

/* 1:1 原生像素直出（无缩放） */
static void blit_lcd_native(int dx, int dy, int dw, int dh, int sx0, int sy0)
{
    int lw = 0, lh = 0, stride = 0;
    const uint32_t *px = nuked_lcd(&lw, &lh, &stride);
    if (!px || !lcd_endpoints()) return;
    for (int yy = 0; yy < dh; yy++)
    {
        int sy = sy0 + yy;
        if (sy >= lh) break;
        const uint32_t *row = px + (size_t)sy * stride;
        for (int xx = 0; xx < dw; xx++)
        {
            int sx = sx0 + xx;
            if (sx >= lw) break;
            gfx_px(dx + xx, dy + yy,
                   lcd_ink_color(lcd_col_dark, lcd_col_light, lcd_ink_of(row[sx])));
        }
    }
}

/* 缩略图：整幅面板压成 mw x mh（点采样，不走缩放缓存），用于 1:1 模式定位视口 */
static void lcd_minimap(int mx, int my, int mw, int mh)
{
    int lw = 0, lh = 0, stride = 0;
    const uint32_t *px = nuked_lcd(&lw, &lh, &stride);
    if (!px || !lcd_endpoints()) return;
    for (int j = 0; j < mh; j++)
    {
        int y0 = j * lh / mh, y1 = (j + 1) * lh / mh;
        if (y1 <= y0) y1 = y0 + 1;
        for (int i = 0; i < mw; i++)
        {
            int x0 = i * lw / mw, x1 = (i + 1) * lw / mw;
            if (x1 <= x0) x1 = x0 + 1;
            /* 格内 3x3 均匀取样求平均墨量：整幅面板缩成 74x27 仍然看得出版式 */
            int acc = 0, cnt = 0;
            for (int k = 0; k < 3; k++)
            {
                int sy = y0 + (y1 - y0) * k / 3;
                if (sy >= lh) sy = lh - 1;
                const uint32_t *row = px + (size_t)sy * stride;
                for (int m = 0; m < 3; m++)
                {
                    int sx = x0 + (x1 - x0) * m / 3;
                    if (sx >= lw) sx = lw - 1;
                    acc += lcd_ink_of(row[sx]);
                    cnt++;
                }
            }
            int ink = cnt ? acc / cnt : 0;
            /* 缩略图里把淡墨压掉，只留版式骨架 */
            ink = ink < 60 ? 0 : (ink - 60) * 255 / 195;
            if (ink > 255) ink = 255;
            gfx_px(mx + i, my + j, lcd_ink_color(lcd_col_dark, lcd_col_light, (uint8_t)ink));
        }
    }
}

#define LCD_FULL_TOP   16
#define LCD_FULL_BOT   16          /* 底部标签栏高度 */
#define LCD_FULL_H     (SCR_H - LCD_FULL_TOP - LCD_FULL_BOT)   /* 138 */

/* LCD 全屏页
 *   默认 DOT 1:1 —— 每个 LCD 点直接 1 个屏幕像素（247x89），整幅面板可见、无缩放无糊
 *   P 键切 NATIVE —— 741x268 原始像素，1:1 裁切 + 方向键平移（看细节） */
/* 液晶页三种模式（全部全屏、无黑边）：
 *   0 = 全屏 1:1 原生像素（默认）：整屏 320x170 直接贴 ROM 缓冲，像素级精准，方向键平移
 *   1 = 铺满 cover：等比放大到铺满整屏，左右各裁一部分
 *   2 = 整幅 contain：完整显示 741x268，四周用 LCD 底色填充（不是黑边）
 */
/* 点阵墨量图（定义见文件后部） */
static int lcd_inkmap(void);
static int lcd_avg_scale(int dx, int dy, int dw, int dh, int ss);
static uint16_t lcd_ink_color(uint32_t cd, uint32_t cl, uint8_t inkv);
static uint16_t lcd_glass(void);
static int lcd_endpoints(void);
static inline uint8_t lcd_ink_of(uint32_t q);
static void lcd_minimap(int mx, int my, int mw, int mh);
static uint16_t lcd_mix(uint8_t inkv);
static void blit_lcd_map2x(int x0, int y0);
static void draw_lcdfull(void)
{
    int lw = 0, lh = 0, stride = 0;
    const uint32_t *px = nuked_lcd(&lw, &lh, &stride);
    if (!px || lw <= 8 || lh <= 8)
    {
        gfx_fill(0, 0, SCR_W, SCR_H, RGB565(12, 10, 8));
        gfx_textc_fit(SCR_W / 2, 78, "NO LCD BUFFER", SCR_W - 12, C_LED_R);
        return;
    }

    if (g_app.lcd_mode == 0)
    {
        int maxx = lw - SCR_W, maxy = lh - SCR_H;
        if (maxx < 0) maxx = 0;
        if (maxy < 0) maxy = 0;
        if (g_app.lcd_pan_x > maxx) g_app.lcd_pan_x = maxx;
        if (g_app.lcd_pan_y > maxy) g_app.lcd_pan_y = maxy;
        if (g_app.lcd_pan_x < 0) g_app.lcd_pan_x = 0;
        if (g_app.lcd_pan_y < 0) g_app.lcd_pan_y = 0;
        blit_lcd_native(0, 0, SCR_W, SCR_H, g_app.lcd_pan_x, g_app.lcd_pan_y);
        /* 视口位置细条（贴右/下边，2px） */
        int tw = SCR_W * SCR_W / lw, tx = SCR_W * g_app.lcd_pan_x / lw;
        int th = SCR_H * SCR_H / lh, ty = SCR_H * g_app.lcd_pan_y / lh;
        gfx_fill(0, SCR_H - 2, SCR_W, 2, RGB565(40, 34, 28));
        gfx_fill(tx, SCR_H - 2, tw, 2, C_ACCENT);
        /* 缩略图：平移/切模式后显示 2.5s，一眼看出当前视口在整幅面板里的位置 */
        if (now_ms() < g_app.lcd_hint_ms)
        {
            int mw = 74, mh = 27;
            int mx = SCR_W - mw - 6, my = 6;
            gfx_rrect(mx - 3, my - 3, mw + 6, mh + 6, 2, C_EDGE, RGB565(16, 17, 20));
            lcd_minimap(mx, my, mw, mh);
            int vx = mx + g_app.lcd_pan_x * mw / lw, vy = my + g_app.lcd_pan_y * mh / lh;
            int vw = SCR_W * mw / lw, vh = SCR_H * mh / lh;
            if (vw < 3) vw = 3;
            if (vh < 3) vh = 3;
            gfx_rect(vx, vy, vw, vh, C_ACCENT);
        }
        gfx_fill(SCR_W - 2, 0, 2, SCR_H, RGB565(40, 34, 28));
        gfx_fill(SCR_W - 2, ty, 2, th, C_ACCENT);
    }
    else if (g_app.lcd_mode == 1)
    {
        /* cover：取能铺满整屏的最大等比窗口 */
        int sw = lw, sh = lh;
        if ((long)lw * SCR_H > (long)lh * SCR_W) { sw = lh * SCR_W / SCR_H; }
        else { sh = lw * SCR_H / SCR_W; }
        if (sw < 1) sw = 1;
        if (sh < 1) sh = 1;
        blit_lcd_win(0, 0, SCR_W, SCR_H, (lw - sw) / 2, (lh - sh) / 2, sw, sh);
    }
    else if (g_app.lcd_mode == 3)
    {
        /* 点阵直出：整幅面板按 ROM 点阵 2x 上屏（每点 2x2 硬像素），1:1 无插值 */
        int lw0 = 0, lh0 = 0, st0 = 0;
        const uint32_t *p0 = nuked_lcd(&lw0, &lh0, &st0);
        (void)p0;
        {
            /* 246x88：741x268 的 1/3 面积，正好是 123x44 逻辑点的 2 倍，
             * 点缝也随源图保留下来，最接近真机特写的观感。 */
            int w2 = 246, h2 = 88;
            int ox = (SCR_W - w2) / 2, oy = (SCR_H - h2) / 2;
            gfx_fill(0, 0, SCR_W, SCR_H, lcd_glass());
            /* 黑框 + 玻璃厚重感 */
            gfx_rrect(ox - 6, oy - 5, w2 + 12, h2 + 10, 5, C_EDGE, RGB565(20, 17, 12));
            blit_lcd_crisp(ox, oy, w2, h2);
            /* 上/下留白做成琥珀光下的信息栏：曲名 + 进度/状态，中间夹着真机面板 */
            {
                const uint16_t dim = RGB565(198, 118, 30);
                const uint16_t hot = RGB565(255, 228, 176);
                if (oy > 12)
                {
                    gfx_fill(0, 0, SCR_W, oy, lcd_glass());
                    gfx_text(4, 5, "SC-55", dim);
                    const char *nm = (g_app.cur && smf_name(g_app.cur)[0]) ? smf_name(g_app.cur) : "-";
                    gfx_textr_fit(SCR_W - 4, 5, nm, SCR_W - 50, hot);
                }
                if (oy + h2 + 12 < SCR_H)
                {
                    char b[64];
                    gfx_fill(0, oy + h2, SCR_W, SCR_H - (oy + h2), lcd_glass());
                    if (g_app.cur)
                    {
                        uint32_t p = smf_pos(g_app.cur), l = smf_len(g_app.cur);
                        snprintf(b, sizeof(b), "%02d:%02d/%02d:%02d  %s",
                                 (int)(p / 60000), (int)((p / 1000) % 60),
                                 (int)(l / 60000), (int)((l / 1000) % 60),
                                 smf_playing(g_app.cur) ? (smf_is_paused(g_app.cur) ? "PAUSE" : "PLAY") : "STOP");
                    }
                    else snprintf(b, sizeof(b), "STOP");
                    gfx_text(4, oy + h2 + 12, b, dim);
                    gfx_textr_fit(SCR_W - 4, oy + h2 + 12, i18n("P MODE   F BACK"), SCR_W - 8, dim);
                }
            }
        }
    }
    else
    {
        /* contain：整幅缩放，四周填 LCD 底色（与点阵底色一致，看不出边框） */
        int dw = SCR_W, dh = lw ? (int)((long)lh * SCR_W / lw) : SCR_H;
        if (dh > SCR_H) { dh = SCR_H; dw = (int)((long)lw * SCR_H / lh); }
        int ox = (SCR_W - dw) / 2, oy = (SCR_H - dh) / 2;
        /* 面积平均 + 死区 + 对比拉伸：整幅面板铺满可用高度，没有摩尔纹也不糊。
         * 先缩放出图（顺带标定玻璃底色），再补两侧/上下的同色留白，避免黑边。 */
        blit_lcd_box(ox, oy, dw, dh);
        if (oy > 0) gfx_fill(0, 0, SCR_W, oy, lcd_glass());
        if (oy + dh < SCR_H) gfx_fill(0, oy + dh, SCR_W, SCR_H - (oy + dh), lcd_glass());
        /* 上下留白只做机身丝印与状态，不重复叠加两套文字 */
        {
            const uint16_t dim = RGB565(198, 118, 30);
            const uint16_t hot = RGB565(255, 228, 176);
            if (oy > 12)
            {
                gfx_text(4, 5, "SC-55", dim);
                const char *nm = (g_app.cur && smf_name(g_app.cur)[0]) ? smf_name(g_app.cur) : "-";
                gfx_textr_fit(SCR_W - 4, 5, nm, SCR_W - 50, hot);
            }
            if (SCR_H - (oy + dh) >= 14)
            {
                char b[64];
                if (g_app.cur)
                {
                    uint32_t p = smf_pos(g_app.cur), l = smf_len(g_app.cur);
                    snprintf(b, sizeof(b), "%02d:%02d/%02d:%02d  %s",
                             (int)(p / 60000), (int)((p / 1000) % 60),
                             (int)(l / 60000), (int)((l / 1000) % 60),
                             smf_playing(g_app.cur) ? (smf_is_paused(g_app.cur) ? "PAUSE" : "PLAY") : "STOP");
                }
                else snprintf(b, sizeof(b), "STOP");
                gfx_text(4, SCR_H - 14, b, dim);
                gfx_textr_fit(SCR_W - 4, SCR_H - 14, i18n("P MODE   F BACK"), SCR_W - 8, dim);
            }
        }
    }

    /* 操作提示：进入页面或平移后显示 2.5s 自动隐藏 */
    if (now_ms() < g_app.lcd_hint_ms)
    {
        const char *h = g_app.lcd_mode == 0 ? i18n("方向键 平移   P 模式   F 返回")
                                            : i18n("P 模式   F 返回");
        int w = gfx_textw(h, 1) + 10;
        if (w > SCR_W - 8) w = SCR_W - 8;
        gfx_rrect((SCR_W - w) / 2, SCR_H - 15, w, 14, 3, C_EDGE, RGB565(16, 17, 20));
        gfx_textc_fit(SCR_W / 2, SCR_H - 14, h, w - 6, C_TEXT);
    }
}

static void blit_lcd_int(int dx, int dy, int dw, int dh, int sx0, int sy0, int factor)
{
    int lw = 0, lh = 0, stride = 0;
    nuked_lcd(&lw, &lh, &stride);
    (void)factor;
    blit_lcd_win(dx, dy, dw, dh, sx0, sy0, lw - sx0, lh - sy0);
}

/* 点阵直出：1 个 LCD 点 = 1 个屏幕像素
 * ROM 缓冲是「5x5 点 + 1px 缝」的 6px 网格（首点中心在 3+6k）。以前把 741x268 整幅
 * 面积平均缩到 176x64，点块正好落在非整数倍上 → 笔画忽粗忽细、缝隙变成锯齿，看起来
 * 像「放大发毛」。这里只采每个点中心的 5x5 本体（不碰缝），一格出 1 像素：
 * 741/268 → 123x44 点，1:1 落在屏幕上，笔画粗细完全均匀，边缘就是硬像素，没有插值糊。 */
/* 把 ROM 的 741x268 点阵缓冲压成"每格墨量"图。
 * 几何（实测）：点本体 5x5 实心，格距 6px，x 相位 3、y 相位 5。
 * 一格 6x6 正好一个点周期 → 整格统计不会踩在缝上，字符换行/偏移半格也不走样。 */
static int lcd_inkmap(void)
{
    int lw = 0, lh = 0, stride = 0;
    const uint32_t *px = nuked_lcd(&lw, &lh, &stride);
    if (!px || lw < 12 || lh < 12) return 0;
    const int cell = 6, phx = 3, phy = 5;
    int ndx = (lw - phx) / cell, ndy = (lh - phy) / cell;
    if (ndx <= 0 || ndy <= 0 || ndx * ndy > LCD_MAP_MAX) return 0;

    /* 端点色：点墨 / 点底 */
    int dmin = 1 << 30, dmax = -1;
    uint32_t cd = 0, cl = 0x00ffffff;
    for (int r = 0; r < ndy; r++)
    {
        const uint32_t *row = px + (size_t)(phy + r * cell) * stride;
        for (int c = 0; c < ndx; c++)
        {
            uint32_t q = row[phx + c * cell];
            int l = (int)(q & 0xff) + (int)((q >> 8) & 0xff) + (int)((q >> 16) & 0xff);
            if (l < dmin) { dmin = l; cd = q; }
            if (l > dmax) { dmax = l; cl = q; }
        }
    }
    if (dmax - dmin < 16) return 0;
    int mid = (dmin + dmax) / 2;

    for (int r = 0; r < ndy; r++)
    {
        int cy = phy + r * cell;
        for (int c = 0; c < ndx; c++)
        {
            int cx = phx + c * cell;
            int cnt = 0, dark = 0;
            for (int y = cy; y < cy + cell && y < lh; y++)
            {
                const uint32_t *row = px + (size_t)y * stride;
                for (int x = cx; x < cx + cell && x < lw; x++)
                {
                    uint32_t q = row[x];
                    int l = (int)(q & 0xff) + (int)((q >> 8) & 0xff) + (int)((q >> 16) & 0xff);
                    if (l < mid) dark++;
                    cnt++;
                }
            }
            int inkv = cnt ? dark * 255 / cnt : 0;
            /* gamma 提亮：主字符是整格墨 → 实心；ROM 里的小号标签用半格点 → 淡墨但看得见 */
            inkv = (int)(255.0 * pow(inkv / 255.0, 0.62));
            lcd_map[r * ndx + c] = (uint8_t)inkv;
        }
    }
    lcd_map_w = ndx; lcd_map_h = ndy;
    lcd_col_dark = cd; lcd_col_light = cl;
    return 1;
}

static uint16_t lcd_mix(uint8_t inkv)
{
    int r2 = (int)((lcd_col_light & 0xff)         + ((int)(lcd_col_dark & 0xff)         - (int)(lcd_col_light & 0xff))         * inkv / 255);
    int g2 = (int)(((lcd_col_light >> 8) & 0xff)  + ((int)((lcd_col_dark >> 8) & 0xff)  - (int)((lcd_col_light >> 8) & 0xff))  * inkv / 255);
    int b2 = (int)(((lcd_col_light >> 16) & 0xff) + ((int)((lcd_col_dark >> 16) & 0xff) - (int)((lcd_col_light >> 16) & 0xff)) * inkv / 255);
    return theme_px((uint32_t)r2 | ((uint32_t)g2 << 8) | ((uint32_t)b2 << 16));
}

/* LCD 上色：玻璃底 = 主题亮端，墨 = 主题暗端。
 * 以前是拿 ROM 缓冲里的原始色过 theme_px（按绝对亮度查表），ROM 的"底"亮度偏低，
 * 落到查表中间段 → 深红底配黑字，对比度很差。改成直接用主题两端色做插值，
 * 每个主题就是一块真实 LCD 玻璃色，对比度恒定；AMBER 主题保留原厂琥珀色。 */
static uint16_t lcd_ink_color(uint32_t cd, uint32_t cl, uint8_t inkv)
{
    const lcd_theme_t *t = &g_themes[g_app.lcd_theme % LCD_THEME_COUNT];
    if (t->identity)
    {
        int r2 = (int)((cl & 0xff)         + ((int)(cd & 0xff)         - (int)(cl & 0xff))         * inkv / 255);
        int g2 = (int)(((cl >> 8) & 0xff)  + ((int)((cd >> 8) & 0xff)  - (int)((cl >> 8) & 0xff))  * inkv / 255);
        int b2 = (int)(((cl >> 16) & 0xff) + ((int)((cd >> 16) & 0xff) - (int)((cl >> 16) & 0xff)) * inkv / 255);
        return RGB565(r2, g2, b2);
    }
    int r1 = (t->bright >> 11) & 0x1f, g1 = (t->bright >> 5) & 0x3f, b1 = t->bright & 0x1f;
    int r0 = (t->dark >> 11) & 0x1f,   g0 = (t->dark >> 5) & 0x3f,   b0 = t->dark & 0x1f;
    int r = (r1 * (255 - inkv) + r0 * inkv) / 255;
    int g = (g1 * (255 - inkv) + g0 * inkv) / 255;
    int b = (b1 * (255 - inkv) + b0 * inkv) / 255;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

/* 玻璃底色（窗框/留白用） */
static uint16_t lcd_glass(void)
{
    /* 真机那块液晶是嵌在深棕黑机身里的：不管 LCD 主题换成什么，外围机身都不变色 */
    return RGB565(26, 18, 11);
}

/* 全幅面积平均缩放：整块 LCD 缓冲 → dw x dh。
 * SC-55 面板里同屏混着两套点阵（主字符 5px 点/步进 6，小标签 2px 点/步进 3），
 * 任何固定格子采样都会吃掉其中一套（小标签整行消失）——所以这里不做格子对齐，
 * 而是每个输出像素对其源矩形做 ss x ss 子采样求平均，再把墨量做对比度拉伸 +
 * gamma，小标签能保住、主字符也不会发毛，缩放比例两轴一致，不失真。 */
static int lcd_avg_scale(int dx, int dy, int dw, int dh, int ss)
{
    int lw = 0, lh = 0, stride = 0;
    const uint32_t *px = nuked_lcd(&lw, &lh, &stride);
    if (!px || lw < 8 || lh < 8 || dw <= 0 || dh <= 0) return 0;

    /* 缩放很贵（每像素 ss^2 次采样），LCD 内容一秒才变几次 → 结果缓存 60ms 复用 */
    static uint16_t cachebuf[320 * 170];
    static int cw = 0, ch = 0;
    static unsigned long long ct = 0;
    if (dw <= 320 && dh <= 170 && ct && cw == dw && ch == dh && now_ms() - ct < 60)
    {
        for (int y = 0; y < dh; y++)
            for (int x = 0; x < dw; x++)
                gfx_px(dx + x, dy + y, cachebuf[y * dw + x]);
        return 1;
    }
    ct = now_ms(); cw = dw; ch = dh;

    /* 底/墨两端亮度（用整幅统计，比单点采样稳） */
    long long sum = 0; int n = 0, lmin = 1 << 30, lmax = -1;
    for (int y = 0; y < lh; y += 2)
    {
        const uint32_t *row = px + (size_t)y * stride;
        for (int x = 0; x < lw; x += 2)
        {
            uint32_t q = row[x];
            int l = (int)(q & 0xff) + (int)((q >> 8) & 0xff) + (int)((q >> 16) & 0xff);
            sum += l; n++;
            if (l < lmin) lmin = l;
            if (l > lmax) lmax = l;
        }
    }
    if (n == 0 || lmax - lmin < 16) return 0;
    int lo = lmin + (lmax - lmin) / 8;      /* 墨 */
    int hi = lmax - (lmax - lmin) / 8;      /* 底 */
    if (hi <= lo) return 0;
    int range = hi - lo;

    uint32_t cd = 0, cl = 0x00ffffff;
    {   /* 端点色 */
        int dl = 1 << 30, hl = -1;
        for (int y = 0; y < lh; y += 3)
        {
            const uint32_t *row = px + (size_t)y * stride;
            for (int x = 0; x < lw; x += 3)
            {
                uint32_t q = row[x];
                int l = (int)(q & 0xff) + (int)((q >> 8) & 0xff) + (int)((q >> 16) & 0xff);
                if (l <= lo) { if (l < dl) { dl = l; cd = q; } }
                if (l >= hi) { if (l > hl) { hl = l; cl = q; } }
            }
        }
        if (hl < 0 || dl == (1 << 30)) return 0;
        lcd_col_dark = cd; lcd_col_light = cl;   /* 供 lcd_glass() 等取玻璃底色 */
    }

    for (int oy = 0; oy < dh; oy++)
    {
        int y0 = (int)((long long)oy * lh / dh), y1 = (int)((long long)(oy + 1) * lh / dh);
        if (y1 <= y0) y1 = y0 + 1;
        for (int ox = 0; ox < dw; ox++)
        {
            int x0 = (int)((long long)ox * lw / dw), x1 = (int)((long long)(ox + 1) * lw / dw);
            if (x1 <= x0) x1 = x0 + 1;
            int acc = 0, cnt = 0, dark = 0;
            int sy = y0, ey = y1, sx = x0, ex = x1;
            int stepy = (ey - sy) / ss; if (stepy < 1) stepy = 1;
            int stepx = (ex - sx) / ss; if (stepx < 1) stepx = 1;
            for (int y = sy; y < ey; y += stepy)
            {
                const uint32_t *row = px + (size_t)y * stride;
                for (int x = sx; x < ex; x += stepx)
                {
                    uint32_t q = row[x];
                    int ll = (int)(q & 0xff) + (int)((q >> 8) & 0xff) + (int)((q >> 16) & 0xff);
                    acc += ll;
                    if (ll < lo + range / 2) dark++;
                    cnt++;
                }
            }
            if (!cnt) continue;
            /* 块内平均后按墨量映射（保留灰阶过渡：原机 LCD 本身是 4 阶灰度，
             * 二值化会让 2px 小字（底部声部号）粘连，反而更难读，实测已回退）。 */
            int l = acc / cnt;
            int ink = (hi - l) * 255 / range;
            if (ink < 0) ink = 0;
            if (ink > 255) ink = 255;
            /* 死区：ROM 缓冲的空白区本身带点阵网格纹理，4.2:1 缩小会出摩尔纹 */
            ink = (ink <= 40) ? 0 : (ink - 40) * 255 / 215;
            if (ink > 255) ink = 255;
            /* gamma 0.82（原 0.72 偏淡）：墨色更实，但保留中间阶，小字不粘连 */
            ink = (int)(255.0 * pow(ink / 255.0, 0.82));
            {
                uint16_t col = lcd_ink_color(cd, cl, (uint8_t)ink);
                cachebuf[oy * dw + ox] = col;
                gfx_px(dx + ox, dy + oy, col);
            }
        }
    }
    return 1;
}

/* 面板小窗 / 点阵直出：把 741x268 归约成"逻辑点阵"（123x44，每格 6px），
 * 再按最近邻铺到目标区域。整幅面积平均会把点与点之间的缝糊掉，看着像细字体；
 * 逐点判墨后每个点是一块实心方块，才是真机液晶那种"点阵块"观感。 */
static void blit_lcd_dotgrid(int dx, int dy, int dw, int dh, int force_grey)
{
    if (!lcd_inkmap()) return;
    const int ndx = lcd_map_w, ndy = lcd_map_h;
    if (ndx <= 0 || ndy <= 0) return;
    for (int y = 0; y < dh; y++)
    {
        int r = y * ndy / dh;
        if (r >= ndy) r = ndy - 1;
        for (int x = 0; x < dw; x++)
        {
            int c = x * ndx / dw;
            if (c >= ndx) c = ndx - 1;
            uint8_t ink = lcd_map[r * ndx + c];
            if (!force_grey)
            {
                /* 二值化 + 一档"半墨"给小标签，保留点阵硬边 */
                if (ink >= 150) ink = 255;
                else if (ink >= 70) ink = 150;
                else ink = 0;
            }
            gfx_px(dx + x, dy + y, lcd_mix(ink));
        }
    }
}

/* 真机观感的降采样：把 741x268 的源光栅按目标像素对应的 3x3 源块做多数表决，
 * 输出只有"点亮/不点亮"两级。好处是
 *   1) 点与点之间 1px 的缝原样保留 → 屏幕上能看见真机那种点阵网格；
 *   2) 笔画是硬边方块，不再是面积平均出来的灰阶细线；
 *   3) 小号丝印标签（2px 点）靠多数表决仍能保住轮廓。 */
/* 整幅等比缩小（box filter）：741x268 的每个源像素按面积权重落到目标像素上，
 * 不做阈值、不做锐化，也不改布局与字号 —— 就是"把这块屏原样缩到 320 宽"。
 * 点亮程度用源像素亮度换成墨量，再套主题色；原厂琥珀主题直接输出源色。 */
static void blit_lcd_box(int x0, int y0, int dw, int dh)
{
    int lw = 0, lh = 0, stride = 0;
    const uint32_t *px = nuked_lcd(&lw, &lh, &stride);
    if (!px || lw < 8 || lh < 8 || dw < 2 || dh < 2) return;
    /* 原厂琥珀主题直接输出 ROM 源色，不需要任何端点标定；
     * 其它主题才需要端点色，而且标定失败也照样出图（退回源色）——
     * 以前这里把 lcd_inkmap() 当硬门，一旦某一帧的 6px 网格采不到对比
     * （LCD 只剩大片底色，比如刚清屏/只显示一行字），整块液晶就变成空白，
     * 而全屏页因为走的是另一条不依赖网格的路径反而正常。 */
    const int ident = g_themes[g_app.lcd_theme % LCD_THEME_COUNT].identity;
    const int mapped = ident ? 1 : lcd_endpoints();
    for (int y = 0; y < dh; y++)
    {
        int sy0 = y * lh / dh, sy1 = (y + 1) * lh / dh;
        if (sy1 <= sy0) sy1 = sy0 + 1;
        for (int x = 0; x < dw; x++)
        {
            int sx0 = x * lw / dw, sx1 = (x + 1) * lw / dw;
            if (sx1 <= sx0) sx1 = sx0 + 1;
            unsigned ar = 0, ag = 0, ab = 0, n = 0;
            for (int sy = sy0; sy < sy1 && sy < lh; sy++)
            {
                const uint32_t *row = px + (size_t)sy * stride;
                for (int sx = sx0; sx < sx1 && sx < lw; sx++)
                {
                    const uint32_t q = row[sx];
                    ar += q & 0xff; ag += (q >> 8) & 0xff; ab += (q >> 16) & 0xff; n++;
                }
            }
            if (!n) continue;
            const unsigned r = ar / n, g = ag / n, b = ab / n;
            uint16_t col;
            if (ident || !mapped)
                col = RGB565((int)r, (int)g, (int)b);      /* 原厂琥珀（或标定失败）：源色直出 */
            else
                col = lcd_mix(lcd_ink_of((uint32_t)r | ((uint32_t)g << 8) | ((uint32_t)b << 16)));
            gfx_px(x0 + x, y0 + y, col);
        }
    }
}

static void blit_lcd_crisp(int x0, int y0, int dw, int dh)
{
    int lw = 0, lh = 0, stride = 0;
    const uint32_t *px = nuked_lcd(&lw, &lh, &stride);
    if (!px || lw < 8 || lh < 8 || dw < 2 || dh < 2) return;
    /* 按主题判断是否为原厂琥珀；非原厂配色用主题自身两端色插值，
     * 都不再依赖"这一帧有没有标定出端点色"，避免标定失败时整屏空白。 */
    const int ident = g_themes[g_app.lcd_theme % LCD_THEME_COUNT].identity;
    const uint16_t cLit = ident ? RGB565(8, 5, 2)        : lcd_ink_color(0, 0, 255);
    const uint16_t cMid = ident ? RGB565(214, 122, 22)   : lcd_ink_color(0, 0, 150);
    const uint16_t cBg  = ident ? RGB565(255, 154, 26)   : lcd_ink_color(0, 0, 0);
    for (int y = 0; y < dh; y++)
    {
        int sy0 = y * lh / dh, sy1 = (y + 1) * lh / dh;
        if (sy1 <= sy0) sy1 = sy0 + 1;
        for (int x = 0; x < dw; x++)
        {
            int sx0 = x * lw / dw, sx1 = (x + 1) * lw / dw;
            if (sx1 <= sx0) sx1 = sx0 + 1;
            int lit = 0, mid = 0, tot = 0;
            for (int sy = sy0; sy < sy1 && sy < lh; sy++)
            {
                const uint32_t *row = px + (size_t)sy * stride;
                for (int sx = sx0; sx < sx1 && sx < lw; sx++)
                {
                    const uint32_t q = row[sx];
                    const unsigned lum = (((q & 0xff) * 77 + ((q >> 8) & 0xff) * 151 + ((q >> 16) & 0xff) * 28) >> 8);
                    tot++;
                    if (lum < 80) lit++;
                    else if (lum < 165) mid++;     /* 未点亮的电平格 / 熄灭点：淡橙网格 */
                }
            }
            uint16_t col = cBg;
            if (tot && lit * 4 >= tot) col = cLit;
            else if (tot && mid * 4 >= tot) col = cMid;
            gfx_px(x0 + x, y0 + y, col);
        }
    }
}

static void blit_lcd_dots(int dx, int dy, int dw, int dh)
{
    blit_lcd_dotgrid(dx, dy, dw, dh, 0);
}

/* 液晶页"点阵直出"：同一张墨量图 2x 放大（每点 2x2 硬像素），
 * 整幅面板 246x88 落在屏上，零插值、零锯齿，缝隙也不会被采样出来。 */
static void blit_lcd_map2x(int x0, int y0)
{
    if (!lcd_inkmap()) return;
    int ndx = lcd_map_w, ndy = lcd_map_h;
    for (int r = 0; r < ndy; r++)
        for (int c = 0; c < ndx; c++)
        {
            uint16_t col = lcd_mix(lcd_map[r * ndx + c]);
            int x = x0 + c * 2, y = y0 + r * 2;
            gfx_px(x, y, col); gfx_px(x + 1, y, col);
            gfx_px(x, y + 1, col); gfx_px(x + 1, y + 1, col);
        }
}

static void draw_lcd(int x, int y, int w, int h)
{
    gfx_fill(x - 3, y - 3, w + 6, h + 6, C_EDGE);
    gfx_rect(x - 2, y - 2, w + 4, h + 4, RGB565(70, 68, 62));

    int lw = 0, lh = 0, stride = 0;
    const uint32_t *px = nuked_lcd(&lw, &lh, &stride);
    if (getenv("SC55_LCDDUMP") && px)
    {
        static int once = 0;
        if (!once)
        {
            once = 1;
            FILE *f = fopen(getenv("SC55_LCDDUMP"), "wb");
            if (f)
            {
                fprintf(f, "P6\n%d %d\n255\n", lw, lh);
                for (int yy = 0; yy < lh; yy++)
                {
                    const uint32_t *row = px + (size_t)yy * stride;
                    for (int xx = 0; xx < lw; xx++)
                    {
                        uint32_t q = row[xx];
                        unsigned char b[3] = { (unsigned char)(q & 0xff), (unsigned char)((q >> 8) & 0xff), (unsigned char)((q >> 16) & 0xff) };
                        fwrite(b, 1, 3, f);
                    }
                }
                fclose(f);
            }
        }
    }
    /* 主面板的液晶窗永远是真机面板（ROM 点阵）：这块窗是整台机器的主角，
     * 不再受 PLAYER/CORE 源切换影响——以前按过 M 会切成自绘页，
     * 主屏就看不到 SC-55 液晶了。 */
    if (g_app.rom_ok && px && lw > 8 && lh > 8)
    {
        blit_lcd_box(x, y, w, h);    /* 面板小窗也走整幅等比，与全屏页同一套观感 */
    }
    else if (g_app.rom_ok)
    {
        /* 引擎还没吐 LCD 缓冲（刚启动 / 换 ROM）：别留深色空白，先给一块待机玻璃 */
        gfx_fill(x, y, w, h, RGB565(226, 128, 13));
        gfx_textc_fit(x + w / 2, y + h / 2 - 6, "SC-55", w - 8, RGB565(8, 5, 2));
    }
    else
    {
        lcd_player_page(x, y, w, h);
    }
    /* 玻璃反光 */
    for (int i = 0; i < w / 3; i++)
    {
        gfx_blend(x + i, y + 1, C_WHITE, 2);
        gfx_blend(x + i, y + 2, C_WHITE, 1);
    }
}

/* ---------------- PANEL 视图 ---------------- */
/* v3.1：面板只留 6 个能真正改到声音的参数。INST（音色名只读）与 CH（MIDI 通道只读）
 * 挪到 LCD 页与顶栏展示，不再占按键位。 */
#define PANEL_ROWS 6
static const char *panel_rows[PANEL_ROWS] = { "PART", "LEVEL", "PAN", "REVERB", "CHORUS", "KEY" };

static void draw_panel_buttons(void)
{
    int x = 246, w = 72, y0 = 13, rh = 17;
    for (int i = 0; i < PANEL_ROWS; i++)
    {
        int y = y0 + i * rh;
        int sel = (g_app.panel_row == i);
        gfx_rrect(x, y, w, 15, 3, C_EDGE, sel ? C_DARK : C_BODY_D);
        gfx_hline(x + 2, y + 1, w - 4, sel ? C_DARK2 : C_BODY_L);
        gfx_hline(x + 2, y + 13, w - 4, sel ? RGB565(18, 18, 17) : RGB565(30, 30, 28));
        gfx_fill(x + 5, y + 5, 5, 5, sel ? C_ORANGE : RGB565(52, 50, 47));
        if (sel) gfx_px(x + 6, y + 6, RGB565(255, 220, 150));
        gfx_texts_fit(x + 14, y + 2, i18n(panel_rows[i]), w - 26, sel ? C_ORANGE : C_TEXT);
        int ty = y + 6;
        for (int r = 0; r < 2; r++)
            gfx_fill(x + w - 8 + r, ty - r, 1, 1 + 2 * r, sel ? C_ORANGE : C_TEXT_D);
    }
}

static void draw_panel(void)
{
    panel_bg();

    /* ---------- 左列：品牌 + 音量旋钮 + 电平 ---------- */
    gfx_logo(4, 15, "SC-55", RGB565(208, 205, 196));
    gfx_fill(4, 34, 44, 1, RGB565(96, 94, 88));

    const int cx = 32, cy = 62;
    /* 音量弧：12 段沿圆周点亮，比刻度线更好读 */
    for (int i = 0; i < 12; i++)
    {
        float a = (-135.0f + i * 24.5f) * 3.14159265f / 180.0f;
        int lit = (i * 100 / 12) < g_app.volume;
        int r = 20;
        int px = cx + (int)(sinf(a) * r), py = cy - (int)(cosf(a) * r);
        uint16_t c = lit ? (i >= 10 ? C_LED_R : (i >= 8 ? RGB565(240, 190, 40) : C_ORANGE))
                         : RGB565(58, 56, 52);
        gfx_fill(px - 1, py - 1, 3, 3, c);
    }
    gfx_knob(cx, cy, 14, -135 + g_app.volume * 27 / 10, C_BODY_L, RGB565(58, 57, 53));

    gfx_textsc_fit(cx, 87, i18n("VOLUME"), 60, C_TEXT_D);
    char v[8];
    snprintf(v, sizeof(v), "%d", g_app.volume);
    gfx_textc_fit(cx, 98, v, 60, g_app.muted_out || g_app.volume == 0 ? C_LED_R : C_WHITE);

    /* L/R 电平：12 段 */
    int pk0 = eq_peak(g_app.eq, 0), pk1 = eq_peak(g_app.eq, 1);
    for (int ch = 0; ch < 2; ch++)
    {
        int y = 118 + ch * 11;
        int pk = ch ? pk1 : pk0;
        int lit = (pk * 12 + 32767) / 32768;
        if (lit > 12) lit = 12;
        gfx_texts(4, y, ch ? "R" : "L", C_TEXT);
        gfx_rrect(14, y - 2, 50, 10, 2, C_EDGE, RGB565(20, 20, 19));
        for (int i = 0; i < 12; i++)
        {
            uint16_t c = (i >= lit) ? RGB565(42, 42, 40)
                                    : (i >= 10 ? C_LED_R : (i >= 8 ? RGB565(240, 190, 40) : RGB565(70, 220, 110)));
            gfx_fill(16 + i * 4, y, 3, 7, c);
        }
    }

    /* 输出状态徽章：真·静音 / 正常 GS 输出 / 无 ROM */
    {
        int y = 141, w = 60, x = 4;
        const char *t = !g_app.rom_ok ? i18n("NO ROM")
                      : (g_app.muted_out ? i18n("MUTE") : "GS OUT");
        uint16_t fg = !g_app.rom_ok ? C_LED_R : (g_app.muted_out ? C_LED_R : C_LED_G);
        gfx_rrect(x, y - 3, w, 13, 3, C_EDGE, RGB565(28, 28, 26));
        gfx_fill(x + 4, y + 2, 4, 4, fg);
        gfx_texts_fit(x + 11, y - 1, t, w - 14, fg);
    }

    /* ---------- 中列：LCD 视窗 + 软键 + 正在播放 ---------- */
    gfx_rrect(68, 13, 176, 66, 3, C_EDGE, RGB565(34, 34, 32));
    gfx_hline(69, 14, 174, RGB565(74, 72, 66));
    gfx_vline(69, 15, 64, RGB565(74, 72, 66));
    draw_lcd(70, 15, 172, 62);

    {
        char th[8];
        snprintf(th, sizeof(th), "%.7s", ui_theme_name());
        button_box(68, 81, 56, 14, th, 0, 1);
    }
    button_box(126, 81, 56, 14, "FULL", 0, 1);
    button_box(184, 81, 60, 14, "RESET", 0, 1);

    int bx = 68, by = 97, bw = 176, bh = 56;
    gfx_rrect(bx, by, bw, bh, 3, RGB565(70, 68, 62), C_BODY_D);
    smf_t *s = g_app.cur;
    if (s)
    {
        char nm[30];
        snprintf(nm, sizeof(nm), "%.26s", smf_name(s)[0] ? smf_name(s) : "(no title)");
        gfx_text_fit(bx + 5, by + 1, nm, bw - 10, C_TEXT);

        uint32_t p = smf_pos(s), l = smf_len(s);
        char t1[24];
        snprintf(t1, sizeof(t1), "%02d:%02d / %02d:%02d",
                 (int)(p / 60000), (int)((p / 1000) % 60),
                 (int)(l / 60000), (int)((l / 1000) % 60));
        gfx_text_fit(bx + 5, by + 14, t1, bw - 10, smf_playing(s) ? C_ORANGE : C_TEXT_D);
        const char *lp = i18n(g_app.loop ? "LOOP" : "ONCE");
        gfx_textsr_fit(bx + bw - 5, by + 14, lp, 40, g_app.loop ? C_LED_G : C_TEXT_D);

        char st[64];
        snprintf(st, sizeof(st), "%s %d%% %s%s", i18n("SPD"), g_app.speed,
                 i18n(g_app.play_mode ? "SHUF" : "SEQ"),
                 g_app.auto_next ? (g_app.play_mode ? "" : ">") : "");
        gfx_text_fit(bx + 5, by + 30, st, bw - 10, C_TEXT_D);
        snprintf(st, sizeof(st), "%s %02d  %s", i18n("PART"), g_app.part, gm_name(0));
        gfx_text_fit(bx + 5, by + 40, st, bw - 10, C_TEXT);

        gfx_fill(bx + 5, by + 53, bw - 10, 2, RGB565(30, 30, 28));
        if (l) gfx_fill(bx + 5, by + 53, (int)((uint64_t)p * (bw - 10) / l), 2, C_ORANGE);
    }
    else
    {
        gfx_text_fit(bx + 5, by + 1, i18n("NO TRACK"), bw - 10, C_TEXT_D);
        gfx_texts_fit(bx + 5, by + 16, "PUT .mid IN ~/sc55-midi", bw - 10, C_TEXT_D);
        gfx_texts_fit(bx + 5, by + 28, "ENTER = LOAD, SPACE = PLAY", bw - 10, C_TEXT_D);
        gfx_texts_fit(bx + 5, by + 40, g_app.rom_ok ? "GS READY" : "ROM MISSING", bw - 10,
                      g_app.rom_ok ? C_LED_G : C_LED_R);
    }

    /* ---------- 右列：6 参数键 + 输出静音 + 当前音色 ---------- */
    draw_panel_buttons();

    button_box(246, 118, 72, 15, g_app.muted_out ? "UNMUTE" : "MUTE", g_app.muted_out, 1);

    /* 当前声部音色：LCD 页有完整行，这里只留一行名字，省掉重复标签 */
    gfx_texts_fit(246, 137, gm_name(0), 72, C_TEXT_D);
}

/* ---------------- PLAY 视图 ---------------- */
static void draw_play(void)
{
    gfx_fill(0, 12, SCR_W, 142, RGB565(20, 22, 26));
    /* 列表 */
    gfx_text(6, 15, g_app.fav_only ? i18n("FAV") : i18n("PLAYLIST"), C_ORANGE);
    /* 播放模式 / 续播状态（字库已含这些汉字，中文界面直接写中文） */
    gfx_text(62, 15, i18n(g_app.play_mode ? "SHUF" : "SEQ"),
             g_app.play_mode ? C_ORANGE : C_TEXT_D);
    gfx_text(96, 15, i18n(g_app.auto_next ? "AUTO" : "HOLD"),
             g_app.auto_next ? C_LED_G : C_TEXT_D);
    char cnt[24];
    if (g_app.cur) snprintf(cnt, sizeof(cnt), "%d/%d", g_app.cur_idx + 1, g_app.nlist);
    else snprintf(cnt, sizeof(cnt), "-/%d", g_app.nlist);
    gfx_textr_fit(174, 15, cnt, 40, C_TEXT_D);
    gfx_hline(4, 25, 172, C_EDGE);
    int rows = 7;
    int first = 0;
    if (g_app.list_sel >= rows) first = g_app.list_sel - rows + 1;
    for (int i = 0; i < rows; i++)
    {
        int idx = first + i;
        if (idx >= g_app.nlist) break;
        int y = 28 + i * 17;
        int sel = (idx == g_app.list_sel);
        if (sel) gfx_rrect(4, y - 1, 172, 16, 2, C_ACCENT, RGB565(48, 36, 26));
        char num[6];
        snprintf(num, sizeof(num), "%02d", idx + 1);
        gfx_text(7, y + 4, num, sel ? C_ORANGE : C_TEXT_D);
        /* 显示 MIDI 内部的曲子名，取不到才退化成文件名 */
        gfx_text_fit(28, y + 4, track_title(idx), 136, sel ? C_WHITE : C_TEXT);
        if (playlist_is_fav(idx))
        {
            /* 7x7 实心菱形：比原来的 3px 小点明显得多 */
            static const uint8_t dia[7] = { 1, 3, 5, 7, 5, 3, 1 };
            int fx = 163, fy = y + 5;
            for (int r = 0; r < 7; r++)
                gfx_fill(fx + (7 - dia[r]) / 2, fy + r, dia[r], 1,
                         (r == 1 || r == 2) ? RGB565(255, 214, 140) : C_ORANGE);
        }
    }
    if (g_app.nlist == 0)
    {
        gfx_text(10, 60, "NO .MID FOUND", C_TEXT_D);
        gfx_text(10, 72, "PUT FILES IN:", C_TEXT_D);
        gfx_text(10, 84, "~/sc55-midi", C_ORANGE);
    }

    /* 右侧走带 */
    int x = 182;
    gfx_vline(180, 15, 136, C_EDGE);
    smf_t *s = g_app.cur;
    char big[12] = "--:--";
    if (s)
        snprintf(big, sizeof(big), "%02d:%02d", (int)(smf_pos(s) / 60000), (int)((smf_pos(s) / 1000) % 60));
    gfx_text2(x + 2, 16, big, C_WHITE);
    gfx_textr_fit(SCR_W - 6, 21, s ? (smf_playing(s) ? (smf_is_paused(s) ? "PAUSE" : "PLAYING") : "STOP") : "IDLE",
                  60, smf_playing(s) ? C_LED_G : C_TEXT_D);

    /* 进度 */
    uint32_t p = s ? smf_pos(s) : 0, l = s ? smf_len(s) : 0;
    gfx_fill(x + 2, 42, 130, 5, RGB565(44, 46, 52));
    if (l) gfx_fill(x + 2, 42, (int)(130ull * p / l), 5, C_ACCENT);
    char tb[32];
    snprintf(tb, sizeof(tb), "%02d:%02d/%02d:%02d", (int)(p / 60000), (int)((p / 1000) % 60),
             (int)(l / 60000), (int)((l / 1000) % 60));
    int tw = gfx_textw(tb, 1);
    gfx_text(x + 2, 48, tb, C_TEXT_D);
    gfx_textr_fit(SCR_W - 6, 48, g_app.loop ? i18n("LOOP") : i18n("ONCE"), 130 - tw - 6, C_TEXT_D);
    gfx_text_fit(x + 2, 61, s ? track_title(g_app.cur_idx) : "", 130, C_TEXT);

    /* 走带按钮 */
    static const char *bt[5] = { "|<", "<<", ">", "[]", ">>|" };
    for (int i = 0; i < 5; i++)
    {
        int bx = x + 2 + i * 26;
        int act = (i == 2 && s && smf_playing(s) && !smf_is_paused(s));
        button_box(bx, 74, 24, 14, bt[i], act, 1);
    }
    /* 参数 */
    snprintf(tb, sizeof(tb), "%s %d%%  %s %+d", i18n("SPD"), g_app.speed,
             i18n("TRN"), g_app.transpose);
    gfx_text_fit(x + 2, 91, tb, 130, C_TEXT);

    /* 16 通道静音格 */
    gfx_text_fit(x + 2, 106, i18n("CH MUTE"), 130, C_TEXT_D);
    for (int i = 0; i < 16; i++)
    {
        int cx = x + 2 + (i % 8) * 16;
        int cy = 118 + (i / 8) * 16;
        int m = smf_muted(s, i);
        gfx_rrect(cx, cy, 15, 15, 2, C_EDGE, m ? RGB565(120, 32, 28) : RGB565(36, 38, 44));
        char nn[4];
        snprintf(nn, sizeof(nn), "%d", i + 1);
        gfx_textc_fit(cx + 7, cy + 1, nn, 15, m ? C_WHITE : C_TEXT_D);
    }
}

/* ---------------- EQ 视图 ---------------- */
static void draw_eq(void)
{
    gfx_fill(0, 12, SCR_W, 142, RGB565(18, 20, 24));
    gfx_text(6, 13, "10-BAND GRAPHIC EQ", C_ORANGE);
    gfx_text_r(SCR_W - 6, 14, g_app.dac.eq_on ? "ACTIVE" : "BYPASS",
               g_app.dac.eq_on ? C_LED_G : C_TEXT_D);

    int x0 = 10, bw = 30, top = 34, bot = 98, mid = (top + bot) / 2;
    /* 网格 */
    for (int d = -12; d <= 12; d += 6)
    {
        int y = mid - d * (bot - mid) / 12;
        gfx_hline(x0, y, bw * EQ_BANDS - 6, d == 0 ? RGB565(76, 80, 88) : RGB565(32, 34, 40));
    }
    for (int i = 0; i < EQ_BANDS; i++)
    {
        int cx = x0 + i * bw + bw / 2;
        int h = (int)(g_app.dac.band_db[i] * (bot - mid) / 12.f);
        int sel = (g_app.eq_band == i);
        gfx_fill(cx - 7, top, 15, bot - top, sel ? RGB565(40, 33, 24) : RGB565(24, 26, 30));
        if (h >= 0) gfx_fill(cx - 3, mid - h, 7, h, sel ? C_ORANGE : RGB565(110, 160, 110));
        else gfx_fill(cx - 3, mid, 7, -h, sel ? C_ORANGE : RGB565(110, 160, 110));
        gfx_fill(cx - 3, mid - h - 2, 7, 3, sel ? C_WHITE : RGB565(200, 235, 190));
        char lb[8];
        float f = eq_band_freq(i);
        if (f < 1000) snprintf(lb, sizeof(lb), "%d", (int)f);
        else snprintf(lb, sizeof(lb), "%dk", (int)(f / 1000));
        gfx_text_c(cx, 102, lb, sel ? C_ORANGE : C_TEXT_D);
        snprintf(lb, sizeof(lb), "%+d", (int)lroundf(g_app.dac.band_db[i]));
        gfx_text_c(cx, 25, lb, sel ? C_WHITE : C_TEXT_D);
    }
    /* 曲线 */
    int px = 0, py = 0;
    for (int i = 0; i < EQ_BANDS; i++)
    {
        int cx = x0 + i * bw + bw / 2;
        int cy = mid - (int)(g_app.dac.band_db[i] * (bot - mid) / 12.f);
        if (i)
        {
            int n = cx - px;
            for (int k = 0; k <= n; k++)
            {
                int xx = px + k;
                int yy = py + (cy - py) * k / (n ? n : 1);
                gfx_px(xx, yy, C_ACCENT);
            }
        }
        px = cx; py = cy;
        gfx_fill(cx - 2, cy - 2, 4, 4, C_WHITE);
    }

    /* 底部信息 */
    gfx_hline(4, 110, SCR_W - 8, RGB565(40, 42, 48));
    char buf[48];
    snprintf(buf, sizeof(buf), "%s %+.1fdB   %s %+.1fdB", i18n("MASTER"), g_app.dac.master_db, i18n("GAIN"), g_app.dac.gain_db);
    snprintf(buf, sizeof(buf), "%s %s %.0fdB", i18n("LIMIT"), g_app.dac.limiter_on ? i18n("ON") : i18n("OFF"), g_app.dac.lim_thr_db);
    int lw2 = gfx_textw(buf, 1);
    gfx_textr_fit(SCR_W - 6, 112, buf, 120, C_TEXT_D);
    snprintf(buf, sizeof(buf), "%s %+.1fdB   %s %+.1fdB", i18n("MASTER"), g_app.dac.master_db, i18n("GAIN"), g_app.dac.gain_db);
    gfx_text_fit(6, 112, buf, SCR_W - 12 - lw2 - 8, C_TEXT);

    /* 预设选择条 */
    gfx_rrect(6, 122, SCR_W - 12, 14, 3, C_EDGE, RGB565(30, 32, 38));
    gfx_text(12, 123, "<", C_ORANGE);
    gfx_text_r(SCR_W - 12, 123, ">", C_ORANGE);
    snprintf(buf, sizeof(buf), "%s  %s", i18n("PRESET"), eq_preset_name(g_app.eq_preset));
    gfx_textc_fit(SCR_W / 2, 123, buf, SCR_W - 40, C_TEXT);
    gfx_text_fit(6, 137, i18n("^v GAIN  P PRESET  E BYPASS  S RESET"), SCR_W - 12, RGB565(120, 122, 128));
}

/* ---------------- DAC 视图 ---------------- */
static const char *dac_labels[12] = {
    "RATE", "BIT DEPTH", "DITHER", "LIMITER", "DC BLOCK",
    "DE-EMPHASIS", "STEREO WIDTH", "MONO", "AMP GAIN", "MUTE", "MASTER", "RESET DSP",
};

static void dac_value(int i, char *out, int n)
{
    const dac_cfg_t *d = &g_app.dac;
    switch (i)
    {
    case 0:
    {
        /* 实际生效速率：跟随 ROM 主时钟（MK1 = 64000Hz），不再显示无效的偏好值 */
        int r = audio_stats()->rate;
        if (r <= 0) r = nuked_rate();   /* 设备没开音频时也别报 64k 这种假值 */
        snprintf(out, n, "%d Hz", r);
        break;
    }
    case 1: snprintf(out, n, "%d bit", audio_stats()->bits > 0 ? audio_stats()->bits : g_app.bits); break;
    case 2: snprintf(out, n, "%s", d->dither ? "TPDF" : "OFF"); break;
    case 3: snprintf(out, n, "%s %.1fdB", d->limiter_on ? "ON" : "OFF", d->lim_thr_db); break;
    case 4: snprintf(out, n, "%s", d->dc_block ? "ON 20Hz" : "OFF"); break;
    case 5: snprintf(out, n, "%s", d->deemph ? "ON 50us" : "OFF"); break;
    case 6: snprintf(out, n, "%d %%", d->width); break;
    case 7: snprintf(out, n, "%s", d->mono ? "ON" : "OFF"); break;
    case 8: snprintf(out, n, "%+.1f dB", d->gain_db); break;
    case 9: snprintf(out, n, "%s", g_app.muted_out ? "ON" : "OFF"); break;
    case 10: snprintf(out, n, "%+.1f dB", d->master_db); break;
    default: snprintf(out, n, "ENTER"); break;
    }
}

static void draw_dac(void)
{
    gfx_fill(0, 12, SCR_W, 142, RGB565(18, 20, 24));
    gfx_text(6, 14, "DAC / AMP CHAIN", C_ORANGE);
    const audio_stat_t *a = audio_stats();
    char buf[64];
    if (a->ok) dev_short(a->dev, buf, sizeof(buf));
    else snprintf(buf, sizeof(buf), "NO DAC");
    gfx_text_r(SCR_W - 6, 14, i18n(buf), a->ok ? C_LED_G : C_LED_R);

    /* 两列 x 6 行：12px 汉字也能保持 1px 行距 */
    const int colx[2] = { 6, 162 };
    const int colv[2] = { 152, SCR_W - 6 };
    for (int i = 0; i < 12; i++)
    {
        int c = i / 6, r = i % 6;
        int y = 26 + r * 13;
        int sel = (g_app.dac_row == i);
        if (sel) gfx_rrect(colx[c] - 2, y - 1, colv[c] - colx[c] + 4, 13, 2, C_ACCENT, RGB565(46, 34, 24));
        char v[32];
        dac_value(i, v, sizeof(v));
        int vw = gfx_textw(v, 1);
        int lmax = colv[c] - colx[c] - vw - 6;
        if (lmax < 30) lmax = 30;
        gfx_text_fit(colx[c], y, dac_labels[i], lmax, sel ? C_WHITE : C_TEXT);
        gfx_textr_fit(colv[c], y, v, colv[c] - colx[c] - 4, i == 11 ? C_ORANGE : (sel ? C_ORANGE : C_TEXT_D));
    }

    /* 水平信号链 */
    char chipbits[8];
    snprintf(chipbits, sizeof(chipbits), "S%d", audio_stats()->bits > 0 ? audio_stats()->bits : 16);
    char corerate[8];
    snprintf(corerate, sizeof(corerate), "%dk", (nuked_rate() + 500) / 1000);
    const char *chain[6] = { corerate, "16bit", "EQ", "LIMIT", chipbits, "AMP" };
    int bw = 48, gap = 2, cx0 = 8, cy = 106;
    for (int i = 0; i < 6; i++)
    {
        int x = cx0 + i * (bw + gap);
        int on = 1;
        if (i == 2) on = g_app.dac.eq_on;
        if (i == 3) on = g_app.dac.limiter_on;
        gfx_rrect(x, cy, bw, 13, 2, C_EDGE, on ? RGB565(34, 44, 36) : RGB565(30, 30, 34));
        const char *t = i18n(chain[i]);
        gfx_textc_fit(x + bw / 2, cy + 1, t, bw - 6, on ? C_LED_G : C_TEXT_D);
        if (i < 5)
        {
            gfx_fill(x + bw, cy + 6, gap, 1, C_EDGE);
            gfx_fill(x + bw + gap - 2, cy + 5, 2, 3, C_EDGE);
        }
    }

    char f[48];
    char fr[48];
    snprintf(f, sizeof(f), "%s %d Hz", i18n("OUT RATE"), a->rate);
    int rw2 = gfx_textw(f, 1);
    gfx_textr_fit(SCR_W - 6, 124, f, 150, C_TEXT);
    snprintf(fr, sizeof(fr), "%s %lu", i18n("FRAMES"), a->frames);
    gfx_text_fit(6, 124, fr, SCR_W - 12 - rw2 - 8, C_TEXT_D);
    snprintf(f, sizeof(f), "%d bit %s", a->bits, i18n("DEPTH"));
    rw2 = gfx_textw(f, 1);
    gfx_textr_fit(SCR_W - 6, 138, f, 150, C_TEXT_D);
    snprintf(fr, sizeof(fr), "%s %lu", i18n("XRUN"), a->xrun);
    gfx_text_fit(6, 138, fr, SCR_W - 12 - rw2 - 8, a->xrun ? C_LED_R : C_TEXT_D);
}

/* ---------------- DIAG 视图 ---------------- */
static void diag_row(int lx, int vx, int y, const char *label, const char *val, uint16_t vc)
{
    int vw = gfx_textw(val, 1);
    int lmax = vx - lx - vw - 6;
    if (lmax < 24) lmax = 24;
    gfx_text_fit(lx, y, label, lmax, C_TEXT_D);
    gfx_textr_fit(vx, y, val, vx - lx - 4, vc);
}

static void draw_diag(void)
{
    gfx_fill(0, 12, SCR_W, 142, RGB565(14, 16, 20));
    gfx_text(6, 14, "DIAGNOSTICS", C_ORANGE);
    const audio_stat_t *a = audio_stats();
    char b[40];

    /* 7 行 x 13px，标签与数值互相让位（英文界面也不会压字） */
    int lx = 6, rx = 160, y = 26;
    snprintf(b, sizeof(b), "%d Hz", nuked_rate());
    diag_row(lx, lx + 148, y, i18n("CORE RATE"), b, C_TEXT);
    diag_row(rx + 4, SCR_W - 6, y, i18n("ROM SET"), g_app.rom_ok ? g_app.romset : "NOT FOUND",
             g_app.rom_ok ? C_LED_G : C_LED_R); y += 13;
    snprintf(b, sizeof(b), "%d Hz", a->rate);
    diag_row(lx, lx + 148, y, i18n("OUT RATE"), b, C_TEXT);
    snprintf(b, sizeof(b), "%d %%", nuked_fifo());
    diag_row(rx + 4, SCR_W - 6, y, i18n("FIFO"), b, C_TEXT); y += 13;
    snprintf(b, sizeof(b), "%d bit", a->bits);
    diag_row(lx, lx + 148, y, i18n("DEPTH"), b, C_TEXT);
    snprintf(b, sizeof(b), "%lu", a->xrun);
    diag_row(rx + 4, SCR_W - 6, y, i18n("XRUN"), b, a->xrun ? C_LED_R : C_TEXT); y += 13;
    diag_row(lx, lx + 148, y, i18n("RESAMPLE"), "CUBIC x4", C_TEXT);
    diag_row(rx + 4, SCR_W - 6, y, i18n("ALSA"), a->ok ? "OK" : "FAIL", a->ok ? C_LED_G : C_LED_R); y += 13;
    snprintf(b, sizeof(b), "%d", g_app.fps);
    diag_row(lx, lx + 148, y, i18n("FPS"), b, C_TEXT);
    snprintf(b, sizeof(b), "%lu", a->frames);
    diag_row(rx + 4, SCR_W - 6, y, i18n("FRAMES"), b, C_TEXT); y += 13;
    snprintf(b, sizeof(b), "%lus", (unsigned long)((now_ms() - g_app.boot_ms) / 1000));
    diag_row(lx, lx + 148, y, i18n("UPTIME"), b, C_TEXT);
    char ds[24];
    if (a->ok) dev_short(a->dev, ds, sizeof(ds)); else snprintf(ds, sizeof(ds), "offline");
    diag_row(rx + 4, SCR_W - 6, y, i18n("DAC DEV"), ds, a->ok ? C_TEXT : C_LED_R);

    /* 配色 / 语言 / 摇一摇 单行条（把原先两行压成一行，给底部波形让位） */
    char strip[80];
    snprintf(strip, sizeof(strip), "%s %s  %s %s  %s", i18n("THEME"), i18n(ui_theme_name()),
             i18n("LANG"), i18n_langname(g_app.lang), i18n("摇一摇 C/IMU"));
    gfx_rrect(6, 103, SCR_W - 12, 14, 3, C_EDGE, RGB565(24, 26, 30));
    gfx_text_fit(10, 104, strip, SCR_W - 22, C_TEXT_D);

/* FIFO 历史（游标式波形） */
    static int hist[60];
    for (int i = 0; i < 59; i++) hist[i] = hist[i + 1];
    hist[59] = nuked_fifo();
    for (int g = 1; g <= 3; g++) gfx_hline(6, 150 - g * 8, SCR_W - 12, RGB565(30, 32, 38));
    gfx_hline(6, 150, SCR_W - 12, RGB565(46, 48, 54));
    if (!nuked_ok())
        gfx_text_c(SCR_W / 2, 122, "CORE IDLE - ROM NOT LOADED", RGB565(120, 60, 52));
    for (int i = 0; i < 60; i++)
    {
        int h = hist[i] * 24 / 100;
        int hx = 8 + i * 5;
        gfx_fill(hx, 149 - h, 3, h ? h : 1, hist[i] > 90 ? C_LED_R : RGB565(72, 170, 108));
    }
}

/* ---------------- 主绘制 ---------------- */
static void draw_vol_osd(void)
{
    if (!g_app.vol_osd_ms || now_ms() >= g_app.vol_osd_ms) return;
    int w = 168, h = 28, x = (SCR_W - w) / 2, y = 56;
    gfx_rrect(x, y, w, h, 4, C_EDGE, RGB565(16, 17, 20));
    char t[40];
    snprintf(t, sizeof(t), "%s %d%%", i18n("VOLUME"), g_app.volume);
    gfx_text(x + 8, y + 2, t, C_TEXT);
    gfx_text_r(x + w - 8, y + 2, g_app.volume == 0 ? i18n("MUTE") : "", C_LED_R);
    gfx_bar(x + 8, y + 16, w - 16, 7, g_app.volume, 100, C_ORANGE, RGB565(44, 46, 52));
}

/* 绘制指定视图到 g_fb（320x170）。子视图不叠加音量 OSD / toast，避免多面板重复显示。 */
void ui_draw_view(int view)
{
    int is_main = (view == g_app.view);
    theme_prepare();
    gfx_clear(C_BODY);
    int full = (view == V_LCD);      /* 液晶页全屏：不画顶栏与标签栏，屏幕全是点阵 */
    if (!full) draw_topbar(is_main);
    switch (view)
    {
    case V_PANEL: draw_panel(); break;
    case V_LCD: draw_lcdfull(); break;
    case V_PLAY: draw_play(); break;
    case V_EQ: draw_eq(); break;
    case V_DAC: draw_dac(); break;
    default: draw_diag(); break;
    }
    if (!full) draw_tabs(view);
}

void ui_draw(void)
{
    ui_draw_view(g_app.view);
    draw_vol_osd();
}

/* ---------------- 输入 ---------------- */
static void clamp_volume(void);

static void vol_step(int delta)
{
    if (g_app.muted_out && delta > 0) { g_app.muted_out = 0; }   /* 一调音量就解除静音 */
    g_app.volume += delta;
    clamp_volume();
    g_app.vol_osd_ms = now_ms() + 1400;
}

static void toggle_output_mute(void)
{
    if (!g_app.muted_out)
    {
        g_app.vol_before_mute = g_app.volume;
        g_app.muted_out = 1;
        g_app.volume = 0;
    }
    else
    {
        g_app.muted_out = 0;
        g_app.volume = g_app.vol_before_mute > 0 ? g_app.vol_before_mute : 78;
    }
    clamp_volume();
    g_app.vol_osd_ms = now_ms() + 1400;
}

/* 上一首/下一首：直接换曲并开播（标准播放器语义） */
static void track_step(int dir)
{
    if (g_app.nlist <= 0) { toast("NO TRACK"); return; }
    int i = g_app.cur ? g_app.cur_idx : g_app.list_sel;
    i += dir;
    if (i < 0) i = g_app.nlist - 1;
    if (i >= g_app.nlist) i = 0;
    g_app.list_sel = i;
    playlist_open(i);
    g_app.view = g_app.view == V_LCD ? V_LCD : g_app.view;
}

static void clamp_volume(void)
{
    if (g_app.volume < 0) g_app.volume = 0;
    if (g_app.volume > 100) g_app.volume = 100;
    g_app.dac.master_db = (g_app.volume - 100) * 0.4f;   /* 0..-40dB */
    eq_apply_cfg(g_app.eq, &g_app.dac);
}

void ui_tick(void)
{
    /* 面板参数落到核心 */
    static int last_part = -1, last_vol[16], last_pan[16], last_rev[16], last_cho[16], inited = 0;
    if (!inited)
    {
        for (int i = 0; i < 16; i++)
        {
            last_vol[i] = g_app.part_vol[i];
            last_pan[i] = g_app.part_pan[i];
            last_rev[i] = g_app.part_rev[i];
            last_cho[i] = g_app.part_cho[i];
        }
        inited = 1;
    }
    (void)last_part;
    for (int i = 0; i < 16; i++)
    {
        if (last_vol[i] != g_app.part_vol[i]) { send_part_volume(i + 1, g_app.part_vol[i]); last_vol[i] = g_app.part_vol[i]; }
        if (last_pan[i] != g_app.part_pan[i]) { send_part_pan(i + 1, g_app.part_pan[i]); last_pan[i] = g_app.part_pan[i]; }
        if (last_rev[i] != g_app.part_rev[i]) { send_part_reverb(i + 1, g_app.part_rev[i]); last_rev[i] = g_app.part_rev[i]; }
        if (last_cho[i] != g_app.part_cho[i]) { send_part_chorus(i + 1, g_app.part_cho[i]); last_cho[i] = g_app.part_cho[i]; }
    }
}

static int *panel_value_ptr(int row)
{
    switch (row)
    {
    case 0: return &g_app.part;
    case 1: return &g_app.part_vol[g_app.part - 1];
    case 2: return &g_app.part_pan[g_app.part - 1];
    case 3: return &g_app.part_rev[g_app.part - 1];
    case 4: return &g_app.part_cho[g_app.part - 1];
    default: return NULL;
    }
}

static void bump_panel(int dir)
{
    int row = g_app.panel_row;
    if (row == 5)   /* KEY：整机移调，改完立刻对当前声部发 RPN */
    {
        g_app.transpose += dir;
        if (g_app.transpose > 24) g_app.transpose = -24;
        if (g_app.transpose < -24) g_app.transpose = 24;
        send_part_key(g_app.part, g_app.transpose);
        char b[24];
        snprintf(b, sizeof(b), "%s %+d", i18n("KEY"), g_app.transpose);
        toast(b);
        return;
    }
    int *p = panel_value_ptr(row);
    if (!p) return;
    if (row == 0)
    {
        *p += dir;
        if (*p > 16) *p = 1;
        if (*p < 1) *p = 16;
    }
    else
    {
        *p += dir * 4;   /* LEVEL/PAN/REVERB/CHORUS：0..127 快调 */
        if (*p < 0) *p = 0;
        if (*p > 127) *p = 127;
    }
}

static int g_key_view = -1;   /* >=0 时把分视图按键发给指定子面板（触摸子面板用） */

void ui_key_view(skey_t k, int down, int view)
{
    if (!down) return;
    int saved = g_key_view;
    g_key_view = view;
    ui_key(k, down);
    g_key_view = saved;
}

void ui_key(skey_t k, int down)
{
    if (!down) return;

    g_app.toast_ms = 0;

    switch (k)
    {
    case K_VOLDOWN:
    case K_VOLUP:
        /* fn+S / fn+D（以及小键盘 , . + -）：任何页面都能调，带 OSD */
        vol_step((k == K_VOLUP) ? 5 : -5);
        return;
    case K_MUTE:
        /* fn+A：输出静音 / 解除 */
        toggle_output_mute();
        return;
    case K_BLUP:
        app_backlight_step(+10);
        return;
    case K_BLDOWN:
        app_backlight_step(-10);
        return;
    case K_PLAYPAUSE:
        /* fn+Q：任意页播/停当前曲 */
        if (g_app.cur)
        {
            if (smf_playing(g_app.cur))
            {
                smf_pause(g_app.cur, !smf_is_paused(g_app.cur));
                toast(smf_is_paused(g_app.cur) ? "PAUSE" : "PLAY");
            }
            else
            {
                smf_play(g_app.cur, g_app.loop);
                toast("PLAY");
            }
        }
        else if (g_app.nlist > 0) playlist_open(g_app.list_sel);
        return;
    case K_NEXT: track_step(+1); return;
    case K_PREV: track_step(-1); return;
    case K_PGUP: g_app.view = view_step(g_app.view, -1); return;
    case K_PGDN: g_app.view = view_step(g_app.view, +1); return;
    case K_HOME:
        if (g_app.cur) { smf_seek(g_app.cur, 0); toast("START"); }
        return;
    case K_END:
        if (g_app.cur && smf_len(g_app.cur) > 2000) { smf_seek(g_app.cur, smf_len(g_app.cur) - 2000); toast("END"); }
        return;
    case K_I:
        /* 中英文切换（任意页） */
        ui_lang_toggle();
        return;
    case K_C:
        /* LCD 实体配色循环（摇一摇的键盘等价方式） */
        ui_theme_next();
        return;
    case K_G:
        /* GM 复位：任意页可按，把核心拉回 GM1 基线 */
        send_gm_reset();
        return;
    case K_TAB:
        g_app.view = view_step(g_app.view, +1);
        return;
    case K_ESC:
        if (g_app.view != V_PANEL) { g_app.view = V_PANEL; return; }
        return;
    case K_F:
        /* 全屏真实面板一键直达：任意页 -> LCD 全屏，再按一次回面板 */
        if (g_app.view == V_LCD) { g_app.view = V_PANEL; }
        else { g_app.view = V_LCD; g_app.lcd_hint_ms = now_ms() + 2500; }
        return;
    default:
        break;
    }

    switch (g_key_view >= 0 ? g_key_view : g_app.view)
    {
    case V_PANEL:
        if (k == K_UP) { g_app.panel_row = (g_app.panel_row + PANEL_ROWS - 1) % PANEL_ROWS; }
        else if (k == K_DOWN) { g_app.panel_row = (g_app.panel_row + 1) % PANEL_ROWS; }
        else if (k == K_LEFT) bump_panel(-1);
        else if (k == K_RIGHT) bump_panel(+1);
        else if (k == K_ENTER) bump_panel(1);
        else if (k == K_L) { g_app.lcd_page = (g_app.lcd_page + 1) & 7; }
        else if (k == K_SPACE) { send_gs_reset(); }
        else if (k == K_PLUS) { vol_step(+5); }
        else if (k == K_MINUS) { vol_step(-5); }
        break;

    case V_LCD:
        if (k == K_P)
        {
            /* 顺序：全景 → 1:1 细节 → 铺满 → 点阵 */
            static const int order[4] = { 2, 0, 1, 3 };
            int oi = 0;
            for (int i = 0; i < 4; i++) if (order[i] == g_app.lcd_mode) oi = i;
            g_app.lcd_mode = order[(oi + 1) % 4];
            g_app.lcd_fit = (g_app.lcd_mode != 0);
            g_app.lcd_hint_ms = now_ms() + 2500;
            toast(g_app.lcd_mode == 0 ? "1:1 细节" : (g_app.lcd_mode == 1 ? "铺满" : (g_app.lcd_mode == 2 ? "全景" : "点阵直出")));
            return;
        }
        else if (g_app.lcd_mode == 0)
        {
            /* 全屏 1:1 原生像素：方向键平移视口 */
            if (k == K_LEFT) g_app.lcd_pan_x -= 24;
            else if (k == K_RIGHT) g_app.lcd_pan_x += 24;
            else if (k == K_UP) g_app.lcd_pan_y -= 16;
            else if (k == K_DOWN) g_app.lcd_pan_y += 16;
            if (k == K_LEFT || k == K_RIGHT || k == K_UP || k == K_DOWN) g_app.lcd_hint_ms = now_ms() + 2500;
            else if (k == K_PLUS) { g_app.part = g_app.part < 16 ? g_app.part + 1 : 1; send_part_key(g_app.part, g_app.transpose); }
            else if (k == K_MINUS) { g_app.part = g_app.part > 1 ? g_app.part - 1 : 16; send_part_key(g_app.part, g_app.transpose); }
            else if (k == K_SPACE) { send_gs_reset(); }
                if (g_app.lcd_pan_x < 0) g_app.lcd_pan_x = 0;
            if (g_app.lcd_pan_y < 0) g_app.lcd_pan_y = 0;
            if (g_app.lcd_pan_x > 741 - SCR_W) g_app.lcd_pan_x = 741 - SCR_W;
            if (g_app.lcd_pan_y > 268 - SCR_H) g_app.lcd_pan_y = 268 - SCR_H;
        }
        else
        {
            if (k == K_UP) { g_app.part = g_app.part > 1 ? g_app.part - 1 : 16; send_part_key(g_app.part, g_app.transpose); }
            else if (k == K_DOWN) { g_app.part = g_app.part < 16 ? g_app.part + 1 : 1; send_part_key(g_app.part, g_app.transpose); }
            else if (k == K_LEFT) { bump_panel(-1); }
            else if (k == K_RIGHT) { bump_panel(1); }
                else if (k == K_SPACE) { send_gs_reset(); }
        }
        break;

    case V_PLAY:
        if (k == K_UP) { if (g_app.list_sel > 0) g_app.list_sel--; }
        else if (k == K_DOWN) { if (g_app.list_sel < g_app.nlist - 1) g_app.list_sel++; }
        else if (k == K_ENTER) { playlist_open(g_app.list_sel); }
        else if (k == K_SPACE)
        {
            if (g_app.cur)
            {
                if (smf_playing(g_app.cur)) { smf_pause(g_app.cur, !smf_is_paused(g_app.cur)); toast(smf_is_paused(g_app.cur) ? "PAUSE" : "PLAY"); }
                else { smf_play(g_app.cur, g_app.loop); toast("PLAY"); }
            }
        }
        else if (k == K_LEFT) { if (g_app.cur) smf_seek(g_app.cur, smf_pos(g_app.cur) > 3000 ? smf_pos(g_app.cur) - 3000 : 0); }
        else if (k == K_RIGHT) { if (g_app.cur) smf_seek(g_app.cur, smf_pos(g_app.cur) + 3000); }
        else if (k == K_L) { g_app.loop ^= 1; prefs_save(); toast(g_app.loop ? i18n("LOOP") : i18n("ONCE")); }
        else if (k == K_P)
        {
            g_app.play_mode ^= 1;
            prefs_save();
            toast(i18n(g_app.play_mode ? "SHUF" : "SEQ"));
        }
        else if (k == K_X)
        {
            g_app.auto_next ^= 1;
            prefs_save();
            toast(g_app.auto_next ? "AUTO" : "HOLD");
        }
        else if (k == K_V)
        {
            g_app.fav_only ^= 1;
            playlist_rebuild();
            prefs_save();
            toast(g_app.fav_only ? "FAV" : "PLAYLIST");
        }
        else if (k == K_INS)
        {
            int r = playlist_toggle_fav(g_app.list_sel);
            if (r < 0) toast("FAV FAIL");
            else
            {
                toast(r ? "FAV +" : "FAV -");
                /* 在"只看收藏"里取消收藏，条目应该立刻消失 */
                if (!r && g_app.fav_only)
                {
                    int keep = g_app.list_sel;
                    playlist_rebuild();
                    g_app.list_sel = keep < g_app.nlist ? keep : (g_app.nlist ? g_app.nlist - 1 : 0);
                }
            }
        }
        else if (k == K_R)
        {
            int keep = g_app.list_sel;
            playlist_rebuild();
            g_app.list_sel = keep < g_app.nlist ? keep : 0;
            toast("RELOAD");
        }
        else if (k == K_PLUS) { g_app.speed += 5; if (g_app.speed > 200) g_app.speed = 200; if (g_app.cur) smf_set_speed(g_app.cur, g_app.speed); }
        else if (k == K_MINUS) { g_app.speed -= 5; if (g_app.speed < 50) g_app.speed = 50; if (g_app.cur) smf_set_speed(g_app.cur, g_app.speed); }
        else if (k >= K_1 && k <= K_9) { int ch = k - K_1; if (g_app.cur) smf_mute(g_app.cur, ch, !smf_muted(g_app.cur, ch)); }
        break;

    case V_EQ:
        if (k == K_LEFT) g_app.eq_band = (g_app.eq_band + EQ_BANDS - 1) % EQ_BANDS;
        else if (k == K_RIGHT) g_app.eq_band = (g_app.eq_band + 1) % EQ_BANDS;
        else if (k == K_UP) { g_app.dac.band_db[g_app.eq_band] += 0.5f; if (g_app.dac.band_db[g_app.eq_band] > 12) g_app.dac.band_db[g_app.eq_band] = 12; eq_apply_cfg(g_app.eq, &g_app.dac); }
        else if (k == K_DOWN) { g_app.dac.band_db[g_app.eq_band] -= 0.5f; if (g_app.dac.band_db[g_app.eq_band] < -12) g_app.dac.band_db[g_app.eq_band] = -12; eq_apply_cfg(g_app.eq, &g_app.dac); }
        else if (k == K_P) { g_app.eq_preset = (g_app.eq_preset + 1) % eq_preset_count(); eq_load_preset(&g_app.dac, g_app.eq_preset); eq_apply_cfg(g_app.eq, &g_app.dac); toast(eq_preset_name(g_app.eq_preset)); }
        else if (k == K_ENTER || k == K_S) { g_app.dac.eq_on ^= 1; eq_apply_cfg(g_app.eq, &g_app.dac); toast(g_app.dac.eq_on ? "EQ ON" : "EQ BYPASS"); }
        break;

    case V_DAC:
        if (k == K_UP) g_app.dac_row = (g_app.dac_row + 11) % 12;
        else if (k == K_DOWN) g_app.dac_row = (g_app.dac_row + 1) % 12;
        else if (k == K_LEFT || k == K_RIGHT || k == K_ENTER)
        {
            int dir = (k == K_LEFT) ? -1 : 1;
            switch (g_app.dac_row)
            {
            case 0: toast("输出率跟随 ROM 主时钟"); break;
            case 1: g_app.bits = g_app.bits == 24 ? 16 : 24; break;
            case 2: g_app.dac.dither ^= 1; break;
            case 3: g_app.dac.limiter_on ^= 1; break;
            case 4: g_app.dac.dc_block ^= 1; break;
            case 5: g_app.dac.deemph ^= 1; break;
            case 6: g_app.dac.width += dir * 10; if (g_app.dac.width < 0) g_app.dac.width = 0; if (g_app.dac.width > 200) g_app.dac.width = 200; break;
            case 7: g_app.dac.mono ^= 1; break;
            case 8: g_app.dac.gain_db += dir * 0.5f; if (g_app.dac.gain_db > 12) g_app.dac.gain_db = 12; if (g_app.dac.gain_db < -12) g_app.dac.gain_db = -12; break;
            case 9: toggle_output_mute(); break;
            case 10: vol_step(dir * 5); break;
            default: eq_reset(g_app.eq); toast("DSP RESET"); break;
            }
            eq_apply_cfg(g_app.eq, &g_app.dac);
        }
        else if (k == K_PLUS) { vol_step(+5); }
        else if (k == K_MINUS) { vol_step(-5); }
        break;

    default:
        break;
    }
}