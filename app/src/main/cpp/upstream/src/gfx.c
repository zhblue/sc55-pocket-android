/* gfx.c — 软件渲染实现（无 GPU、无 SDL，直接写 /dev/fb）
 * 文字：统一 12px 4bit 抗锯齿字库（汉字 12x12 / ASCII 12px 比例步进，同款同号同基线）
 */
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <stdarg.h>
#include "gfx.h"
#include "font_sc55.h"
#include "font_cjk.h"
#include "font_latin.h"
#include "font_small.h"
#include "font_logo.h"

#define CJK_CELL_W 12
#define LAT_CELL_W FONT_CELL_W_LAT   /* 与字库头保持一致，避免改字号后裁切 */

uint16_t g_fb[SCR_W * SCR_H];

static const cjk_glyph_t *cjk12_find(uint32_t cp)
{
    int lo = 0, hi = CJK_GLYPHS_COUNT - 1;
    while (lo <= hi)
    {
        int mid = (lo + hi) >> 1;
        if (cjk_glyphs[mid].cp == cp) return &cjk_glyphs[mid];
        if (cjk_glyphs[mid].cp < cp) lo = mid + 1; else hi = mid - 1;
    }
    return 0;
}

static const lat_glyph_t *lat12_find(uint32_t cp)
{
    if (cp < 0x20 || cp > 0x7e) return 0;
    int lo = 0, hi = LAT_GLYPHS_COUNT - 1;
    while (lo <= hi)
    {
        int mid = (lo + hi) >> 1;
        if (lat_glyphs[mid].cp == cp) return &lat_glyphs[mid];
        if (lat_glyphs[mid].cp < cp) lo = mid + 1; else hi = mid - 1;
    }
    return 0;
}

static inline int aa_px(const uint8_t *row, int x)
{
    uint8_t b = row[x >> 1];
    return (x & 1) ? (b & 0x0f) : (b >> 4);
}

static int draw_cp_aa(int x, int y, uint32_t cp, uint16_t c, int scale)
{
    if (cp < 0x80)
    {
        const lat_glyph_t *g = lat12_find(cp);
        if (!g) return 6;
        for (int row = 0; row < FONT_CELL_H_LAT; row++)
        {
            const uint8_t *r = &g->bmp[row * FONT_ROW_BYTES_LAT];
            for (int col = 0; col < LAT_CELL_W; col++)
            {
                int a = aa_px(r, col);
                if (!a) continue;
                if (scale <= 1) gfx_blend(x + col, y + row, c, a);
                else for (int dy = 0; dy < scale; dy++)
                    for (int dx = 0; dx < scale; dx++)
                        gfx_blend(x + col * scale + dx, y + row * scale + dy, c, a);
            }
        }
        return 6;
    }
    const cjk_glyph_t *g = cjk12_find(cp);
    if (!g) return 12;
    for (int row = 0; row < FONT_CELL_H; row++)
    {
        const uint8_t *r = &g->bmp[row * FONT_ROW_BYTES];
        for (int col = 0; col < CJK_CELL_W; col++)
        {
            int a = aa_px(r, col);
            if (a) gfx_blend(x + col, y + row, c, a);
        }
    }
    return 12;
}

const uint8_t *gfx_glyph(int ch)
{
    if (ch < 16) ch = '?';
    if (ch > 255) ch = '?';
    return font_sc55[ch - 16];
}

void gfx_clear(uint16_t c)
{
    for (int i = 0; i < SCR_W * SCR_H; i++) g_fb[i] = c;
}

void gfx_px(int x, int y, uint16_t c)
{
    if (x < 0 || y < 0 || x >= SCR_W || y >= SCR_H) return;
    g_fb[y * SCR_W + x] = c;
}

void gfx_blend(int x, int y, uint16_t c, int a)
{
    if (x < 0 || y < 0 || x >= SCR_W || y >= SCR_H) return;
    if (a <= 0) return;
    uint16_t *p = &g_fb[y * SCR_W + x];
    if (a >= 16) { *p = c; return; }
    int r = ((c >> 11) & 0x1f) * a + ((*p >> 11) & 0x1f) * (16 - a);
    int g = ((c >> 5) & 0x3f) * a + ((*p >> 5) & 0x3f) * (16 - a);
    int b = (c & 0x1f) * a + (*p & 0x1f) * (16 - a);
    *p = (uint16_t)(((r / 16) << 11) | ((g / 16) << 5) | (b / 16));
}

