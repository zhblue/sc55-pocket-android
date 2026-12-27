/* imu.h — BMI270 加速度计（/sys/bus/iio）摇一摇检测 */
#pragma once

int  imu_init(void);                                  /* 0 = 就绪 */
int  imu_ok(void);
int  imu_read(float *x, float *y, float *z);          /* 单位 g；0 = 成功 */
int  imu_tick(void);                                  /* 每帧调用；返回 1 = 检测到摇一摇 */
void imu_suspend(int on);
void imu_last(float *x, float *y, float *z);          /* 最近一次读数（g）*/