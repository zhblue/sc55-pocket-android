/* gfx.h — 320x170 RGB565 软件渲染层 */
#pragma once
#include <stdint.h>
#include <stdarg.h>

#define SCR_W 320
#define SCR_H 170

#define RGB565(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))

/* SC-55 面板配色（真机为深炭灰机身 + 绿色液晶 + 橙色指示灯） */
#define C_BODY      RGB565(50, 49, 46)
#define C_BODY_D    RGB565(37, 36, 34)
#define C_BODY_L    RGB565(66, 64, 60)
#define C_EDGE      RGB565(20, 20, 19)
#define C_DARK      RGB565(26, 26, 24)
#define C_DARK2     RGB565(42, 42, 39)
#define C_LCD_BG    RGB565(10, 16, 12)
#define C_LCD_AMB   RGB565(150, 232, 96)
#define C_LCD_DIM   RGB565(52, 86, 40)
#define C_LCD_HI    RGB565(226, 255, 190)
#define C_LED_R     RGB565(240, 48, 32)
#define C_LED_G     RGB565(60, 230, 110)
#define C_ORANGE    RGB565(240, 150, 40)
#define C_TEXT      RGB565(214, 211, 202)
#define C_TEXT_D    RGB565(164, 161, 152)
#define C_WHITE     RGB565(248, 248, 244)
#define C_ACCENT    RGB565(214, 104, 36)

extern uint16_t g_fb[SCR_W * SCR_H];

void gfx_clear(uint16_t c);
void gfx_px(int x, int y, uint16_t c);
void gfx_fill(int x, int y, int w, int h, uint16_t c);
void gfx_rect(int x, int y, int w, int h, uint16_t c);
void gfx_hline(int x, int y, int w, uint16_t c);
void gfx_vline(int x, int y, int h, uint16_t c);
void gfx_blend(int x, int y, uint16_t c, int alpha /*0..16*/);
void gfx_vgrad(int x, int y, int w, int h, uint16_t c1, uint16_t c2);
void gfx_rrect(int x, int y, int w, int h, int r, uint16_t c, uint16_t fill);
void gfx_bar(int x, int y, int w, int h, int v, int vmax, uint16_t fg, uint16_t bg);
void gfx_knob(int cx, int cy, int r, int angle, uint16_t body, uint16_t cap);

int  gfx_textw(const char *s, int scale);
void gfx_text(int x, int y, const char *s, uint16_t c);       /* 5x7 */
void gfx_text2(int x, int y, const char *s, uint16_t c);      /* 10x14 */
void gfx_textn(int x, int y, const char *s, int n, uint16_t c);
void gfx_text2n(int x, int y, const char *s, int n, uint16_t c);
void gfx_text_r(int xr, int y, const char *s, uint16_t c);    /* 右对齐 */
void gfx_text_c(int xc, int y, const char *s, uint16_t c);    /* 居中 */
void gfx_text_s(int x, int y, const char *s, uint16_t c);     /* 紧凑行：汉字 10x10 */
int  gfx_textw_s(const char *s);
void gfx_text_fit(int x, int y, const char *s, int maxw, uint16_t c);   /* 限宽，超宽截断补 … */
void gfx_textr_fit(int xr, int y, const char *s, int maxw, uint16_t c); /* 右对齐 + 限宽 */
void gfx_textc_fit(int xc, int y, const char *s, int maxw, uint16_t c); /* 居中 + 限宽 */
void gfx_textf(int x, int y, uint16_t c, const char *fmt, ...);
/* 逐字节取字形（供 ROM 面板外框复用） */
const uint8_t *gfx_glyph(int ch);

/* 10px 紧凑抗锯齿字（次要标签、状态条） */
void gfx_texts(int x, int y, const char *s, uint16_t c);
int  gfx_textsw(const char *s);
void gfx_texts_fit(int x, int y, const char *s, int maxw, uint16_t c);
void gfx_textsc_fit(int xc, int y, const char *s, int maxw, uint16_t c);
void gfx_textsr_fit(int xr, int y, const char *s, int maxw, uint16_t c);
/* 16px Bold 丝印字（面板品牌标识） */
void gfx_logo(int x, int y, const char *s, uint16_t c);
int  gfx_logow(const char *s);

int  gfx_ppm(const char *path);   /* 导出预览图 */