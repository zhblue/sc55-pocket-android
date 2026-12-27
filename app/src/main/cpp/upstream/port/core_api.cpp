/* core_api.cpp — 把 masanaohayashi/Nuked-SC55（GS-55 原生引擎）包装成旧
 * core_api 的 C 接口，让 src/ 里的 UI/播放器/DAC 链一行不改就能跑在新核心上。
 *
 * 与旧 H8 仿真核心的差别：
 *   - 原生引擎固定 32000 Hz（sc55::NativeSynth::sampleRate），不再是 66207；
 *   - 音频由播放线程按需拉取（render），不再有独立的生产线程；
 *   - 面板液晶由引擎的 LcdFrame（文字域 + 电平表）重画成 741x268 点阵；
 *   - 没有 H8 指令/定时器统计，相关接口返回引擎自己的计数。
 */
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "GS55Engine.h"
#include "core_api.h"
#include "lcd_raster.h"

namespace
{
GS55Engine *g_engine = nullptr;
int g_ok = 0;
int g_fail = 0;
unsigned long g_midi_bytes = 0;
unsigned long g_uart_drop = 0;
uint32_t g_buttons = 0;
std::vector<float> g_left, g_right;

/* 原生引擎是"被拉才渲染"，而旧 UI/播放器/体检工具都按"核心一直在后台产帧、
 * avail>0 才去 read"的模型写。这里补一层内部缓冲：avail() 负责把缓冲填到
 * prefillFrames，read() 直接从缓冲取，取不够就现渲染。这样两条模型都能跑。 */
constexpr int ringFrames = 16384;     /* 缓冲总帧数（立体声帧） */
constexpr int prefillFrames = 1600;   /* 先给 50ms 余量，avail() 才有数 */
int16_t g_ring[ringFrames * 2];
int g_ringHead = 0;   /* 读位置 */
int g_ringCount = 0;  /* 已缓存帧数 */

/* 旧 UI 的模式是"读光为止（while avail>=256 读）"，所以 avail 不能一调就补满，
 * 必须像真·后台产帧那样按时钟放行：available = 时钟产出的帧数 - 已取走的帧数。 */
std::chrono::steady_clock::time_point g_clockStart;
unsigned long long g_consumed = 0;

long long clockProducedFrames()
{
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - g_clockStart).count();
    return (long long)ms * 32000 / 1000 + prefillFrames;
}

int framesAvailable()
{
    long long produced = clockProducedFrames();
    if (produced < (long long)g_consumed) produced = (long long)g_consumed;  /* 消费超前 → 重新对齐 */
    const long long queued = produced - (long long)g_consumed;
    if (queued > ringFrames) return ringFrames;
    return (int)queued;
}

/* SC-55 真机是 24 复音；原 32 会凭空多烧 1/3 的合成开销（手机上直接拖慢实时率） */
constexpr int maxVoices = 24;

void renderInto(int16_t *dst, int frames)
{
    if (!g_engine) { std::memset(dst, 0, (size_t)frames * 4); return; }
    if ((int)g_left.size() < frames)
    {
        g_left.resize((size_t)frames);
        g_right.resize((size_t)frames);
    }
    g_engine->render(g_left.data(), g_right.data(), frames);
    for (int i = 0; i < frames; i++)
    {
        const int32_t il = (int32_t)(g_left[(size_t)i] * 32767.0f);
        const int32_t ir = (int32_t)(g_right[(size_t)i] * 32767.0f);
        dst[2 * i] = (int16_t)(il > 32767 ? 32767 : (il < -32768 ? -32768 : il));
        dst[2 * i + 1] = (int16_t)(ir > 32767 ? 32767 : (ir < -32768 ? -32768 : ir));
    }
}

void ringFill(int target)
{
    while (g_ringCount < target && g_ringCount < ringFrames && g_engine)
    {
        const int wp = (g_ringHead + g_ringCount) % ringFrames;
        int chunk = ringFrames - wp;          /* 写指针到回绕点的连续空间 */
        const int need = target - g_ringCount;
        if (chunk > need) chunk = need;
        if (chunk > 512) chunk = 512;
        renderInto(&g_ring[wp * 2], chunk);
        g_ringCount += chunk;
    }
}

int ringPop(int16_t *dst, int frames)
{
    int done = 0;
    while (done < frames)
    {
        if (g_ringCount == 0)
        {
            /* 精确按需渲染：不做 50ms 预读。预读会在 MIDI 事件到达前先算好音频，
             * 导致音符落点最多滞后 50ms，听感上是节奏发飘。 */
            ringFill(frames - done);
        }
        if (g_ringCount == 0)   /* 引擎不可用：安静输出 */
        {
            std::memset(dst + (size_t)done * 2, 0, (size_t)(frames - done) * 4);
            return frames;
        }
        int chunk = g_ringCount;
        const int contig = ringFrames - g_ringHead;
        if (chunk > contig) chunk = contig;
        const int need = frames - done;
        if (chunk > need) chunk = need;
        std::memcpy(dst + (size_t)done * 2, &g_ring[(size_t)g_ringHead * 2], (size_t)chunk * 4);
        g_ringHead = (g_ringHead + chunk) % ringFrames;
        g_ringCount -= chunk;
        done += chunk;
    }
    return frames;
}