void gfx_fill(int x, int y, int w, int h, uint16_t c)
{
    if (w <= 0 || h <= 0) return;
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = x + w > SCR_W ? SCR_W : x + w, y1 = y + h > SCR_H ? SCR_H : y + h;
    for (int yy = y0; yy < y1; yy++)
    {
        uint16_t *row = &g_fb[yy * SCR_W];
        for (int xx = x0; xx < x1; xx++) row[xx] = c;
    }
}

void gfx_rect(int x, int y, int w, int h, uint16_t c)
{
    gfx_hline(x, y, w, c);
    gfx_hline(x, y + h - 1, w, c);
    gfx_vline(x, y, h, c);
    gfx_vline(x + w - 1, y, h, c);
}

void gfx_hline(int x, int y, int w, uint16_t c)
{
    if (y < 0 || y >= SCR_H) return;
    if (x < 0) { w += x; x = 0; }
    if (x + w > SCR_W) w = SCR_W - x;
    for (int i = 0; i < w; i++) g_fb[y * SCR_W + x + i] = c;
}

void gfx_vline(int x, int y, int h, uint16_t c)
{
    if (x < 0 || x >= SCR_W) return;
    if (y < 0) { h += y; y = 0; }
    if (y + h > SCR_H) h = SCR_H - y;
    for (int i = 0; i < h; i++) g_fb[(y + i) * SCR_W + x] = c;
}

void gfx_vgrad(int x, int y, int w, int h, uint16_t c1, uint16_t c2)
{
    for (int i = 0; i < h; i++)
    {
        int t = h > 1 ? i * 31 / (h - 1) : 0;
        int r = (((c1 >> 11) & 0x1f) * (31 - t) + ((c2 >> 11) & 0x1f) * t) / 31;
        int g = (((c1 >> 5) & 0x3f) * (31 - t) + ((c2 >> 5) & 0x3f) * t) / 31;
        int b = ((c1 & 0x1f) * (31 - t) + (c2 & 0x1f) * t) / 31;
        gfx_hline(x, y + i, w, (uint16_t)((r << 11) | (g << 5) | b));
    }
}

void gfx_rrect(int x, int y, int w, int h, int r, uint16_t c, uint16_t fill)
{
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    /* 主体 */
    gfx_fill(x + r, y, w - 2 * r, h, fill);
    gfx_fill(x, y + r, w, h - 2 * r, fill);
    /* 圆角 */
    for (int i = 0; i < r; i++)
    {
        for (int j = 0; j < r; j++)
        {
            float d = sqrtf((float)((r - i) * (r - i) + (r - j) * (r - j)));
            if (d <= r + 0.4f)
            {
                gfx_px(x + i, y + j, fill);
                gfx_px(x + w - 1 - i, y + j, fill);
                gfx_px(x + i, y + h - 1 - j, fill);
                gfx_px(x + w - 1 - i, y + h - 1 - j, fill);
            }
        }
    }
    if (c != fill)
    {
        gfx_hline(x + r, y, w - 2 * r, c);
        gfx_hline(x + r, y + h - 1, w - 2 * r, c);
        gfx_vline(x, y + r, h - 2 * r, c);
        gfx_vline(x + w - 1, y + r, h - 2 * r, c);
    }
}

void gfx_bar(int x, int y, int w, int h, int v, int vmax, uint16_t fg, uint16_t bg)
{
    gfx_fill(x, y, w, h, bg);
    if (vmax <= 0) return;
    int n = v * w / vmax;
    if (n > w) n = w;
    gfx_fill(x, y, n, h, fg);
}

