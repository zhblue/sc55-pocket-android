package com.sc55.pocket;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ContentResolver;
import android.content.Context;
import android.content.Intent;
import android.content.res.Configuration;
import android.database.Cursor;
import android.graphics.Color;
import android.hardware.Sensor;
import android.hardware.SensorEvent;
import android.hardware.SensorEventListener;
import android.hardware.SensorManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.provider.DocumentsContract;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

import androidx.activity.ComponentActivity;
import androidx.activity.result.ActivityResultLauncher;
import androidx.activity.result.contract.ActivityResultContracts;
import androidx.annotation.NonNull;
import androidx.core.graphics.Insets;
import androidx.core.view.ViewCompat;
import androidx.core.view.WindowCompat;
import androidx.core.view.WindowInsetsCompat;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Locale;

public class MainActivity extends ComponentActivity implements SensorEventListener {
    private static final String[] VIEW_NAMES = {"PANEL", "LCD", "PLAY", "EQ", "DAC", "DIAG"};
    /** 与 app.h 的 view_t 保持一致 */
    private static final int VIEW_PANEL = 0, VIEW_LCD = 1, VIEW_PLAY = 2, VIEW_EQ = 3;

    private File romDir, midiDir, dataDir, cacheDir;
    private TextView statusText;
    private Sc55SurfaceView screen;
    private boolean portrait;
    private int currentMainView = -1;
    private int[] currentPanels = null;
    private Handler uiHandler = new Handler(Looper.getMainLooper());
    private SensorManager sensorManager;
    private Sensor accelerometer;
    private long lastShake = 0;
    private float lastAccel[] = new float[3];
    private boolean romDialogShown = false;

    private final ActivityResultLauncher<Uri> pickRomTree =
            registerForActivityResult(new ActivityResultContracts.OpenDocumentTree(), uri -> {
                if (uri == null) return;
                int n = copyRomTree(uri);
                toast("已导入 " + n + " 个 ROM 文件");
                reboot();
            });

    private final ActivityResultLauncher<String[]> pickRomFiles =
            registerForActivityResult(new ActivityResultContracts.OpenMultipleDocuments(), uris -> {
                if (uris == null || uris.isEmpty()) return;
                int n = 0;
                for (Uri u : uris) if (copyToDir(u, romDir)) n++;
                toast("已导入 " + n + " 个 ROM 文件");
                reboot();
            });

    private final ActivityResultLauncher<String[]> pickMidiFiles =
            registerForActivityResult(new ActivityResultContracts.OpenMultipleDocuments(), uris -> {
                if (uris == null || uris.isEmpty()) return;
                int n = 0;
                for (Uri u : uris) if (copyToDir(u, midiDir)) n++;
                toast("已导入 " + n + " 个 MIDI 文件");
                reboot();
            });

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        Window window = getWindow();
        WindowCompat.setDecorFitsSystemWindows(window, false);
        window.setStatusBarColor(Color.TRANSPARENT);
        window.setNavigationBarColor(Color.TRANSPARENT);
        if (Build.VERSION.SDK_INT >= 29) {
            window.setStatusBarContrastEnforced(false);
            window.setNavigationBarContrastEnforced(false);
        }
        WindowCompat.getInsetsController(window, window.getDecorView()).setAppearanceLightStatusBars(false);
        WindowCompat.getInsetsController(window, window.getDecorView()).setAppearanceLightNavigationBars(false);
        setContentView(R.layout.activity_main);

        final View rootView = findViewById(R.id.root);
        final float density = getResources().getDisplayMetrics().density;
        final int basePad = Math.round(4 * density);
        ViewCompat.setOnApplyWindowInsetsListener(rootView, (v, insets) -> {
            Insets bars = insets.getInsets(WindowInsetsCompat.Type.systemBars()
                    | WindowInsetsCompat.Type.displayCutout());
            v.setPadding(basePad + bars.left, basePad + bars.top,
                    basePad + bars.right, basePad + bars.bottom);
            return insets;
        });
        portrait = getResources().getConfiguration().orientation == Configuration.ORIENTATION_PORTRAIT;
        screen = findViewById(R.id.screen);
        screen.setTapCallback(this::scheduleLayoutRefresh);
        applyPanels(VIEW_PANEL);

