/* smf.h — 标准 MIDI 文件播放引擎 */
#pragma once
#include <stdint.h>

typedef struct smf_s smf_t;

smf_t *smf_load(const char *path);
void   smf_free(smf_t *s);

void   smf_play(smf_t *s, int loop);
void   smf_pause(smf_t *s, int on);
void   smf_stop(smf_t *s);
void   smf_seek(smf_t *s, uint32_t ms);
/* 每帧调用：按当前歌曲时钟发送到期事件 */
void   smf_tick(smf_t *s, uint64_t now_ms);

int      smf_playing(smf_t *s);
int      smf_is_paused(smf_t *s);
uint32_t smf_pos(smf_t *s);
uint32_t smf_len(smf_t *s);
int      smf_format(smf_t *s);
int      smf_ntracks(smf_t *s);
const char *smf_name(smf_t *s);
int  smf_ended(smf_t *s);            /* 非循环播放走到结尾 */
void smf_clear_ended(smf_t *s);
/* 只读头部，快速取 MIDI 里的曲子名（meta 0x03），不建事件表 */
int  smf_peek_title(const char *path, char *out, unsigned long osz);
/* MIDI 文本（SJIS/GBK/ASCII）统一转 UTF-8 */
int  midi_text_decode(const unsigned char *src, int n, char *out, unsigned long osz);
const char *smf_error(smf_t *s);

void smf_set_transpose(smf_t *s, int semis);
int  smf_transpose(smf_t *s);
void smf_set_speed(smf_t *s, int percent);     /* 50..200 */
int  smf_speed(smf_t *s);
void smf_mute(smf_t *s, int ch, int on);       /* ch 0..15 */
int  smf_muted(smf_t *s, int ch);

/* 音频线程与 UI 线程协作：全局递归锁 + 时间轴代次 */
void     smf_lock(void);
void     smf_unlock(void);
unsigned smf_generation(void);  /* play/stop/pause/seek 时递增，用于清空音频缓冲 */