void gfx_knob(int cx, int cy, int r, int angle, uint16_t body, uint16_t cap)
{
    for (int y = -r; y <= r; y++)
    {
        for (int x = -r; x <= r; x++)
        {
            float d2 = (float)(x * x + y * y);
            if (d2 <= (r - 0.5f) * (r - 0.5f))
            {
                /* 立体感：左上打光 */
                int t = (x + y + 2 * r) * 16 / (4 * r);
                uint16_t c = body;
                if (d2 > (r - 2.0f) * (r - 2.0f)) c = C_EDGE;
                else if (t < 6) c = C_BODY_L;
                gfx_px(cx + x, cy + y, c);
            }
        }
    }
    /* 旋钮帽 */
    int cr = r * 2 / 3;
    for (int y = -cr; y <= cr; y++)
        for (int x = -cr; x <= cr; x++)
            if (x * x + y * y <= cr * cr) gfx_px(cx + x, cy + y, cap);
    /* 指针 */
    float a = (float)angle * 3.14159265f / 180.0f;
    for (int i = 2; i <= cr; i++)
        gfx_px(cx + (int)(sinf(a) * i), cy - (int)(cosf(a) * i), C_WHITE);
}

static uint32_t u8dec(const char **ps)
{
    const unsigned char *s = (const unsigned char *)*ps;
    uint32_t cp;
    int n;
    if (s[0] < 0x80) { cp = s[0]; n = 1; }
    else if ((s[0] & 0xe0) == 0xc0 && s[1]) { cp = ((s[0] & 0x1f) << 6) | (s[1] & 0x3f); n = 2; }
    else if ((s[0] & 0xf0) == 0xe0 && s[1] && s[2]) { cp = ((s[0] & 0x0f) << 12) | ((s[1] & 0x3f) << 6) | (s[2] & 0x3f); n = 3; }
    else if ((s[0] & 0xf8) == 0xf0 && s[1] && s[2] && s[3])
    { cp = ((s[0] & 0x07) << 18) | ((s[1] & 0x3f) << 12) | ((s[2] & 0x3f) << 6) | (s[3] & 0x3f); n = 4; }
    else { cp = '?'; n = 1; }
    *ps += n;
    return cp;
}

static int cp_units(uint32_t cp) { return cp < 0x80 ? 1 : 2; }

/* 字符步进：ASCII 用字库自带比例宽度，汉字 12+1 */
static inline int cp_adv(uint32_t cp)
{
    if (cp < 0x80)
    {
        const lat_glyph_t *g = lat12_find(cp);
        return g ? g->adv : 6;
    }
    return 13;
}

static void draw_cp(int x, int y, uint32_t cp, uint16_t c, int scale)
{
    draw_cp_aa(x, y, cp, c, scale < 1 ? 1 : scale);
}

static void text_impl(int x, int y, const char *s, int n, uint16_t c, int scale, int maxw)
{
    if (!s) return;
    int ux = x, used = 0;
    while (*s)
    {
        uint32_t cp = u8dec(&s);
        int u = cp_units(cp);
        if (n > 0 && used + u > n) break;
        int adv = cp_adv(cp) * scale;
        if (maxw > 0 && (ux - x) + adv > maxw) break;
        used += u;
        draw_cp(ux, y, cp, c, scale);
        ux += adv;
    }
}

/* 限宽绘制：超宽时截断并补 …（用于英文界面下会溢出的固定宽度栏位） */
static void text_fit(int x, int y, const char *s, int maxw, uint16_t c)
{
    if (!s || maxw <= 0) return;
    if (gfx_textw(s, 1) <= maxw) { text_impl(x, y, s, 0, c, 1, 0); return; }
    const int ell = 13;                     /* … 占 12+1 */
    int ux = x;
    const char *p = s;
    while (*p)
    {
        const char *save = p;
        uint32_t cp = u8dec(&p);
        int adv = cp_adv(cp);
        if ((ux - x) + adv + ell > maxw) { p = save; break; }
        draw_cp(ux, y, cp, c, 1);
        ux += adv;
    }
    draw_cp(ux, y, 0x2026, c, 1);
}

int gfx_textw(const char *s, int scale)
{
    if (!s) return 0;
    int w = 0;
    while (*s)
    {
        uint32_t cp = u8dec(&s);
        w += cp_adv(cp) * scale;
    }
    return w;
}

void gfx_textn(int x, int y, const char *s, int n, uint16_t c) { text_impl(x, y, s, n, c, 1, 0); }

void gfx_text(int x, int y, const char *s, uint16_t c) { text_impl(x, y, s, 0, c, 1, 0); }

