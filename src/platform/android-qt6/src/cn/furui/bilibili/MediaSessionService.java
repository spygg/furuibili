// 福瑞哔哩 - 后台播放前台服务 + 系统 MediaSession
//
// 为什么用 MediaSession 而不是悬浮窗（TYPE_APPLICATION_OVERLAY）：
//   一加 ColorOS、小米、鸿蒙等 ROM 会把「MediaStyle 前台通知」自动渲染成顶部挖孔区的
//   灵动岛胶囊（封面 + 标题 + 波形动画），并同步到锁屏/状态栏/车机/蓝牙耳机。
//   这是系统原生机制：无需 SYSTEM_ALERT_WINDOW 权限（Android 6+ 要手动授权且新版
//   禁止 shell 授予），也无需自己画悬浮 View。福瑞音乐已实测 verified，照它移植。
//
// 职责：
//   1) 前台服务让进程在后台/锁屏不被回收（视频音频继续播）；
//   2) 通过 MediaSession 把「在播什么、能做什么」交给系统，拿到灵动岛/媒体卡片；
//   3) 音频焦点：别的 App 出声时暂停（或压低音量），焦点回来续播；
//   4) 拔耳机/断蓝牙（AUDIO_BECOMING_NOISY）立即暂停，避免外放突然响。
//
// 状态由 C++（MediaSession C++ 桥）单向推；通知/耳机/车机的指令经 native 回传 C++。
// 只用平台自带 android.media.session（API 21+），不引入 androidx.media。
package cn.furui.bilibili;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.BroadcastReceiver;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.media.AudioAttributes;
import android.media.AudioFocusRequest;
import android.media.AudioManager;
import android.media.browse.MediaBrowser;
import android.media.MediaMetadata;
import android.media.session.MediaSession;
import android.media.session.PlaybackState;
import android.os.Build;
import android.os.Bundle;
import android.os.IBinder;
import android.os.SystemClock;
import android.service.media.MediaBrowserService;
import android.util.Log;
import android.view.KeyEvent;

import java.util.ArrayList;
import java.util.List;

public class MediaSessionService extends MediaBrowserService {
    private static final String TAG = "FuruiMedia";
    private static final String CHANNEL_ID = "furui_playback";
    private static final int NOTIFICATION_ID = 1196445257; // "FURU"

    // 与 C++ 侧 MediaSession::Command 一致
    private static final int CMD_PLAY = 1;
    private static final int CMD_PAUSE = 2;
    private static final int CMD_NEXT = 3;
    private static final int CMD_PREV = 4;
    private static final int CMD_SEEK = 5;
    private static final int CMD_STOP = 6;
    private static final int CMD_DUCK = 7;
    private static final int CMD_UNDUCK = 8;

    private static final String ACTION_PLAY = "cn.furui.bilibili.action.PLAY";
    private static final String ACTION_PAUSE = "cn.furui.bilibili.action.PAUSE";
    private static final String ACTION_NEXT = "cn.furui.bilibili.action.NEXT";
    private static final String ACTION_PREV = "cn.furui.bilibili.action.PREV";
    private static final String ACTION_STOP = "cn.furui.bilibili.action.STOP";

    private static native void onNativeCommand(int action, long position);

    private static MediaSessionService sInstance;
    private static volatile long sLastSkipAt = 0;

    // C++ 可能先 start() 再 update*()，而服务 onCreate 是异步的，
    // 状态存静态副本，onCreate 时用它构建首个通知。
    private static volatile String sTitle = "";
    private static volatile String sArtist = "";
    private static volatile String sAlbum = "";
    private static volatile String sCover = "";
    private static volatile long sDuration = 0;
    private static volatile boolean sPlaying = false;
    private static volatile long sPosition = 0;

    private MediaSession mSession;
    private NotificationManager mNotificationManager;
    private BroadcastReceiver mNoisyReceiver;

