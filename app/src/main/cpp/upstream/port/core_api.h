/* core_api.h — Nuked-SC55 核心的 C 接口（供 UI 层调用） */
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 启动核心。romdir 为存放 rom1.bin/rom2.bin/waverom*.bin 的目录。
 * 返回 0 = 成功（核心线程已在跑），>0 = 失败（1 = ROM 缺失/损坏，2 = 音频/其他） */
int  nuked_boot(const char *romdir);

int  nuked_ok(void);                 /* 1 = 核心在跑 */
int  nuked_rate(void);               /* 核心原生采样率 66207 / 64000 */
int  nuked_read(int16_t *dst, int frames); /* 取立体声 S16 帧 */
int  nuked_fifo(void);               /* 环形缓冲占用百分比 0..100 */
int  nuked_avail(void);              /* 环形缓冲中可读帧数 */
void nuked_midi(const uint8_t *data, int len); /* 喂 MIDI 字节流 */
void nuked_buttons(uint32_t mask);   /* 面板按键位掩码 */
uint32_t nuked_buttons_get(void);
/* 读取仿真器渲染出的 LCD 点阵（BGRA，*w x *h，通常是 741x268） */
const uint32_t *nuked_lcd(int *w, int *h, int *stride);
void nuked_stop(void);
unsigned long nuked_midi_bytes(void);   /* 已送入核心的 MIDI 字节数 */
unsigned long nuked_uart_drop(void);    /* UART 环形缓冲满而丢弃的字节数 */

#ifdef __cplusplus
}
#endif