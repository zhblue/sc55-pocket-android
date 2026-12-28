package com.sc55.pocket;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.os.Build;
import android.os.IBinder;
import android.os.PowerManager;

/** 前台服务：灭屏/切后台后继续播放 SC-55 音源，并提供通知栏走带按钮。 */
public class Sc55Service extends Service {
    public static final String ACTION_START = "com.sc55.pocket.START";
    public static final String ACTION_STOP = "com.sc55.pocket.STOP";
    public static final String ACTION_PLAYPAUSE = "com.sc55.pocket.PLAYPAUSE";
    public static final String ACTION_PREV = "com.sc55.pocket.PREV";
    public static final String ACTION_NEXT = "com.sc55.pocket.NEXT";
    private static final String CHANNEL_ID = "sc55_playback";

    private PowerManager.WakeLock wakeLock;

    public static void start(Context ctx) {
        Intent i = new Intent(ctx, Sc55Service.class);
        i.setAction(ACTION_START);
        if (Build.VERSION.SDK_INT >= 26) ctx.startForegroundService(i);
        else ctx.startService(i);
    }

    public static void stop(Context ctx) {
        Intent i = new Intent(ctx, Sc55Service.class);
        i.setAction(ACTION_STOP);
        ctx.stopService(i);
    }

    @Override
    public void onCreate() {
        super.onCreate();
        PowerManager pm = (PowerManager) getSystemService(Context.POWER_SERVICE);
        if (pm != null) {
            wakeLock = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "SC55Pocket::Playback");
            wakeLock.acquire();
        }
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        String action = intent != null ? intent.getAction() : ACTION_START;
        if (ACTION_STOP.equals(action)) {
            stopForeground(true);
            stopSelf();
            return START_NOT_STICKY;
        } else if (ACTION_PLAYPAUSE.equals(action)) {
            NativeBridge.tapKey(Keys.K_SPACE);
        } else if (ACTION_PREV.equals(action)) {
            NativeBridge.tapKey(Keys.K_PREV);
        } else if (ACTION_NEXT.equals(action)) {
            NativeBridge.tapKey(Keys.K_NEXT);
        }
        startForeground(1, buildNotification());
        return START_STICKY;
    }

    private static int piFlags() {
        int f = PendingIntent.FLAG_UPDATE_CURRENT;
        if (Build.VERSION.SDK_INT >= 23) f |= PendingIntent.FLAG_IMMUTABLE;
        return f;
    }

    private Notification buildNotification() {
        if (Build.VERSION.SDK_INT >= 26) {
            NotificationChannel ch = new NotificationChannel(
                    CHANNEL_ID, "SC-55 播放控制", NotificationManager.IMPORTANCE_LOW);
            NotificationManager nm = getSystemService(NotificationManager.class);
            if (nm != null) nm.createNotificationChannel(ch);
        }
        Intent open = new Intent(this, MainActivity.class);
        open.setFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP | Intent.FLAG_ACTIVITY_CLEAR_TOP);
        PendingIntent piOpen = PendingIntent.getActivity(this, 0, open, piFlags());

        Notification.Builder b;
        if (Build.VERSION.SDK_INT >= 26) b = new Notification.Builder(this, CHANNEL_ID);
        else b = new Notification.Builder(this);
        b.setSmallIcon(android.R.drawable.ic_media_play)
                .setContentTitle("SC-55 Pocket")
                .setContentText("Roland SC-55 GS 音源运行中")
                .setContentIntent(piOpen)
                .setOngoing(true);
        b.addAction(android.R.drawable.ic_media_previous, "上一曲", actionIntent(ACTION_PREV, 1));
        b.addAction(android.R.drawable.ic_media_play, "播放/暂停", actionIntent(ACTION_PLAYPAUSE, 2));
        b.addAction(android.R.drawable.ic_media_next, "下一曲", actionIntent(ACTION_NEXT, 3));
        return b.build();
    }

    private PendingIntent actionIntent(String action, int req) {
        Intent i = new Intent(this, Sc55Service.class);
        i.setAction(action);
        return PendingIntent.getService(this, req, i, piFlags());
    }

    @Override
    public void onDestroy() {
        if (wakeLock != null && wakeLock.isHeld()) wakeLock.release();
        super.onDestroy();
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }
}