        dataDir = new File(getFilesDir(), "sc55");
        cacheDir = new File(getCacheDir(), "sc55");
        File ext = getExternalFilesDir(null);
        File base = ext != null ? ext : getFilesDir();
        romDir = new File(base, "roms");
        midiDir = new File(base, "midi");
        for (File d : new File[]{dataDir, cacheDir, romDir, midiDir}) {
            if (!d.exists() && !d.mkdirs()) {
                toast("无法创建目录: " + d.getAbsolutePath());
            }
        }
        copyDemoMidiIfNeeded();

        statusText = findViewById(R.id.statusText);
        buildViewBar();
        bindKeys();
        bindFileButtons();

        NativeBridge.nativeInit(dataDir.getAbsolutePath(), cacheDir.getAbsolutePath(),
                romDir.getAbsolutePath(), midiDir.getAbsolutePath());
        Sc55Service.start(this);

        sensorManager = (SensorManager) getSystemService(Context.SENSOR_SERVICE);
        if (sensorManager != null) {
            accelerometer = sensorManager.getDefaultSensor(Sensor.TYPE_ACCELEROMETER);
            if (accelerometer != null)
                sensorManager.registerListener(this, accelerometer, SensorManager.SENSOR_DELAY_NORMAL);
        }

        uiHandler.postDelayed(this::updateStatus, 400);
        if (!isRomReady() && !romDialogShown) {
            romDialogShown = true;
            uiHandler.postDelayed(this::showRomDialog, 600);
        }
    }

    private void copyDemoMidiIfNeeded() {
        File[] files = midiDir.listFiles((d, n) -> n.toLowerCase(Locale.ROOT).endsWith(".mid"));
        if (files != null && files.length > 0) return;
        try (InputStream in = getAssets().open("demo-gs.mid");
             OutputStream out = new FileOutputStream(new File(midiDir, "demo-gs.mid"))) {
            byte[] buf = new byte[8192];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
        } catch (IOException e) {
            android.util.Log.w("SC55Pocket", "demo midi copy failed", e);
        }
    }

    private boolean isRomReady() {
        String[] st = NativeBridge.nativeStats();
        return st != null && st.length > 0 && "1".equals(st[0]);
    }

    private void buildViewBar() {
        LinearLayout bar = findViewById(R.id.viewBar);
        float d = getResources().getDisplayMetrics().density;
        int chipH = Math.round(34 * d);
        int padH = Math.round(10 * d);
        int margin = Math.round(4 * d);
        for (int i = 0; i < VIEW_NAMES.length; i++) {
            final int view = i;
            Button b = new Button(this);
            b.setText(VIEW_NAMES[i]);
            b.setTextSize(12f);
            b.setTextColor(0xFFF0D9AE);
            b.setBackgroundColor(0xFF2B2925);
            b.setMinWidth(0);
            b.setMinimumWidth(0);
            b.setMinHeight(0);
            b.setMinimumHeight(0);
            b.setIncludeFontPadding(false);
            b.setGravity(Gravity.CENTER);
            b.setPadding(padH, 0, padH, 0);
            b.setAllCaps(false);
            // 注意：LayoutParams 的尺寸是像素，必须按 density 换算成 dp
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, chipH);
            lp.rightMargin = margin;
            b.setLayoutParams(lp);
            b.setOnClickListener(v -> selectView(view));
            bar.addView(b);
        }
    }

    /** 顶部视图按钮通过按 TAB 次数切换；点击 chip 时直接计算目标视图。 */
    private void selectView(int target) {
        String[] stats = NativeBridge.nativeStats();
        if (stats == null || stats.length < 3) return;
        int cur;
        try { cur = Integer.parseInt(stats[2]); } catch (Exception e) { return; }
        int steps = ((target - cur) % 6 + 6) % 6;
        for (int i = 0; i < steps; i++) NativeBridge.tapKey(Keys.K_TAB);
        scheduleLayoutRefresh();
    }

    /** 竖屏把主视图与 PLAY / EQ 纵向拼接，占满原先的空白区域；横屏保持单视图。 */
    private void applyPanels(int mainView) {
        int[] next;
        if (portrait) {
            int[] tmp = new int[3];
            int n = 0;
            tmp[n++] = mainView;
            if (mainView != VIEW_PLAY) tmp[n++] = VIEW_PLAY;
            if (mainView != VIEW_EQ) tmp[n++] = VIEW_EQ;
            next = Arrays.copyOf(tmp, n);
        } else {
            next = new int[]{mainView};
        }
        if (Arrays.equals(next, currentPanels)) return;
        currentPanels = next;
        NativeBridge.nativeSetLayout(next);
        if (screen != null) screen.setLogicalPanels(next);
    }

    /** 按键/触摸可能改变原生当前视图，稍等渲染线程处理后同步面板布局。 */
    private void scheduleLayoutRefresh() {
        uiHandler.postDelayed(this::refreshLayoutFromStats, 70);
        uiHandler.postDelayed(this::refreshLayoutFromStats, 240);
    }

    private void refreshLayoutFromStats() {
        String[] st = NativeBridge.nativeStats();
        if (st == null || st.length < 3) return;
        int view;
        try { view = Integer.parseInt(st[2]); } catch (Exception e) { return; }
        if (view != currentMainView) {
            currentMainView = view;
            applyPanels(view);
        }
        setChipSelected(view);
    }

    private void setChipSelected(int view) {
        LinearLayout bar = findViewById(R.id.viewBar);
        for (int i = 0; i < bar.getChildCount(); i++) {
            Button b = (Button) bar.getChildAt(i);
            b.setBackgroundColor(i == view ? 0xFF9A5A18 : 0xFF2B2925);
            b.setTextColor(i == view ? 0xFFFFFFFF : 0xFFF0D9AE);
        }
    }

    private void bindKeys() {
        bindHold(R.id.keyUp, Keys.K_UP);
        bindHold(R.id.keyDown, Keys.K_DOWN);
        bindHold(R.id.keyLeft, Keys.K_LEFT);
        bindHold(R.id.keyRight, Keys.K_RIGHT);
        bindHold(R.id.keyOk, Keys.K_ENTER);
        bindTap(R.id.keyPlay, Keys.K_SPACE);
        bindTap(R.id.keyPrev, Keys.K_PREV);
        bindTap(R.id.keyNext, Keys.K_NEXT);
        bindTap(R.id.keyBack, Keys.K_ESC);
        bindTap(R.id.keyGs, Keys.K_SPACE);   /* PANEL 空格 = GS Reset；PLAY 空格 = 播放/暂停 */
        bindTap(R.id.keyGm, Keys.K_G);
        bindTap(R.id.keyFav, Keys.K_INS);
        bindTap(R.id.keyShuf, Keys.K_P);
        bindTap(R.id.keyVolDown, Keys.K_VOLDOWN);
        bindTap(R.id.keyVolUp, Keys.K_VOLUP);
        bindTap(R.id.keyLang, Keys.K_I);
        bindTap(R.id.keyColor, Keys.K_C);
    }

    private void bindTap(int id, int key) {
        findViewById(id).setOnClickListener(v -> {
            NativeBridge.tapKey(key);
            scheduleLayoutRefresh();
        });
    }

    private void bindHold(int id, int key) {
        View v = findViewById(id);
        v.setOnTouchListener((view, e) -> {
            if (e.getAction() == MotionEvent.ACTION_DOWN) NativeBridge.nativeKey(key, 1);
            else if (e.getAction() == MotionEvent.ACTION_UP || e.getAction() == MotionEvent.ACTION_CANCEL)
                NativeBridge.nativeKey(key, 0);
            return false;
        });
    }

    private void bindFileButtons() {
        findViewById(R.id.btnRom).setOnClickListener(v -> showRomDialog());
        findViewById(R.id.btnMidi).setOnClickListener(v -> pickMidiFiles.launch(new String[]{"*/*"}));
        findViewById(R.id.btnHelp).setOnClickListener(v -> showHelpDialog());
    }

    private void showRomDialog() {
        String status = isRomReady() ? "已检测到完整 SC-55 v1.21 ROM 集，音源已就绪。" : "尚未检测到完整 ROM 集。";
        new AlertDialog.Builder(this)
                .setTitle(R.string.rom_missing_title)
                .setMessage(status + "\n\n" + getString(R.string.rom_missing_msg))
                .setPositiveButton("选择 ROM 文件夹", (d, w) -> pickRomTree.launch(null))
                .setNeutralButton("选择 ROM 文件", (d, w) ->
                        pickRomFiles.launch(new String[]{"application/octet-stream", "*/*"}))
                .setNegativeButton("取消", null)
                .show();
    }

    private void showHelpDialog() {
        String msg = "SC-55 Pocket for Android — 基于 sipjjeo/sc55-pocket 移植\n\n" +
                "• 真实 Nuked-SC55 原生 GS/GM 音源引擎，32000 Hz 直出\n" +
                "• 1:1 复刻 741×268 点阵 LCD 与真机面板\n" +
                "• SMF/MIDI 播放器、10 段 EQ、DAC 链、16 通道静音\n" +
                "• 直接点击屏幕或下方虚拟按键操作，也支持蓝牙/OTG 键盘\n" +
                "• 支持摇一摇切换液晶配色\n\n" +
                "MIDI 目录：" + midiDir.getAbsolutePath() + "\n" +
                "ROM 目录：" + romDir.getAbsolutePath();
        new AlertDialog.Builder(this)
                .setTitle("关于 SC-55 Pocket")
                .setMessage(msg)
                .setPositiveButton("确定", null)
                .show();
    }

    private int copyRomTree(@NonNull Uri treeUri) {
        ContentResolver cr = getContentResolver();
        int count = 0;
        Uri docUri = DocumentsContract.buildDocumentUriUsingTree(treeUri,
                DocumentsContract.getTreeDocumentId(treeUri));
        count += walkTree(cr, docUri, 0);
        return count;
    }

    private int walkTree(ContentResolver cr, Uri dirUri, int depth) {
        if (depth > 4) return 0;
        int count = 0;
        Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(dirUri,
                DocumentsContract.getDocumentId(dirUri));
        try (Cursor c = cr.query(children, new String[]{
                DocumentsContract.Document.COLUMN_DOCUMENT_ID,
                DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                DocumentsContract.Document.COLUMN_MIME_TYPE,
                DocumentsContract.Document.COLUMN_SIZE}, null, null, null)) {
            if (c == null) return 0;
            while (c.moveToNext()) {
                String id = c.getString(0);
                String name = c.getString(1);
                String mime = c.getString(2);
                long size = c.getLong(3);
                if (name == null) continue;
                Uri child = DocumentsContract.buildDocumentUriUsingTree(dirUri, id);
                if (DocumentsContract.Document.MIME_TYPE_DIR.equals(mime)) {
                    count += walkTree(cr, child, depth + 1);
                } else if (size > 0 && size <= 4L * 1024 * 1024) {
                    // 引擎按 SHA-256 内容哈希识别 5 个 ROM，不依赖文件名
                    if (copyToDir(child, romDir)) count++;
                }
            }
        } catch (Exception e) {
            android.util.Log.w("SC55Pocket", "tree scan failed", e);
        }
        return count;
    }

    private boolean copyToDir(Uri uri, File dir) {
        ContentResolver cr = getContentResolver();
        String name = null;
        try (Cursor c = cr.query(uri, new String[]{DocumentsContract.Document.COLUMN_DISPLAY_NAME},
                null, null, null)) {
            if (c != null && c.moveToFirst()) name = c.getString(0);
        } catch (Exception ignored) {}
        if (name == null) {
            String last = uri.getLastPathSegment();
            name = last != null ? last.substring(last.lastIndexOf('/') + 1) : "import.bin";
        }
        String lower = name.toLowerCase(Locale.ROOT);
        if (dir == midiDir && !lower.endsWith(".mid") && !lower.endsWith(".kar")) return false;
        File out = new File(dir, name);
        try (InputStream in = cr.openInputStream(uri);
             OutputStream os = new FileOutputStream(out)) {
            if (in == null) return false;
            byte[] buf = new byte[16384];
            int n;
            while ((n = in.read(buf)) > 0) os.write(buf, 0, n);
            return true;
        } catch (IOException e) {
            android.util.Log.w("SC55Pocket", "copy failed " + name, e);
            return false;
        }
    }

    private void reboot() {
        NativeBridge.nativeReboot(romDir.getAbsolutePath(), midiDir.getAbsolutePath());
        updateStatus();
        if (!isRomReady()) showRomDialog();
    }

    private void updateStatus() {
        String[] st = NativeBridge.nativeStats();
        if (st != null && st.length >= 14) {
            int view = -1;
            try { view = Integer.parseInt(st[2]); } catch (Exception ignored) {}
            if (view >= 0 && view != currentMainView) {
                currentMainView = view;
                applyPanels(view);
            }
            String rom = "1".equals(st[0]) ? "ROM OK" : "NO-ROM";
            String title = st[6].isEmpty() ? "无曲目" : st[6];
            String state = "1".equals(st[11]) ? ("1".equals(st[12]) ? "⏸" : "▶") : "■";
            statusText.setText(String.format(Locale.ROOT, "%s · %s · %s %sHz/%sb · %s · %s fps",
                    rom, state, title, st[3], st[4], st[8] + " xrun", st[5]));
            if (view >= 0) setChipSelected(view);
        }
        uiHandler.postDelayed(this::updateStatus, 500);
    }

    private void toast(String msg) {
        Toast.makeText(this, msg, Toast.LENGTH_SHORT).show();
    }

    @Override
    public boolean onKeyDown(int keyCode, KeyEvent event) {
        if (keyCode == KeyEvent.KEYCODE_BACK) {
            if (event.getRepeatCount() > 0) return true;
            String[] st = NativeBridge.nativeStats();
            boolean atPanel = st != null && st.length > 2 && "0".equals(st[2]);
            if (atPanel) finish();
            else NativeBridge.tapKey(Keys.K_ESC);
            return true;
        }
        int k = mapHardwareKey(keyCode);
        if (k != Keys.K_NONE) {
            NativeBridge.nativeKey(k, 1);
            scheduleLayoutRefresh();
            return true;
        }
        return super.onKeyDown(keyCode, event);
    }

    @Override
    public boolean onKeyUp(int keyCode, KeyEvent event) {
        if (keyCode == KeyEvent.KEYCODE_BACK) return true;
        int k = mapHardwareKey(keyCode);
        if (k != Keys.K_NONE) {
            NativeBridge.nativeKey(k, 0);
            return true;
        }
        return super.onKeyUp(keyCode, event);
    }

    private int mapHardwareKey(int code) {
        switch (code) {
            case KeyEvent.KEYCODE_DPAD_UP: return Keys.K_UP;
            case KeyEvent.KEYCODE_DPAD_DOWN: return Keys.K_DOWN;
            case KeyEvent.KEYCODE_DPAD_LEFT: return Keys.K_LEFT;
            case KeyEvent.KEYCODE_DPAD_RIGHT: return Keys.K_RIGHT;
            case KeyEvent.KEYCODE_DPAD_CENTER:
            case KeyEvent.KEYCODE_ENTER: return Keys.K_ENTER;
            case KeyEvent.KEYCODE_BACK: return Keys.K_ESC;
            case KeyEvent.KEYCODE_TAB: return Keys.K_TAB;
            case KeyEvent.KEYCODE_SPACE: return Keys.K_SPACE;
            case KeyEvent.KEYCODE_PLUS:
            case KeyEvent.KEYCODE_EQUALS:
            case KeyEvent.KEYCODE_VOLUME_UP: return Keys.K_VOLUP;
            case KeyEvent.KEYCODE_MINUS:
            case KeyEvent.KEYCODE_VOLUME_DOWN: return Keys.K_VOLDOWN;
            case KeyEvent.KEYCODE_MUTE: return Keys.K_MUTE;
            case KeyEvent.KEYCODE_MEDIA_PLAY_PAUSE: return Keys.K_PLAYPAUSE;
            case KeyEvent.KEYCODE_MEDIA_NEXT: return Keys.K_NEXT;
            case KeyEvent.KEYCODE_MEDIA_PREVIOUS: return Keys.K_PREV;
            case KeyEvent.KEYCODE_HOME: return Keys.K_HOME;
            case KeyEvent.KEYCODE_MOVE_HOME: return Keys.K_HOME;
            case KeyEvent.KEYCODE_MOVE_END: return Keys.K_END;
            case KeyEvent.KEYCODE_PAGE_UP: return Keys.K_PGUP;
            case KeyEvent.KEYCODE_PAGE_DOWN: return Keys.K_PGDN;
            case KeyEvent.KEYCODE_A: return Keys.K_MUTE;
            case KeyEvent.KEYCODE_B: return Keys.K_INS;
            case KeyEvent.KEYCODE_C: return Keys.K_C;
            case KeyEvent.KEYCODE_F: return Keys.K_F;
            case KeyEvent.KEYCODE_G: return Keys.K_G;
            case KeyEvent.KEYCODE_I: return Keys.K_I;
            case KeyEvent.KEYCODE_L: return Keys.K_L;
            case KeyEvent.KEYCODE_M: return Keys.K_M;
            case KeyEvent.KEYCODE_P: return Keys.K_P;
            case KeyEvent.KEYCODE_Q: return Keys.K_Q;
            case KeyEvent.KEYCODE_R: return Keys.K_R;
            case KeyEvent.KEYCODE_S: return Keys.K_S;
            case KeyEvent.KEYCODE_V: return Keys.K_V;
            case KeyEvent.KEYCODE_X: return Keys.K_X;
            case KeyEvent.KEYCODE_1: return Keys.K_1;
            case KeyEvent.KEYCODE_2: return Keys.K_2;
            case KeyEvent.KEYCODE_3: return Keys.K_3;
            case KeyEvent.KEYCODE_4: return Keys.K_4;
            case KeyEvent.KEYCODE_5: return Keys.K_5;
            case KeyEvent.KEYCODE_6: return Keys.K_6;
            case KeyEvent.KEYCODE_7: return Keys.K_7;
            case KeyEvent.KEYCODE_8: return Keys.K_8;
            case KeyEvent.KEYCODE_9: return Keys.K_9;
            default: return Keys.K_NONE;
        }
    }

    @Override
    public void onSensorChanged(SensorEvent event) {
        if (event.sensor.getType() != Sensor.TYPE_ACCELEROMETER) return;
        float x = event.values[0], y = event.values[1], z = event.values[2];
        float delta = Math.abs(x - lastAccel[0]) + Math.abs(y - lastAccel[1]) + Math.abs(z - lastAccel[2]);
        lastAccel[0] = x; lastAccel[1] = y; lastAccel[2] = z;
        long t = System.currentTimeMillis();
        if (delta > 26 && t - lastShake > 900) {
            lastShake = t;
            NativeBridge.nativeShake();
        }
    }

    @Override
    public void onAccuracyChanged(Sensor sensor, int accuracy) {}

    @Override
    protected void onPause() {
        super.onPause();
        if (sensorManager != null) sensorManager.unregisterListener(this);
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (sensorManager != null && accelerometer != null)
            sensorManager.registerListener(this, accelerometer, SensorManager.SENSOR_DELAY_NORMAL);
    }

    @Override
    protected void onDestroy() {
        uiHandler.removeCallbacksAndMessages(null);
        if (sensorManager != null) sensorManager.unregisterListener(this);
        if (isFinishing()) {
            Sc55Service.stop(this);
            NativeBridge.nativeShutdown();
        }
        super.onDestroy();
    }
}