std::string cacheDirectory()
{
    if (const char *env = std::getenv("SC55_CACHE_DIR")) return env;
    // /tmp 每次开机清空；重生成代价只有几百毫秒
    return "/tmp/sc55-native-cache";
}
} // namespace

extern "C" int nuked_boot(const char *romdir)
{
    if (g_ok) return 0;
    const std::string directory = romdir ? romdir : ".";
    if (!GS55Engine::hasRomSet(directory))
    {
        GS55Engine::logRomSetDiagnostics(directory);
        g_fail = 1;
        return 1;
    }

    g_engine = new GS55Engine();
    const bool ok = g_engine->initialise(directory, 32000.0, cacheDirectory(), maxVoices);
    if (!ok)
    {
        std::fprintf(stderr, "[sc55] engine init failed: %s\n", g_engine->getError().c_str());
        delete g_engine;
        g_engine = nullptr;
        g_fail = 2;
        return 2;
    }
    g_ok = 1;
    g_fail = 0;
    g_ringHead = 0;
    g_ringCount = 0;
    g_consumed = 0;
    g_clockStart = std::chrono::steady_clock::now();
    lcd_raster_reset();
    return 0;
}

extern "C" int nuked_ok(void) { return g_ok; }

extern "C" int nuked_rate(void) { return 32000; }

extern "C" int nuked_read(int16_t *dst, int frames)
{
    if (frames <= 0) return 0;
    if (!g_ok || !g_engine)
    {
        std::memset(dst, 0, (size_t)frames * 4);
        return frames;
    }
    const int got = ringPop(dst, frames);
    g_consumed += (unsigned long long)frames;
    return got;
}

extern "C" int nuked_fifo(void)
{
    if (!g_ok || !g_engine) return 0;
    return framesAvailable() * 100 / ringFrames;
}

extern "C" int nuked_avail(void)
{
    if (!g_ok || !g_engine) return 0;
    return framesAvailable();
}

/* 丢弃已渲染但尚未播出的帧（seek / 暂停 / 切曲时调用，避免旧音频尾音先播出来） */
extern "C" void nuked_flush(void)
{
    g_ringHead = 0;
    g_ringCount = 0;
}

extern "C" void nuked_midi(const uint8_t *data, int len)
{
    if (len <= 0) return;
    g_midi_bytes += (unsigned long)len;
    if (!g_ok || !g_engine) return;
    g_engine->sendMidi(data, len);
}

extern "C" void nuked_buttons(uint32_t mask) { g_buttons = mask; }

extern "C" uint32_t nuked_buttons_get(void) { return g_buttons; }

extern "C" const uint32_t *nuked_lcd(int *w, int *h, int *stride)
{
    uint32_t *buffer = nullptr;
    int width = 0, height = 0, step = 0;
    lcd_raster_update(g_ok ? g_engine : nullptr, &buffer, &width, &height, &step);
    if (w) *w = width;
    if (h) *h = height;
    if (stride) *stride = step;
    return buffer;
}

extern "C" unsigned long nuked_midi_bytes(void) { return g_midi_bytes; }

extern "C" unsigned long nuked_uart_drop(void) { return g_uart_drop; }

extern "C" unsigned long nuked_uart_backlog_max(void) { return 0; }

extern "C" unsigned long long nuked_prod_total(void)
{
    if (!g_ok || !g_engine) return 0;
    return (unsigned long long)g_engine->getDebugState().sourceSamplesProduced;
}

extern "C" unsigned long long nuked_instr_total(void)
{
    if (!g_ok || !g_engine) return 0;
    return (unsigned long long)g_engine->getDebugState().renderedFrames;
}

extern "C" unsigned long long nuked_timer_reads(void) { return 0; }

extern "C" unsigned long long nuked_timer_clocks(void) { return 0; }

extern "C" void nuked_stop(void)
{
    if (!g_ok) return;
    g_ok = 0;
    delete g_engine;
    g_engine = nullptr;
    lcd_raster_reset();
}

/* 自检用：把当前液晶点阵存成 PPM（与旧核心同名接口） */
extern "C" void Port_LcdDumpPpm(const char *path)
{
    int w = 0, h = 0, stride = 0;
    const uint32_t *image = nuked_lcd(&w, &h, &stride);
    if (!image || w <= 0 || h <= 0) return;
    FILE *f = std::fopen(path, "wb");
    if (!f) return;
    std::fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int y = 0; y < h; y++)
    {
        for (int x = 0; x < w; x++)
        {
            const uint32_t c = image[(size_t)y * stride + x];
            unsigned char px[3] = { (unsigned char)(c & 0xff),
                                    (unsigned char)((c >> 8) & 0xff),
                                    (unsigned char)((c >> 16) & 0xff) };
            std::fwrite(px, 1, 3, f);
        }
    }
    std::fclose(f);
}