void gfx_text2(int x, int y, const char *s, uint16_t c) { text_impl(x, y, s, 0, c, 2, 0); }

void gfx_text2n(int x, int y, const char *s, int n, uint16_t c) { text_impl(x, y, s, n, c, 2, 0); }

void gfx_text_s(int x, int y, const char *s, uint16_t c)
{
    text_impl(x, y, s, 0, c, 1, 0);
}

void gfx_text_fit(int x, int y, const char *s, int maxw, uint16_t c) { text_fit(x, y, s, maxw, c); }

void gfx_textr_fit(int xr, int y, const char *s, int maxw, uint16_t c)
{
    int w = gfx_textw(s, 1);
    if (w <= maxw) { gfx_text(xr - w + 1, y, s, c); return; }
    text_fit(xr - maxw + 1, y, s, maxw, c);
}

void gfx_textc_fit(int xc, int y, const char *s, int maxw, uint16_t c)
{
    int w = gfx_textw(s, 1);
    if (w <= maxw) { gfx_text(xc - w / 2, y, s, c); return; }
    text_fit(xc - maxw / 2, y, s, maxw, c);
}

int gfx_textw_s(const char *s)
{
    if (!s) return 0;
    int w = 0;
    while (*s)
    {
        uint32_t cp = u8dec(&s);
        w += cp_adv(cp);
    }
    return w;
}

void gfx_text_r(int xr, int y, const char *s, uint16_t c)
{
    gfx_text(xr - gfx_textw(s, 1) + 1, y, s, c);
}

void gfx_text_c(int xc, int y, const char *s, uint16_t c)
{
    gfx_text(xc - gfx_textw(s, 1) / 2, y, s, c);
}

void gfx_textf(int x, int y, uint16_t c, const char *fmt, ...)
{
    char buf[128];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    gfx_text(x, y, buf, c);
}

