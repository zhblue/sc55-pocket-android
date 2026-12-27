/* lcd_raster.h — GS-55 原生引擎 → SC-55 面板液晶点阵（741x268） */
#pragma once
#include <stdint.h>

#ifdef __cplusplus
class GS55Engine;
extern "C" {
#else
typedef struct GS55Engine GS55Engine;
#endif

/* 清掉缓存，下一次 update 必定重画 */
void lcd_raster_reset(void);

/* 需要新帧时重画；返回 1 = 已重画，0 = 沿用上一帧。
 * buffer 指向 741x268 的 BGRA(uint32) 画布，stride = 741。 */
int lcd_raster_update(GS55Engine *engine, uint32_t **buffer, int *width, int *height, int *stride);

#ifdef __cplusplus
}
#endif