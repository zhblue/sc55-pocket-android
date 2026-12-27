/* imu.c — BMI270 加速度计读取 + 摇一摇（shake）边沿检测 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <dirent.h>
#include <time.h>
#include "imu.h"

static char   g_dir[160];
static float  g_scale = 0.000598f;   /* m/s^2 per LSB，默认 BMI270 ±2g */
static int    g_ok;
static int    g_susp;

static float  g_lx, g_ly, g_lz;
static float  g_ema = 1.0f;
static unsigned long long g_last_ms;
static int    g_primed;

static unsigned long long ms_now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (unsigned long long)ts.tv_sec * 1000ull + ts.tv_nsec / 1000000ull;
}

static int read_f(const char *path, float *out)
{
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    int r = (fscanf(f, "%f", out) == 1) ? 0 : -1;
    fclose(f);
    return r;
}

static int read_i(const char *path, int *out)
{
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    int r = (fscanf(f, "%d", out) == 1) ? 0 : -1;
    fclose(f);
    return r;
}

int imu_init(void)
{
    g_ok = 0;
    g_dir[0] = 0;
    /* 1) 优先按 name 找 bmi270 */
    DIR *d = opendir("/sys/bus/iio/devices");
    if (d)
    {
        struct dirent *e;
        while ((e = readdir(d)))
        {
            if (strncmp(e->d_name, "iio:device", 10) != 0) continue;
            char p[220], name[64] = { 0 };
            snprintf(p, sizeof(p), "/sys/bus/iio/devices/%s/name", e->d_name);
            FILE *f = fopen(p, "r");
            if (!f) continue;
            if (fscanf(f, "%63s", name) != 1) name[0] = 0;
            fclose(f);
            if (strstr(name, "bmi270") || strstr(name, "bmi"))
            {
                snprintf(g_dir, sizeof(g_dir), "/sys/bus/iio/devices/%s", e->d_name);
                break;
            }
        }
        closedir(d);
    }
    if (!g_dir[0]) return -1;

    char p[220];
    snprintf(p, sizeof(p), "%s/in_accel_scale", g_dir);
    float sc;
    if (read_f(p, &sc) == 0 && sc > 0) g_scale = sc;

    snprintf(p, sizeof(p), "%s/in_accel_x_raw", g_dir);
    int v;
    if (read_i(p, &v) != 0) return -1;

    g_ok = 1;
    g_primed = 0;
    return 0;
}

int imu_ok(void) { return g_ok; }
void imu_last(float *x, float *y, float *z) { *x = g_lx; *y = g_ly; *z = g_lz; }
void imu_suspend(int on) { g_susp = on; }

int imu_read(float *x, float *y, float *z)
{
    if (!g_ok) return -1;
    char p[220];
    int rx, ry, rz;
    snprintf(p, sizeof(p), "%s/in_accel_x_raw", g_dir); if (read_i(p, &rx) != 0) return -1;
    snprintf(p, sizeof(p), "%s/in_accel_y_raw", g_dir); if (read_i(p, &ry) != 0) return -1;
    snprintf(p, sizeof(p), "%s/in_accel_z_raw", g_dir); if (read_i(p, &rz) != 0) return -1;
    /* m/s^2 -> g */
    *x = (float)rx * g_scale / 9.80665f;
    *y = (float)ry * g_scale / 9.80665f;
    *z = (float)rz * g_scale / 9.80665f;
    g_lx = *x; g_ly = *y; g_lz = *z;
    return 0;
}

/* 摇一摇：加速度模长相对重力基线的突跳 > 0.55g，且距上次触发 > 900ms */
int imu_tick(void)
{
    if (!g_ok || g_susp) return 0;
    float x, y, z;
    if (imu_read(&x, &y, &z) != 0) return 0;
    float mag = sqrtf(x * x + y * y + z * z);
    if (!g_primed) { g_ema = mag; g_primed = 1; return 0; }
    g_ema = g_ema * 0.90f + mag * 0.10f;
    float jerk = fabsf(mag - g_ema);
    unsigned long long t = ms_now();
    if (jerk > 0.55f && (t - g_last_ms) > 900)
    {
        g_last_ms = t;
        return 1;
    }
    return 0;
}