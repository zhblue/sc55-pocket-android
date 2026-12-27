/* ui.h */
#pragma once
#include "app.h"

void ui_draw(void);
void ui_draw_view(int view);                 /* 画单个视图到 g_fb（不含 OSD） */
void ui_key(skey_t k, int down);
void ui_key_view(skey_t k, int down, int view); /* 把分视图按键发给指定面板 */
void ui_tick(void);

/* LCD 实体配色（摇一摇 / C 键） */
const char *ui_theme_name(void);
void        ui_theme_set(int idx);
void        ui_theme_next(void);
int         ui_theme_get(void);

/* 中英文切换 */
void        ui_lang_set(int lang);
void        ui_lang_toggle(void);

/* 每帧轮询 IMU，检测到摇一摇自动换配色 */
void        ui_imu_poll(void);