int gfx_ppm(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    fprintf(f, "P6\n%d %d\n255\n", SCR_W, SCR_H);
    for (int i = 0; i < SCR_W * SCR_H; i++)
    {
        uint16_t v = g_fb[i];
        unsigned char rgb[3];
        rgb[0] = (unsigned char)(((v >> 11) & 0x1f) * 255 / 31);
        rgb[1] = (unsigned char)(((v >> 5) & 0x3f) * 255 / 63);
        rgb[2] = (unsigned char)((v & 0x1f) * 255 / 31);
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
    return 0;
}

/* ---------------- 10px 紧凑字库 / 16px 粗体标识字库 ---------------- */
static const sm_cjk_glyph_t *sm_cjk_find(uint32_t cp)
{
    int lo = 0, hi = SM_CJK_GLYPHS_COUNT - 1;
    while (lo <= hi)
    {
        int mid = (lo + hi) >> 1;
        if (sm_cjk_glyphs[mid].cp == cp) return &sm_cjk_glyphs[mid];
        if (sm_cjk_glyphs[mid].cp < cp) lo = mid + 1; else hi = mid - 1;
    }
    return 0;
}

static const sm_lat_glyph_t *sm_lat_find(uint32_t cp)
{
    if (cp < 0x20 || cp > 0x7e) return 0;
    int lo = 0, hi = SM_LAT_GLYPHS_COUNT - 1;
    while (lo <= hi)
    {
        int mid = (lo + hi) >> 1;
        if (sm_lat_glyphs[mid].cp == cp) return &sm_lat_glyphs[mid];
        if (sm_lat_glyphs[mid].cp < cp) lo = mid + 1; else hi = mid - 1;
    }
    return 0;
}

static const lg_lat_glyph_t *lg_lat_find(uint32_t cp)
{
    if (cp < 0x20 || cp > 0x7e) return 0;
    int lo = 0, hi = LG_LAT_GLYPHS_COUNT - 1;
    while (lo <= hi)
    {
        int mid = (lo + hi) >> 1;
        if (lg_lat_glyphs[mid].cp == cp) return &lg_lat_glyphs[mid];
        if (lg_lat_glyphs[mid].cp < cp) lo = mid + 1; else hi = mid - 1;
    }
    return 0;
}

static inline int cp_adv_sm(uint32_t cp)
{
    if (cp < 0x80) { const sm_lat_glyph_t *g = sm_lat_find(cp); return g ? g->adv : 5; }
    return 11;
}

static inline int cp_adv_lg(uint32_t cp)
{
    const lg_lat_glyph_t *g = lg_lat_find(cp);
    return g ? g->adv : 8;
}

static void draw_cp_sm(int x, int y, uint32_t cp, uint16_t c)
{
    if (cp < 0x80)
    {
        const sm_lat_glyph_t *g = sm_lat_find(cp);
        if (!g) return;
        for (int row = 0; row < FONT_CELL_H_SML; row++)
        {
            const uint8_t *r = &g->bmp[row * FONT_ROW_BYTES_SML];
            for (int col = 0; col < FONT_CELL_W_SML; col++)
            {
                int a = aa_px(r, col);
                if (a) gfx_blend(x + col, y + row, c, a);
            }
        }
        return;
    }
    const sm_cjk_glyph_t *g = sm_cjk_find(cp);
    if (!g) return;
    for (int row = 0; row < FONT_CELL_H_SM; row++)
    {
        const uint8_t *r = &g->bmp[row * FONT_ROW_BYTES_SM];
        for (int col = 0; col < FONT_CELL_W_SM; col++)
        {
            int a = aa_px(r, col);
            if (a) gfx_blend(x + col, y + row, c, a);
        }
    }
}

static void draw_cp_lg(int x, int y, uint32_t cp, uint16_t c)
{
    const lg_lat_glyph_t *g = lg_lat_find(cp);
    if (!g) return;
    for (int row = 0; row < FONT_CELL_H_LG; row++)
    {
        const uint8_t *r = &g->bmp[row * FONT_ROW_BYTES_LG];
        for (int col = 0; col < FONT_CELL_W_LG; col++)
        {
            int a = aa_px(r, col);
            if (a) gfx_blend(x + col, y + row, c, a);
        }
    }
}

static void text_sm_impl(int x, int y, const char *s, int maxw, uint16_t c)
{
    if (!s) return;
    int ux = x;
    while (*s)
    {
        uint32_t cp = u8dec(&s);
        int adv = cp_adv_sm(cp);
        if (maxw > 0 && (ux - x) + adv > maxw) break;
        draw_cp_sm(ux, y, cp, c);
        ux += adv;
    }
}

int gfx_textsw(const char *s)
{
    if (!s) return 0;
    int w = 0;
    while (*s) { uint32_t cp = u8dec(&s); w += cp_adv_sm(cp); }
    return w;
}

void gfx_texts(int x, int y, const char *s, uint16_t c) { text_sm_impl(x, y, s, 0, c); }

void gfx_texts_fit(int x, int y, const char *s, int maxw, uint16_t c)
{
    if (!s || maxw <= 0) return;
    if (gfx_textsw(s) <= maxw) { text_sm_impl(x, y, s, 0, c); return; }
    int ux = x;
    const char *p = s;
    while (*p)
    {
        const char *save = p;
        uint32_t cp = u8dec(&p);
        int adv = cp_adv_sm(cp);
        if ((ux - x) + adv + 11 > maxw) { p = save; break; }
        draw_cp_sm(ux, y, cp, c);
        ux += adv;
    }
    draw_cp_sm(ux, y, 0x2026, c);
}

void gfx_textsc_fit(int xc, int y, const char *s, int maxw, uint16_t c)
{
    int w = gfx_textsw(s);
    if (w > maxw) w = maxw;
    gfx_texts_fit(xc - w / 2, y, s, maxw, c);
}

void gfx_textsr_fit(int xr, int y, const char *s, int maxw, uint16_t c)
{
    int w = gfx_textsw(s);
    if (w > maxw) w = maxw;
    gfx_texts_fit(xr - w, y, s, maxw, c);
}

int gfx_logow(const char *s)
{
    if (!s) return 0;
    int w = 0;
    while (*s) { uint32_t cp = u8dec(&s); w += cp_adv_lg(cp); }
    return w;
}

void gfx_logo(int x, int y, const char *s, uint16_t c)
{
    if (!s) return;
    int ux = x;
    while (*s)
    {
        uint32_t cp = u8dec(&s);
        draw_cp_lg(ux, y, cp, c);
        ux += cp_adv_lg(cp);
    }
}
