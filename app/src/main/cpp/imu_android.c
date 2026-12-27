/* imu_android.c — Android 平台 IMU 适配
 * 摇一摇由 Java 层 SensorManager 检测后调用 nativeShake()，
 * 这里只提供上游 ui_imu_poll() 所需的空实现。
 */
#include "imu.h"

int imu_init(void) { return 0; }
int imu_ok(void) { return 0; }
void imu_last(float *x, float *y, float *z) { *x = *y = *z = 0.f; }
void imu_suspend(int on) { (void)on; }
int imu_read(float *x, float *y, float *z) { *x = *y = *z = 0.f; return -1; }
int imu_tick(void) { return 0; }
