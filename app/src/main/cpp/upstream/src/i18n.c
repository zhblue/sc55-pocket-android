/* i18n.c — 中英文对照表（en <-> zh 双向） */
#include <string.h>
#include "i18n.h"

int g_lang = 0; /* 0 = 中文（默认），1 = English */

typedef struct { const char *en; const char *zh; } pair_t;

static const pair_t tbl[] = {
    /* 顶栏 / 面板 */
    { "VOLUME",              "音量" },
    { "PHONES",              "耳机" },
    { "MIDI IN",             "MIDI 输入" },
    { "MIDI OUT",            "MIDI 输出" },
    { "SOUND",               "音源" },
    { "INSTR",               "音色" },
    { "SEQ",                 "顺序" },
    { "SHUF",                "乱序" },
    { "AUTO",                "续播" },
    { "HOLD",                "停播" },
    { "FAV",                 "收藏" },
    { "PLAYLIST",            "播放列表" },
    { "ADD FAV",             "已收藏" },
    { "UNFAV",               "已取消" },
    { "RELOAD",              "已重扫" },
    { "NO TRACK",            "无曲目" },
    { "UNMUTE",              "解除静音" },
    { "RESET",               "复位" },
    { "2x OVERSAMPLE",       "输出静音" },
    { "CORE",                "核心" },
    { "PLAYER",              "自绘" },
    { "FULL",                "全屏" },
    { "GS RST",              "GS" },
    { "GM RST",              "GM" },
    { "ALL",                 "全部" },
    { "MUTE",                "静音" },
    { "PART",                "声部" },
    { "INST",                "音色" },
    { "KEY",                 "移调" },
    { "LEVEL",               "电平" },
    { "CH",                  "通道" },
    { "PAN",                 "声像" },
    { "REVERB",              "混响" },
    { "CHORUS",              "合唱" },
    { "NO TRACK LOADED",     "未加载曲目" },
    { "TAB > PLAY  ENTER > LOAD", "TAB 播放页  ENTER 加载" },
    { "PUT .mid IN ~/sc55-midi",  "把 .mid 放进 ~/sc55-midi" },
    { "GS READY",            "GS 就绪" },
    { "ROM MISSING",         "缺少 ROM" },
    { "NO GS",               "无 GS" },
    { "LOOP",                "循环" },
    { "ONCE",                "单次" },
    { "ROM",                 "ROM" },

    /* 标签栏 */
    { "PANEL",               "面板" },
    { "LCD",                 "液晶" },
    { "PLAY",                "播放" },
    { "EQ",                  "均衡" },
    { "DAC",                 "DAC" },
    { "DIAG",                "诊断" },

    /* PLAY */
    { "PLAYLIST",            "播放列表" },
    { "FILE",                "首" },
    { "FILES",               "首" },
    { "NO .MID FOUND",       "未找到 .mid" },
    { "PUT FILES IN:",       "请放入目录:" },
    { "PAUSED",              "暂停" },
    { "PLAYING",             "播放中" },
    { "STOP",                "停止" },
    { "IDLE",                "空闲" },
    { "SPD",                 "速度" },
    { "TRN",                 "移调" },
    { "CH MUTE",             "通道静音" },
    { "ON",                  "开" },
    { "OFF",                 "关" },

    /* EQ */
    { "10-BAND GRAPHIC EQ",  "10 段图形均衡器" },
    { "ACTIVE",              "启用" },
    { "BYPASS",              "直通" },
    { "^v GAIN  P PRESET  E BYPASS  S RESET", "上下 增益  P 预设  E 直通  S 重置" },
    { "SHAKE C/IMU",         "摇一摇 C/IMU" },
    { "ARROWS PAN   P MODE   F BACK", "方向键 平移   P 模式   F 返回" },
    { "P MODE   F BACK",     "P 模式   F 返回" },
    { "HOLD ESC TO QUIT",    "长按 ESC 退出" },
    { "FULL 1:1",            "全屏 1:1" },
    { "COVER",               "铺满" },
    { "CONTAIN",             "整幅" },
    { "DOT 1:1",             "点阵直出" },
    { "LOAD FAILED",         "载入失败" },
    { "PRESET",              "预设" },

    /* DAC */
    { "DAC / AMP CHAIN",     "DAC / 放大链路" },
    { "NO DAC",              "无 DAC" },
    { "RATE",                "输出采样率" },
    { "BIT DEPTH",           "位深" },
    { "DITHER",              "抖动" },
    { "LIMITER",             "软限幅" },
    { "DC BLOCK",            "隔直滤波" },
    { "DE-EMPHASIS",         "去加重" },
    { "STEREO WIDTH",        "立体声宽度" },
    { "MONO",                "单声道" },
    { "AMP GAIN",            "放大增益" },
    { "2x OVERSAMPLE",       "2x 过采样" },
    { "MASTER",              "总音量" },
    { "GAIN",                "增益" },
    { "RESET DSP",           "重置 DSP" },
    { "ENTER",               "按 ENTER" },
    { "66k",                 "66k" },
    { "16bit",               "16bit" },
    { "LIMIT",               "限幅" },
    { "AMP",                 "功放" },

    /* DIAG */
    { "DIAGNOSTICS",         "诊断" },
    { "CORE RATE",           "核心速率" },
    { "ROM SET",             "ROM 套装" },
    { "OUT RATE",            "输出速率" },
    { "FIFO",                "缓冲" },
    { "DEPTH",               "位深" },
    { "XRUN",                "欠载" },
    { "RESAMPLE",            "重采样" },
    { "FPS",                 "帧率" },
    { "FRAMES",              "帧数" },
    { "UPTIME",              "运行时长" },
    { "DAC DEV",             "DAC 设备" },
    { "NOT FOUND",           "未找到" },
    { "OK",                  "正常" },
    { "FAIL",                "失败" },
    { "CORE IDLE - ROM NOT LOADED", "核心空闲 - 未加载 ROM" },

    /* 新增：语言 / 配色 / IMU */
    { "THEME",               "配色" },
    { "LANG",                "语言" },
    { "IMU",                 "重力" },
    { "SHAKE",               "摇一摇" },
    { "NO IMU",              "无 IMU" },

    /* 全屏面板页 */
    { "SC-55 PANEL",         "SC-55 真实面板" },
    { "FIT 1/3",             "适配 1/3" },
    { "1:1",                 "1:1" },

    /* toast */
    { "PART SELECT",         "选择声部" },
    { "KEY SHIFT",           "按键移调" },
    { "1:1 NATIVE",          "1:1 原生像素" },
    { "DSP RESET",           "DSP 重置" },
    { "EQ ON",               "EQ 开启" },
    { "EQ BYPASS",           "EQ 直通" },
    { "LOOP ON",             "循环开" },
    { "LOOP OFF",            "循环关" },
    { "PAUSE",               "暂停" },
    { "FULLSCREEN  P=1:1",   "全屏适配  P=1:1" },
    { "FULLSCREEN 1:1  P=FIT  ←→↑↓ 平移", "全屏 1:1  P=适配  方向键平移" },
    { "F = FULLSCREEN PANEL","F = 全屏真实面板" },
    { "F FULL | I LANG | C COLOR | SHAKE", "F 全屏 | I 中英 | C 配色 | 摇一摇换色" },
    { "输出率跟随 ROM 主时钟", "OUT RATE FOLLOWS ROM CLOCK" },
    { "LANGUAGE",            "语言" },
    { "COLOR",               "配色" },

    /* 配色名 */
    { "AMBER",               "琥珀" },
    { "JADE",                "翡翠" },
    { "ICE BLUE",            "冰蓝" },
    { "VIOLET",              "紫晶" },
    { "CRIMSON",             "赤焰" },
    { "PAPER WHITE",         "纸白" },
    { "NEON PINK",           "霓虹" },
};

static const int tbl_n = (int)(sizeof(tbl) / sizeof(tbl[0]));

const char *i18n(const char *s)
{
    if (!s || !s[0]) return s;
    if (g_lang == 0)
    {
        for (int i = 0; i < tbl_n; i++)
            if (!strcmp(s, tbl[i].en)) return tbl[i].zh;
    }
    else
    {
        for (int i = 0; i < tbl_n; i++)
            if (!strcmp(s, tbl[i].zh)) return tbl[i].en;
    }
    return s;
}

const char *i18n_langname(int lang) { return lang ? "EN" : "中文"; }

void i18n_set(int lang) { g_lang = lang ? 1 : 0; }
int  i18n_get(void) { return g_lang; }