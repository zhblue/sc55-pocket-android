/* lcd_raster.cpp — 把 GS-55 原生引擎的 LcdFrame 画成 SC-55 面板液晶点阵
 *
 * 布局常数取自上游 Plugins/Source/GS55Lcd.h：741x268 画布，8 个文字域
 * （PART / INSTRUMENT / LEVEL / PAN / REVERB / CHORUS / K SHIFT / MIDI CH），
 * 16 通道电平表（两段 8 格）。字模用 HD44780 A00 ROM（SC-55 液晶同一套
 * 5x8 点阵），点 5px、间隙 1px、字距 6px —— 与 GS55Lcd 的 dot/dotGap/
 * characterGap 一致。
 *
 * 输出格式沿用旧核心的 BGRA-in-uint32（低字节 = R），ui.c 的缩放/取墨
 * 逻辑不需要改动。
 */
#include "lcd_raster.h"
#include "hd44780_font.h"
#include "GS55Engine.h"

#include <cstring>
#include <vector>

namespace
{
constexpr int W = 741, H = 268;
constexpr int dot = 5, dotGap = 1, charGap = 6;
constexpr float meterLeft = 294, meterColumn = 26, cellWidth = 24, cellHeight = 9, cellPitch = 11;
constexpr float meterBlockTop[2] = { 71, 159 };

// 面板液晶配色（RGB）
constexpr unsigned bgRgb = 0xFF9A18;      // 液晶底色（真机琥珀，比旧版更亮更黄）
constexpr unsigned litRgb = 0x000000;     // 点亮点
constexpr unsigned unlitRgb = 0xE2800D;   // 熄灭点（真机未点亮格偏淡橙）
constexpr unsigned noRomRgb = 0x707070;   // 无 ROM 时的灰底

inline uint32_t pack(unsigned rgb)
{
    // 0x00BBGGRR，与旧核心 Port_LcdBuffer 的字节序一致
    const uint32_t r = (rgb >> 16) & 0xff, g = (rgb >> 8) & 0xff, b = rgb & 0xff;
    return r | (g << 8) | (b << 16);
}

struct Canvas
{
    uint32_t *px;
    explicit Canvas(uint32_t *buffer) : px(buffer) {}

    void fill(uint32_t colour)
    {
        for (int i = 0; i < W * H; i++) px[i] = colour;
    }

    void rect(int x, int y, int w, int h, uint32_t colour)
    {
        if (x < 0) { w += x; x = 0; }
        if (y < 0) { h += y; y = 0; }
        if (x + w > W) w = W - x;
        if (y + h > H) h = H - y;
        for (int j = 0; j < h; j++)
        {
            uint32_t *row = px + (size_t)(y + j) * W + x;
            for (int i = 0; i < w; i++) row[i] = colour;
        }
    }

    // 一个 5x8 点阵字符：rows[8] 每字节 5 位（bit4 = 最左）
    /* 只画点亮的点：真机 SC-55 的液晶在字符区没有"未点亮格"的底纹，
     * 空白处就是纯琥珀底，只有电平表那一块是特意画出来的淡橙格。 */
    void glyph(int x, int y, const uint8_t *rows, int size, int gap, uint32_t lit, uint32_t unlit)
    {
        (void)unlit;
        for (int r = 0; r < 8; r++)
        {
            const unsigned bits = rows[r];
            for (int c = 0; c < 5; c++)
                if ((bits >> (4 - c)) & 1)
                    rect(x + c * (size + gap), y + r * (size + gap), size, size, lit);
        }
    }

    int text(int x, int y, const char *s, int size, int gap, uint32_t lit, uint32_t unlit, int extraGap = 0)
    {
        int cx = x;
        const int pitch = 5 * (size + gap) + extraGap;
        for (; *s; s++)
        {
            const uint8_t *rows = hd44780::hd44780A00Rows[(unsigned char)*s].data();
            glyph(cx, y, rows, size, gap, lit, unlit);
            cx += pitch;
        }
        return cx;
    }
};

struct Snapshot
{
    bool valid = false;
    GS55Engine::LcdFrame frame{};
};

Snapshot g_previous;
uint32_t g_rasterImage[W * H];
bool g_painted = false;
} // namespace

void lcd_raster_reset(void)
{
    g_previous.valid = false;
    g_painted = false;
}

