package com.sc55.pocket;

import android.content.Context;
import android.util.AttributeSet;
import android.view.MotionEvent;
import android.view.SurfaceHolder;
import android.view.SurfaceView;

/**
 * 保持 320:N 逻辑比例的显示窗口。
 * 竖屏多面板模式下 N = 面板数*170 + 间隔，把主视图、PLAY、EQ 纵向排列后一次画出；
 * 触摸坐标按逻辑坐标（320 x 总高度）交给原生层分派到对应面板。
 */
public class Sc55SurfaceView extends SurfaceView implements SurfaceHolder.Callback {
    private static final int SCR_W = 320;
    private static final int SCR_H = 170;
    /** 面板之间的逻辑间隔像素，必须与 bridge.c 的 COMP_GAP 一致。 */
    public static final int PANEL_GAP = 4;

    private int panelCount = 1;
    private Runnable onTap;

    public Sc55SurfaceView(Context context) {
        super(context);
        init();
    }

    public Sc55SurfaceView(Context context, AttributeSet attrs) {
        super(context, attrs);
        init();
    }

    private void init() {
        getHolder().addCallback(this);
        setOnTouchListener((v, e) -> {
            if (e.getAction() == MotionEvent.ACTION_DOWN) {
                int w = getWidth();
                int h = getHeight();
                if (w > 0 && h > 0) {
                    int lh = logicalHeight();
                    int x = (int) (e.getX() * SCR_W / w);
                    int y = (int) (e.getY() * lh / h);
                    if (x < 0) x = 0;
                    if (x >= SCR_W) x = SCR_W - 1;
                    if (y < 0) y = 0;
                    if (y >= lh) y = lh - 1;
                    NativeBridge.nativeTap(x, y);
                    if (onTap != null) onTap.run();
                    performClick();
                }
            }
            return true;
        });
    }

    public void setTapCallback(Runnable r) {
        onTap = r;
    }

    /** 由 Activity 告知当前纵向拼接的面板数量（1 = 传统单视图）。 */
    public void setLogicalPanels(int[] panels) {
        int n = panels != null ? Math.max(1, panels.length) : 1;
        if (n == panelCount) return;
        panelCount = n;
        requestLayout();
    }

    private int logicalHeight() {
        return panelCount * SCR_H + (panelCount - 1) * PANEL_GAP;
    }

    @Override
    public boolean performClick() {
        return super.performClick();
    }

    @Override
    protected void onMeasure(int widthMeasureSpec, int heightMeasureSpec) {
        int wMode = MeasureSpec.getMode(widthMeasureSpec);
        int hMode = MeasureSpec.getMode(heightMeasureSpec);
        int wSize = MeasureSpec.getSize(widthMeasureSpec);
        int hSize = MeasureSpec.getSize(heightMeasureSpec);

        int availW = (wMode == MeasureSpec.UNSPECIFIED || wSize <= 0) ? SCR_W * 2 : wSize;
        int availH = (hMode == MeasureSpec.UNSPECIFIED || hSize <= 0) ? SCR_H * 2 : hSize;

        // 始终锁定逻辑宽高比：取可用区域内能完整容纳的最大尺寸。
        // 竖屏：优先横向占满（上下按可用高度缩放），多面板进入原来的空白区；
        // 横屏：按高度适配，只显示当前主视图。
        int lh = logicalHeight();
        int w = availW;
        int h = (int) ((long) w * lh / SCR_W);
        if (h > availH) {
            h = availH;
            w = (int) ((long) h * SCR_W / lh);
        }
        setMeasuredDimension(Math.max(1, w), Math.max(1, h));
    }

    @Override
    public void surfaceCreated(SurfaceHolder holder) {
        NativeBridge.nativeSetSurface(holder.getSurface());
    }

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
        NativeBridge.nativeSetSurface(holder.getSurface());
    }

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
        NativeBridge.nativeSetSurface(null);
    }
}
