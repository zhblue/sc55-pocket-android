# SC-55 Pocket for Android

把 [sipjjeo/sc55-pocket](https://github.com/sipjjeo/sc55-pocket)（v3.4.6）移植到 Android 的版本。
它不是 SoundFont 播放器，也不是“SC-55 风格皮肤”：应用内运行的是**真实的 Roland SC-55 (v1.21) GS/GM 原生合成引擎**
（[masanaohayashi/Nuked-SC55](https://github.com/masanaohayashi/Nuked-SC55) native engine 分支的 header-only C++ 实现），
配合 1:1 还原的 320×170 面板界面、741×268 点阵 LCD、SMF 播放器、10 段 EQ 与 DAC 链路。
支持 **Android 4.4+（API 19+）**，同一安装包内含 `arm64-v8a` 与 `armeabi-v7a` 两种原生库。

> ⚠️ **ROM 不随仓库或 APK 分发。** SC-55 v1.21 的 5 个 ROM（程序 ROM ×2 + Wave ROM ×3）是 Roland 的版权资产，
> 请由用户自备并通过应用内「ROM」按钮导入。没有 ROM 时界面仍可浏览和操作，但不会发声。

## 功能

- **原生引擎**：24 复音（SC-55 真机规格），GS/GM 兼容，32000 Hz 引擎原生输出。
- **六个视图**
  - `PANEL`：1:1 点阵面板，方向键、数值键、LCD 字符屏与电平表全部可交互
  - `LCD`：全屏点阵显示，可摇一摇 / `C` 键切换琥珀、冰蓝、翡翠、紫晶等液晶配色
  - `PLAY`：SMF (`.mid` / `.kar`) 播放器，曲名（Shift-JIS / GBK 自动解码）、列表、收藏夹、顺序 / 乱序、单曲 / 列表循环、自动续播、速度 25%–400%、移调、16 通道静音
  - `EQ`：10 段参量均衡（31.5 Hz–16 kHz）、预置曲线、BYPASS
  - `DAC`：前级增益（默认 +12 dB，可用左右键微调）、输出状态、限幅保护、音频统计
  - `DIAG`：运行诊断页
- **竖屏多面板同屏**：竖屏下纵向拼接 `[主视图, PLAY, EQ]`，按 320:170 原始比例整体缩放、宽度占满，每块面板都可以直接触摸；横屏为单视图全屏。
- **Android 音频**：`OpenSL ES` 输出（API 9+，兼容 Android 4.4 到最新系统）。优先 32000 Hz 直出；设备不接受 32000 Hz 时回退到 48000 / 44100 Hz，并启用三次插值重采样与抗混叠滤波。
- **稳定播放时钟**：生产者 / 消费者双线程 + 1 秒环形缓冲，MIDI 调度按已渲染帧数每 512 帧推进，播放速率只由声卡时钟决定。
- **后台播放**：前台服务 + 通知栏走带控制（上一曲 / 播放暂停 / 下一曲），息屏不中断。
- **输入方式**：虚拟十字键与功能键、直接点按面板、硬件 / 蓝牙键盘与媒体键。
- **文件导入**：ROM 与 MIDI 均通过系统文件选择器（SAF）导入，无需存储权限。Android 5.0+ 可选整个 ROM 文件夹；Android 4.4 请多选 5 个 ROM 文件（以及多选 `.mid` / `.kar`）。

## 安装

1. 从本仓库的 **Releases** 下载最新的 `SC55-Pocket-Android-v*-universal.apk`。
2. 要求：**Android 4.4+（API 19+）**，支持 `arm64-v8a` 与 `armeabi-v7a`（32 位 ARMv7 需要 NEON，Cortex-A8 及之后的 CPU 均支持；不支持 x86）。
3. 首次启动会自动弹出「需要 SC-55 ROM」提示：点右上角 **ROM**。
   - Android 5.0 及以上：可选 ROM 所在文件夹，或用「选择 ROM 文件」多选；
   - Android 4.4：点「选择 ROM 文件（多选）」，一次选中 5 个 ROM 文件。
   - 典型的 5 个文件：`sc55_rom1.bin`、`sc55_rom2.bin`、`sc55_waverom1.bin`、`sc55_waverom2.bin`、`sc55_waverom3.bin`
   - 引擎**按 SHA-256 内容哈希识别** ROM，文件名不限；**仅支持 v1.21 套件**。
4. 内置示例曲目 `demo-gs.mid`；点 **MIDI** 按钮可批量导入更多 `.mid` / `.kar` 文件。

## 从源码构建

需要的工具:

| 组件 | 版本 |
|---|---|
| JDK | 17 |
| Android SDK Platform | 34 |
| Android Build-Tools | 34.0.0 |
| Android NDK | 24.0.8215888（r24，支持 API 19；见 `ndkVersion`） |
| CMake | 3.22.1 |

```bash
# Linux / macOS
export ANDROID_HOME=/path/to/android-sdk
./gradlew assembleRelease
```

```bat
:: Windows
set ANDROID_HOME=C:\path\to\android-sdk
gradlew.bat assembleRelease
```

产物位于 `app/build/outputs/apk/release/app-release.apk`。
当前 release 构建使用 Android debug 签名，方便直接侧载安装；如需正式发布请自行配置签名 keystore。

## 目录结构

```
app/src/main/java/com/sc55/pocket/
  MainActivity.java      界面外壳、虚拟按键、文件选择、生命周期、传感器
  FileImporter.java      系统文件选择器 Uri → 私有目录（API 19+）
  RomTreeImporter.java   SAF 文件夹树导入（API 21+，单独类避免旧系统加载）
  Sc55SurfaceView.java   按面板比例适配显示并换算触摸坐标
  NativeBridge.java      JNI 声明
  Keys.java              按键编码
  Sc55Service.java       前台服务与通知栏走带控制
app/src/main/cpp/
  bridge.c               帧缓冲渲染、多面板拼接、触摸分派、JNI 入口
  audio_android.c        OpenSL ES 输出、双线程环形缓冲、重采样
  imu_android.c          摇一摇检测（对应上游 IMU）
  midi_cjk_tables.h      日文 Shift-JIS / 中文 GBK 曲名解码表（由 scripts/gen_cjk_tables.py 生成）
  CMakeLists.txt
  upstream/              上游 sipjjeo/sc55-pocket v3.4.6 的 vendor/ port/ src/（GPLv2+）
app/src/main/assets/demo-gs.mid
app/src/main/res/          values/ 为 API 19 基类样式，values-v21/ 为 Material 主题
scripts/gen_cjk_tables.py
```

## 与上游的主要差异

- **平台层替换**：ALSA → `OpenSL ES`；Linux framebuffer → `ANativeWindow`（在窗口原生分辨率上做最近邻放大）；Linux 输入设备 → Android 触摸 / 按键 / 传感器。
- **线程模型调整**：上游单线程“渲染并阻塞写出”改为生产者 / 消费者双线程 + 1 秒应用层环形缓冲；SMF 调度移出 UI 线程，并用全局递归锁保护跨线程访问。
- **编译**：CMake 显式固定 `-O3`（覆盖 AGP 默认追加的 `-O2`）。
- **编码**：NDK 不提供 iconv 的 Shift-JIS / GB18030 转换，改为内置生成查表 `midi_cjk_tables.h`，保留日文 / 中文 MIDI 曲名显示。
- **界面**：新增竖屏多面板拼接（`ui_draw_view` / `ui_key_view`）与面板直触。
- **Android 4.4 兼容**：`minSdk 19`；移除 AndroidX，改用原生 `Activity` + `startActivityForResult`；`values` 使用 Holo 主题（`values-v21` 才切 Material）；功能键行改用 `LinearLayout` 权重；引擎补充 ARMv7 NEON 内建函数包装（`vaddvq_s32` 等），NDK r24 同时构建 `armeabi-v7a` 与 `arm64-v8a`。
- **修复**：输出 RGBA_8888 时红蓝通道顺序（`blit_window`），避免全部颜色 R/B 对调。

## 已知限制

- ROM 需自备，只支持 SC-55 v1.21 套件。
- 提供 arm64-v8a 与 armeabi-v7a，不支持 x86 / x86_64；32 位 ARM 需支持 NEON（极老的 ARMv6 设备无法运行）。
- Android 4.4 老机型 CPU 性能有限，复音数较多（大编制 MIDI）时可能出现卡顿或 xrun。
- 面板上的 1–16 通道数字在 320 像素宽度下只有 5–8 px，两位数字会贴在一起（物理限制）。
- 引擎原始电平较保守，默认前级增益已由上游 +4 dB 提到 +12 dB。

## 许可与致谢

- 上游项目：[sipjjeo/sc55-pocket](https://github.com/sipjjeo/sc55-pocket)（GPLv2+）
- 引擎：[masanaohayashi/Nuked-SC55](https://github.com/masanaohayashi/Nuked-SC55) native engine 分支（GPLv2+）
- HD44780 A00 字模数据来自 R2JUCE 的 `R2Hd44780A00Font.h`
- 本仓库其余 Android 移植代码：**GPLv2+**，完整许可文本见 [LICENSE](LICENSE)

SC-55、Sound Canvas 与 GS 是 Roland Corporation 的商标；本项目与 Roland 无关联。