    public static void start(Context ctx) {
        if (ctx == null)
            return;
        try {
            Intent intent = new Intent(ctx, MediaSessionService.class);
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O)
                ctx.startForegroundService(intent);
            else
                ctx.startService(intent);
        } catch (Throwable t) {
            Log.w(TAG, "start failed", t);
        }
    }

    public static void updateMetadata(String title, String artist, String album,
                                      String cover, long duration) {
        sTitle = title == null ? "" : title;
        sArtist = artist == null ? "" : artist;
        sAlbum = album == null ? "" : album;
        sCover = cover == null ? "" : cover;
        sDuration = duration;
        MediaSessionService service = sInstance;
        if (service != null) {
            service.pushSessionState();
            service.refreshNotification();
        }
    }

    public static void updatePlayback(boolean playing, long position) {
        sPlaying = playing;
        sPosition = Math.max(0, position);
        MediaSessionService service = sInstance;
        if (service != null) {
            service.pushSessionState();
            service.refreshNotification();
        }
    }

    public static void stop(Context ctx) {
        if (ctx != null) {
            try {
                ctx.stopService(new Intent(ctx, MediaSessionService.class));
            } catch (Throwable t) {
                Log.w(TAG, "stop failed", t);
            }
        }
        MediaSessionService service = sInstance;
        if (service != null)
            service.shutdown();
    }

    // ---------- 音频焦点 ----------
    private static AudioManager sAudioManager;
    private static AudioFocusRequest sFocusRequest;
    private static boolean sFocused = false;
    private static boolean sResumeOnGain = false;

    private static final AudioManager.OnAudioFocusChangeListener FOCUS_LISTENER =
            new AudioManager.OnAudioFocusChangeListener() {
        @Override
        public void onAudioFocusChange(int change) {
            switch (change) {
                case AudioManager.AUDIOFOCUS_LOSS:
                    sResumeOnGain = false;
                    sendCommand(CMD_PAUSE, 0);
                    abandonFocusInternal();
                    break;
                case AudioManager.AUDIOFOCUS_LOSS_TRANSIENT:
                    sResumeOnGain = sPlaying;
                    sendCommand(CMD_PAUSE, 0);
                    break;
                case AudioManager.AUDIOFOCUS_LOSS_TRANSIENT_CAN_DUCK:
                    sendCommand(CMD_DUCK, 0);
                    break;
                case AudioManager.AUDIOFOCUS_GAIN:
                    sendCommand(CMD_UNDUCK, 0);
                    if (sResumeOnGain) {
                        sResumeOnGain = false;
                        sendCommand(CMD_PLAY, 0);
                    }
                    break;
                default:
                    break;
            }
        }
    };

    public static void acquireFocus(Context ctx) {
        if (ctx == null || sFocused)
            return;
        AudioManager am = (AudioManager) ctx.getApplicationContext()
                .getSystemService(Context.AUDIO_SERVICE);
        if (am == null)
            return;
        sAudioManager = am;
        sResumeOnGain = false;
        int result;
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            AudioFocusRequest request = new AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN)
                    .setAudioAttributes(new AudioAttributes.Builder()
                            .setUsage(AudioAttributes.USAGE_MEDIA)
                            .setContentType(AudioAttributes.CONTENT_TYPE_MOVIE)
                            .build())
                    .setOnAudioFocusChangeListener(FOCUS_LISTENER)
                    .build();
            sFocusRequest = request;
            result = am.requestAudioFocus(request);
        } else {
            result = am.requestAudioFocus(FOCUS_LISTENER, AudioManager.STREAM_MUSIC,
                    AudioManager.AUDIOFOCUS_GAIN);
        }
        sFocused = result == AudioManager.AUDIOFOCUS_REQUEST_GRANTED;
        if (!sFocused)
            sendCommand(CMD_PAUSE, 0);
    }

    private static void abandonFocusInternal() {
        try {
            if (sAudioManager == null)
                return;
            if (sFocusRequest != null && Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                sAudioManager.abandonAudioFocusRequest(sFocusRequest);
                sFocusRequest = null;
            } else {
                sAudioManager.abandonAudioFocus(FOCUS_LISTENER);
            }
        } catch (Throwable t) {
            Log.w(TAG, "abandon focus failed", t);
        }
        sFocused = false;
    }

    public static void releaseFocus() {
        abandonFocusInternal();
    }

    public static boolean hasAudioFocus() { return sFocused; }
    public static boolean isPlaying() { return sPlaying; }
    public static long currentPosition() { return sPosition; }

    @Override
    public void onCreate() {
        super.onCreate();
        sInstance = this;
        mNotificationManager = (NotificationManager) getSystemService(Context.NOTIFICATION_SERVICE);
        createChannel();

        mSession = new MediaSession(this, "FuruiBilibili");
        mSession.setFlags(MediaSession.FLAG_HANDLES_MEDIA_BUTTONS
                | MediaSession.FLAG_HANDLES_TRANSPORT_CONTROLS);
        setSessionToken(mSession.getSessionToken());
        mSession.setCallback(new MediaSession.Callback() {
            @Override public void onPlay() { sendCommand(CMD_PLAY, 0); }
            @Override public void onPause() { sendCommand(CMD_PAUSE, 0); }
            @Override public void onSkipToNext() { sendCommand(CMD_NEXT, 0); }
            @Override public void onSkipToPrevious() { sendCommand(CMD_PREV, 0); }
            @Override public void onSeekTo(long pos) { sendCommand(CMD_SEEK, pos); }
            @Override public void onStop() { sendCommand(CMD_STOP, 0); shutdown(); }
        });
        mSession.setSessionActivity(launchAppIntent());
        Intent mbrIntent = new Intent(Intent.ACTION_MEDIA_BUTTON);
        mbrIntent.setPackage(getPackageName());
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            mSession.setMediaButtonBroadcastReceiver(
                    new ComponentName(this, MediaButtonReceiver.class));
        } else {
            int flags = PendingIntent.FLAG_UPDATE_CURRENT;
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M)
                flags |= PendingIntent.FLAG_IMMUTABLE;
            mSession.setMediaButtonReceiver(PendingIntent.getBroadcast(this, 0, mbrIntent, flags));
        }
        mSession.setActive(true);

        mNoisyReceiver = new BroadcastReceiver() {
            @Override
            public void onReceive(Context context, Intent intent) {
                Log.w(TAG, "audio becoming noisy -> pause");
                sendCommand(CMD_PAUSE, 0);
            }
        };
        registerReceiver(mNoisyReceiver,
                new IntentFilter(AudioManager.ACTION_AUDIO_BECOMING_NOISY));

        pushSessionState();
        startForeground(NOTIFICATION_ID, buildNotification());
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        String action = intent == null ? null : intent.getAction();
        if (ACTION_PLAY.equals(action))
            sendCommand(CMD_PLAY, 0);
        else if (ACTION_PAUSE.equals(action))
            sendCommand(CMD_PAUSE, 0);
        else if (ACTION_NEXT.equals(action))
            sendCommand(CMD_NEXT, 0);
        else if (ACTION_PREV.equals(action))
            sendCommand(CMD_PREV, 0);
        else if (ACTION_STOP.equals(action)) {
            sendCommand(CMD_STOP, 0);
            shutdown();
            return START_NOT_STICKY;
        }
        refreshNotification();
        return START_NOT_STICKY;
    }

    @Override
    public BrowserRoot onGetRoot(String clientPackageName, int clientUid, Bundle rootHints) {
        return new BrowserRoot("furui_root", null);
    }

    @Override
    public void onLoadChildren(String parentId, Result<List<MediaBrowser.MediaItem>> result) {
        result.sendResult(new ArrayList<MediaBrowser.MediaItem>());
    }

    @Override
    public void onDestroy() {
        shutdown();
        super.onDestroy();
    }

    public static boolean handleMediaKey(int keyCode) {
        if (keyCode == KeyEvent.KEYCODE_MEDIA_NEXT
                || keyCode == KeyEvent.KEYCODE_MEDIA_SKIP_FORWARD) {
            sendCommand(CMD_NEXT, 0);
            return true;
        }
        if (keyCode == KeyEvent.KEYCODE_MEDIA_PREVIOUS
                || keyCode == KeyEvent.KEYCODE_MEDIA_SKIP_BACKWARD) {
            sendCommand(CMD_PREV, 0);
            return true;
        }
        if (keyCode == KeyEvent.KEYCODE_MEDIA_PLAY) {
            sendCommand(CMD_PLAY, 0);
            return true;
        }
        if (keyCode == KeyEvent.KEYCODE_MEDIA_PAUSE) {
            sendCommand(CMD_PAUSE, 0);
            return true;
        }
        if (keyCode == KeyEvent.KEYCODE_MEDIA_PLAY_PAUSE) {
            sendCommand(sPlaying ? CMD_PAUSE : CMD_PLAY, 0);
            return true;
        }
        return false;
    }

    private static void sendCommand(int action, long position) {
        if (action == CMD_NEXT || action == CMD_PREV) {
            final long now = SystemClock.elapsedRealtime();
            if (now - sLastSkipAt < 500)
                return;
            sLastSkipAt = now;
        }
        if (action == CMD_PLAY)
            sPlaying = true;
        else if (action == CMD_PAUSE)
            sPlaying = false;
        try {
            onNativeCommand(action, position);
        } catch (Throwable t) {
            Log.w(TAG, "native command failed: " + action, t);
        }
    }

    private void pushSessionState() {
        if (mSession == null)
            return;
        MediaMetadata.Builder metadata = new MediaMetadata.Builder()
                .putString(MediaMetadata.METADATA_KEY_TITLE, sTitle)
                .putString(MediaMetadata.METADATA_KEY_ARTIST, sArtist)
                .putString(MediaMetadata.METADATA_KEY_ALBUM, sAlbum)
                .putLong(MediaMetadata.METADATA_KEY_DURATION, sDuration);
        Bitmap art = decodeCover(sCover);
        if (art != null)
            metadata.putBitmap(MediaMetadata.METADATA_KEY_ALBUM_ART, art);
        mSession.setMetadata(metadata.build());

        long actions = PlaybackState.ACTION_PLAY | PlaybackState.ACTION_PAUSE
                | PlaybackState.ACTION_PLAY_PAUSE | PlaybackState.ACTION_STOP
                | PlaybackState.ACTION_SKIP_TO_NEXT | PlaybackState.ACTION_SKIP_TO_PREVIOUS
                | PlaybackState.ACTION_SEEK_TO;
        PlaybackState.Builder state = new PlaybackState.Builder()
                .setActions(actions)
                .setState(sPlaying ? PlaybackState.STATE_PLAYING : PlaybackState.STATE_PAUSED,
                        sPosition, sPlaying ? 1.0f : 0.0f);
        mSession.setPlaybackState(state.build());
    }

    private void refreshNotification() {
        if (mNotificationManager == null)
            return;
        try {
            mNotificationManager.notify(NOTIFICATION_ID, buildNotification());
        } catch (Throwable t) {
            Log.w(TAG, "notify failed", t);
        }
    }

    private Notification buildNotification() {
        Notification.Builder builder = Build.VERSION.SDK_INT >= Build.VERSION_CODES.O
                ? new Notification.Builder(this, CHANNEL_ID)
                : new Notification.Builder(this);
        builder.setSmallIcon(android.R.drawable.ic_media_play)
                .setContentTitle(sTitle.isEmpty() ? "福瑞哔哩" : sTitle)
                .setContentText(sArtist.isEmpty() ? (sAlbum.isEmpty() ? "正在播放" : sAlbum) : sArtist)
                .setContentIntent(launchAppIntent())
                .setOnlyAlertOnce(true)
                .setShowWhen(false)
                .setVisibility(Notification.VISIBILITY_PUBLIC)
                .setOngoing(sPlaying);
        Bitmap art = decodeCover(sCover);
        if (art != null)
            builder.setLargeIcon(art);

        builder.addAction(new Notification.Action.Builder(
                android.R.drawable.ic_media_previous, "上一个", serviceIntent(ACTION_PREV)).build());
        builder.addAction(new Notification.Action.Builder(
                sPlaying ? android.R.drawable.ic_media_pause : android.R.drawable.ic_media_play,
                sPlaying ? "暂停" : "播放",
                serviceIntent(sPlaying ? ACTION_PAUSE : ACTION_PLAY)).build());
        builder.addAction(new Notification.Action.Builder(
                android.R.drawable.ic_media_next, "下一个", serviceIntent(ACTION_NEXT)).build());

        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.LOLLIPOP) {
            Notification.MediaStyle style = new Notification.MediaStyle()
                    .setMediaSession(mSession == null ? null : mSession.getSessionToken())
                    .setShowActionsInCompactView(0, 1, 2);
            builder.setStyle(style);
        }
        return builder.build();
    }

    private void createChannel() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.O || mNotificationManager == null)
            return;
        NotificationChannel channel = new NotificationChannel(CHANNEL_ID, "播放控制",
                NotificationManager.IMPORTANCE_LOW);
        channel.setDescription("后台播放与媒体控制");
        channel.setShowBadge(false);
        mNotificationManager.createNotificationChannel(channel);
    }

    private PendingIntent launchAppIntent() {
        Intent intent = getPackageManager().getLaunchIntentForPackage(getPackageName());
        if (intent == null)
            return null;
        intent.addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP | Intent.FLAG_ACTIVITY_CLEAR_TOP);
        return PendingIntent.getActivity(this, 0, intent, pendingFlags());
    }

    private PendingIntent serviceIntent(String action) {
        Intent intent = new Intent(this, MediaSessionService.class).setAction(action);
        return PendingIntent.getService(this, action.hashCode(), intent, pendingFlags());
    }

    private static int pendingFlags() {
        return Build.VERSION.SDK_INT >= Build.VERSION_CODES.M
                ? PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE
                : PendingIntent.FLAG_UPDATE_CURRENT;
    }

    private static Bitmap sCachedCover;
    private static String sCachedCoverPath = "";

    private static Bitmap decodeCover(String path) {
        if (path == null || path.isEmpty() || path.startsWith("http"))
            return null;
        if (path.equals(sCachedCoverPath))
            return sCachedCover;
        String local = path.startsWith("file://") ? path.substring(7) : path;
        Bitmap bitmap = null;
        try {
            BitmapFactory.Options options = new BitmapFactory.Options();
            options.inSampleSize = 2;
            bitmap = BitmapFactory.decodeFile(local, options);
        } catch (Throwable t) {
            bitmap = null;
        }
        sCachedCoverPath = path;
        sCachedCover = bitmap;
        return bitmap;
    }

    private void shutdown() {
        abandonFocusInternal();
        if (mNoisyReceiver != null) {
            try { unregisterReceiver(mNoisyReceiver); } catch (Throwable ignored) { }
            mNoisyReceiver = null;
        }
        if (mSession != null) {
            mSession.setActive(false);
            mSession.release();
            mSession = null;
        }
        try {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N)
                stopForeground(STOP_FOREGROUND_REMOVE);
            else
                stopForeground(true);
        } catch (Throwable ignored) {
        }
        if (mNotificationManager != null)
            mNotificationManager.cancel(NOTIFICATION_ID);
        if (sInstance == this)
            sInstance = null;
        stopSelf();
    }
}