/* 只在内容变化时重画；返回是否重画 */
int lcd_raster_update(GS55Engine *engine, uint32_t **buffer, int *width, int *height, int *stride)
{
    if (buffer) *buffer = g_rasterImage;
    if (width) *width = W;
    if (height) *height = H;
    if (stride) *stride = W;
    if (! engine) return 0;

    GS55Engine::LcdFrame frame;
    const bool available = engine->getLcdFrame(frame);
    if (g_painted && g_previous.valid && available
        && std::memcmp(&frame, &g_previous.frame, sizeof(frame)) == 0)
        return 0;

    Canvas canvas(g_rasterImage);
    const uint32_t lit = pack(litRgb), unlit = pack(unlitRgb);

    if (! available || ! frame.enabled)
    {
        canvas.fill(pack(noRomRgb));
        g_previous.valid = false;
        g_painted = true;
        return 1;
    }

    canvas.fill(pack(bgRgb));

    /* 文字域：PART / INSTRUMENT / LEVEL / PAN / REVERB / CHORUS / K SHIFT / MIDI CH
     * 坐标全部落在 6px 点格上（36 = 6 格），这样按 3x3 源块降采样时不会错位。 */
    static const int placeX[8] = { 36, 144, 36, 156, 36, 156, 36, 156 };
    static const int placeY[8] = { 2, 2, 74, 74, 146, 146, 218, 218 };
    const std::array<const uint8_t *, 8> text {
        frame.part.data(), frame.instrument.data(), frame.level.data(), frame.pan.data(),
        frame.reverb.data(), frame.chorus.data(), frame.keyShift.data(), frame.midiChannel.data()
    };
    const int columns[8] = { 2, 16, 3, 3, 3, 3, 3, 3 };

    for (int field = 0; field < 8; field++)
    {
        const uint8_t *src = text[(size_t)field];
        uint8_t buf[18];
        int cells = columns[field];

        if (field == 0)                       /* PART：真机两位数 "01" */
        {
            int num = 0;
            for (int c = 0; c < 8 && src[c]; c++)
                if (src[c] >= '0' && src[c] <= '9') num = num * 10 + (src[c] - '0');
            buf[0] = (uint8_t)('0' + (num / 10) % 10);
            buf[1] = (uint8_t)('0' + num % 10);
            cells = 2;
        }
        else if (field == 1)                  /* INSTRUMENT："001 Piano 1" */
        {
            int num = 0;
            for (int c = 0; c < 3 && src[c]; c++)
                if (src[c] >= '0' && src[c] <= '9') num = num * 10 + (src[c] - '0');
            buf[0] = (uint8_t)('0' + (num / 100) % 10);
            buf[1] = (uint8_t)('0' + (num / 10) % 10);
            buf[2] = (uint8_t)('0' + num % 10);
            for (int c = 3; c < 16; c++) buf[c] = src[c] ? src[c] : (uint8_t)' ';
        }
        else                                  /* 参数值：3 位右对齐 */
        {
            uint8_t tmp[3] = { ' ', ' ', ' ' };
            for (int c = 0; c < 3; c++) tmp[c] = src[c] ? src[c] : (uint8_t)' ';
            int lead = 0;
            while (lead < 3 && tmp[lead] == ' ') lead++;
            int n = 0;
            while (lead + n < 3) { buf[n] = tmp[lead + n]; n++; }
            while (n < 3) buf[n++] = ' ';
        }

        int x = placeX[field];
        const int y = placeY[field];
        if (x + cells * 36 > W) cells = (W - x) / 36;
        for (int c = 0; c < cells; c++)
        {
            const uint8_t code = buf[c];
            const uint8_t *rows;
            if (code < 16)
                rows = frame.glyphs[(size_t)(code & 7)].data();   /* 8 个自定义字模 */
            else
                rows = hd44780::hd44780A00Rows[code].data();
            canvas.glyph(x, y, rows, dot, dotGap, lit, unlit);
            x += 5 * (dot + dotGap) + charGap;
        }
    }

    // 丝印标签：小号点阵，贴在数值上方
    /* 丝印标签：保持上游 GS55Lcd 的 2px 点小号字模，位置按 4 行版式排开，
     * 不上采样也不换字号 —— 整幅等比缩放时它们会自然变成淡墨小字。 */
    canvas.text(38, 50, "LEVEL", 2, 0, lit, unlit, 2);
    canvas.text(158, 50, "PAN", 2, 0, lit, unlit, 2);
    canvas.text(38, 122, "REVERB", 2, 0, lit, unlit, 1);
    canvas.text(158, 122, "CHORUS", 2, 0, lit, unlit, 1);
    canvas.text(38, 194, "K SHIFT", 2, 0, lit, unlit, 1);
    canvas.text(158, 194, "MIDI CH", 2, 0, lit, unlit, 1);

    // 电平表刻度：11 个点，两端与中间略大
    for (int i = 0; i <= 10; i++)
    {
        const int y = 73 + (i * 164) / 10;
        const int r = (i % 5 == 0) ? 3 : 2;
        canvas.rect(287 - r, y - r, 2 * r, 2 * r, lit);
    }

    // 16 通道电平：两段各 8 格
    for (int part = 0; part < 16; part++)
    {
        const unsigned level = frame.meter[(size_t)part];
        for (int block = 0; block < 2; block++)
        {
            for (int row = 0; row < 8; row++)
            {
                bool isLit;
                if (frame.meterFromGlyphs)
                {
                    const auto &glyph = frame.glyphs[(size_t)((part / 5) * 2 + block)];
                    isLit = ((glyph[(size_t)row] >> (4 - part % 5)) & 1) != 0;
                }
                else
                {
                    const unsigned threshold = (unsigned)(block == 0 ? 16 - row : 8 - row);
                    isLit = level >= threshold;
                }
                canvas.rect((int)(meterLeft + part * meterColumn),
                            (int)(meterBlockTop[block] + row * cellPitch),
                            (int)cellWidth, (int)cellHeight, isLit ? lit : unlit);
            }
        }
    }

    // 通道号 1..16（两位数占两格，别用 '1'+part 拼字符）
    for (int part = 0; part < 16; part++)
    {
        char label[4];
        const int number = part + 1;
        if (number < 10) { label[0] = (char)('0' + number); label[1] = 0; }
        else { label[0] = (char)('0' + number / 10); label[1] = (char)('0' + number % 10); label[2] = 0; }
        const int digits = number < 10 ? 1 : 2;
        const int w = digits * 8;
        /* 通道号用"熄灭点"那档淡橙：16 个两位数在 246px 的屏幕上本来就挤，
         * 压暗一档能保住刻度的形，又不会抢主字符的视线。 */
        canvas.text((int)(meterLeft + part * meterColumn) + (int)(cellWidth - w) / 2, 250,
                    label, 2, 0, lit, unlit);
    }

    g_previous.frame = frame;
    g_previous.valid = true;
    g_painted = true;
    return 1;
}