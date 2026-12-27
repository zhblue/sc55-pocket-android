package com.sc55.pocket;

public final class NativeBridge {
    static {
        System.loadLibrary("sc55-pocket");
    }

    private NativeBridge() {}

    public static native void nativeInit(String dataDir, String cacheDir, String romDir, String midiDir);
    public static native void nativeReboot(String romDir, String midiDir);
    public static native void nativeSetSurface(Object surface);
    /** 纵向拼接布局：数组为依次显示的面板视图 id；第 0 个始终是当前主视图。 */
    public static native void nativeSetLayout(int[] views);
    public static native void nativeKey(int key, int down);
    public static native void nativeTap(int x, int y);
    public static native void nativeShake();
    public static native void nativePause(int paused);
    public static native void nativeShutdown();
    /** [rom_ok, nlist, view, rate, bits, fps, title, audio_ok, xrun, lang, theme, playing, paused, err] */
    public static native String[] nativeStats();

    public static void tapKey(int key) {
        nativeKey(key, 1);
        nativeKey(key, 0);
    }
}
