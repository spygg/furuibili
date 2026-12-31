// 福瑞哔哩 - 音频焦点 / 耳机断开监听
//
// Qt Multimedia 不管 Android 的音频焦点，也不监听耳机拔出，所以：
//   · 蓝牙耳机一断，声音立刻从外放响起来；
//   · 来电 / 导航播报 / 另一个播放器出声时两边一起放，声音打架。
//
// 这里申请 AUDIOFOCUS_GAIN（USAGE_MEDIA），系统一收回焦点就 nativeOnFocusChange
// 回调到 C++；ACTION_AUDIO_BECOMING_NOISY（拔耳机 / 断蓝牙）走另一个回调。
// C++ 侧落点见 src/core/audiogate.cpp。
package cn.furui.bilibili;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.ApplicationInfo;
import android.media.AudioAttributes;
import android.media.AudioDeviceCallback;
import android.media.AudioDeviceInfo;
import android.media.AudioFocusRequest;
import android.media.AudioManager;
import android.os.Build;
import android.util.Log;

public final class AudioFocusHelper {
    private static final String TAG = "FuruiAudio";

    private static AudioManager sAm;
    private static AudioFocusRequest sRequest;   // API 26+
    private static BroadcastReceiver sNoisy;
    private static BroadcastReceiver sSelfTest;
    private static boolean sFocused;
    // 当前是否已有蓝牙音频输出（A2DP / BLE 耳机 / 蓝牙 SCO）。
    private static boolean sBtAudioOn = false;
    private static AudioDeviceCallback sDeviceCallback;

    /** 焦点变化：-1 永久丢失、-2 暂时丢失、-3 建议压低、1 恢复 */
    private static native void nativeOnFocusChange(int change);

    /** 拔出有线耳机 / 断开蓝牙耳机 */
    private static native void nativeOnBecomingNoisy();

    /** 蓝牙音频输出接入 / 断开：C++ 侧据此重建播放流，让声音跟随新设备。 */
    private static native void nativeOnBtAudioChanged(boolean on);

    private AudioFocusHelper() {}

    // 用 AudioDeviceCallback 监听输出设备变化，比 BluetoothA2dp 广播更可靠：
    // 不需要 BLUETOOTH_CONNECT 运行时权限，且 BLE 耳机 / 蓝牙音箱同样覆盖。
    private static final AudioDeviceCallback DEVICE_CALLBACK = new AudioDeviceCallback() {
        @Override
        public void onAudioDevicesAdded(AudioDeviceInfo[] added) {
            if (hasBluetoothOutput() && !sBtAudioOn) {
                sBtAudioOn = true;
                Log.i(TAG, "bluetooth audio device connected");
                notifyBtAudioChanged(true);
            }
        }

        @Override
        public void onAudioDevicesRemoved(AudioDeviceInfo[] removed) {
            if (!hasBluetoothOutput() && sBtAudioOn) {
                sBtAudioOn = false;
                Log.i(TAG, "bluetooth audio device disconnected");
                notifyBtAudioChanged(false);
            }
        }
    };

    private static boolean hasBluetoothOutput() {
        if (sAm == null)
            return false;
        for (AudioDeviceInfo d : sAm.getDevices(AudioManager.GET_DEVICES_OUTPUTS)) {
            int t = d.getType();
            if (t == AudioDeviceInfo.TYPE_BLUETOOTH_A2DP
                    || t == AudioDeviceInfo.TYPE_BLUETOOTH_SCO
                    || (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S
                        && t == AudioDeviceInfo.TYPE_BLE_HEADSET)) {
                return true;
            }
        }
        return false;
    }

    private static void notifyBtAudioChanged(boolean on) {
        try {
            nativeOnBtAudioChanged(on);
        } catch (Throwable t) {
            Log.w(TAG, "native bt audio event failed: " + on, t);
        }
    }

    private static void notifyFocusChange(int change) {
        try {
            nativeOnFocusChange(change);
        } catch (Throwable t) {
            Log.w(TAG, "native focus event failed: " + change, t);
        }
    }

    private static void notifyBecomingNoisy() {
        try {
            nativeOnBecomingNoisy();
        } catch (Throwable t) {
            Log.w(TAG, "native noisy event failed", t);
        }
    }

    private static final AudioManager.OnAudioFocusChangeListener LISTENER = change -> {
        Log.i(TAG, "focus change=" + change);
        // 永久丢失和暂时丢失后焦点都不在我们手里了；若不清理，下次 request() 会误以为
        // 仍持有焦点而不再向系统申请，暂停后恢复播放就抢不回焦点。
        if (change == AudioManager.AUDIOFOCUS_LOSS
                || change == AudioManager.AUDIOFOCUS_LOSS_TRANSIENT)
            sFocused = false;
        notifyFocusChange(change);
    };

    private static AudioManager am(Context context) {
        if (sAm == null && context != null) {
            Context app = context.getApplicationContext();
            if (app == null)
                app = context;
            sAm = (AudioManager) app.getSystemService(Context.AUDIO_SERVICE);
        }
        return sAm;
    }

    /**
     * 申请音频焦点。已持有则不重复申请。顺带注册耳机断开广播（只注册一次）。
     * 返回是否拿到焦点。
     */
    public static synchronized boolean request(Context context) {
        if (context == null) return false;
        AudioManager mgr = am(context);
        if (mgr == null) return false;

        Context app = context.getApplicationContext();
        if (app == null) app = context;
        registerNoisy(app);
        registerSelfTest(app);

        if (sFocused) return true;
        int result;
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            if (sRequest == null) {
                AudioAttributes attrs = new AudioAttributes.Builder()
                        .setUsage(AudioAttributes.USAGE_MEDIA)
                        .setContentType(AudioAttributes.CONTENT_TYPE_MOVIE)
                        .build();
                sRequest = new AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN)
                        .setAudioAttributes(attrs)
                        .setOnAudioFocusChangeListener(LISTENER)
                        // 不自动 ducking：收到 -3 由上层决定要不要处理
                        .setWillPauseWhenDucked(false)
                        .build();
            }
            result = mgr.requestAudioFocus(sRequest);
        } else {
            result = mgr.requestAudioFocus(LISTENER, AudioManager.STREAM_MUSIC,
                                           AudioManager.AUDIOFOCUS_GAIN);
        }
        sFocused = result == AudioManager.AUDIOFOCUS_REQUEST_GRANTED;
        Log.i(TAG, "requestAudioFocus granted=" + sFocused);
        return sFocused;
    }

    /** 释放焦点（暂停/停止播放时调用）。收音机等场景不要长期占着焦点。 */
    public static synchronized void abandon(Context context) {
        AudioManager mgr = am(context);
        if (mgr != null) {
            try {
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                    if (sRequest != null) mgr.abandonAudioFocusRequest(sRequest);
                } else {
                    mgr.abandonAudioFocus(LISTENER);
                }
            } catch (Throwable t) {
                Log.w(TAG, "abandonAudioFocus failed", t);
            }
        }
        sFocused = false;
    }

    /**
     * 应用启动时调用一次：注册音频输出设备监听，并记录当前是否已有蓝牙设备。
     * 与音频焦点解耦——用户在没播放时连上蓝牙、随后点播放也应走蓝牙。
     */
    public static synchronized void init(Context context) {
        if (context == null)
            return;
        AudioManager mgr = am(context);
        if (mgr == null)
            return;
        Context app = context.getApplicationContext();
        registerDeviceCallback(app != null ? app : context);
        sBtAudioOn = hasBluetoothOutput();
        Log.i(TAG, "init: bluetooth audio output = " + sBtAudioOn);
    }

    /** 当前是否持有音频焦点（与 request/abandon/焦点回调同步维护）。 */
    public static synchronized boolean hasAudioFocus() { return sFocused; }

    /** C++/QML 查询当前蓝牙音频输出状态。 */
    public static boolean isBluetoothAudioOn() {
        return sBtAudioOn;
    }

    private static void registerDeviceCallback(Context appContext) {
        if (sDeviceCallback != null || sAm == null)
            return;
        try {
            sAm.registerAudioDeviceCallback(DEVICE_CALLBACK, null);
            sDeviceCallback = DEVICE_CALLBACK;
        } catch (Throwable t) {
            Log.w(TAG, "registerAudioDeviceCallback failed", t);
        }
    }

    /**
     * 自测钩子：只给「可调试包」注册，发布包（FLAG_DEBUGGABLE=0）直接跳过。
     *
     * 真机上没有可靠办法让别的应用主动来抢焦点（QQ音乐/福瑞音乐启动后都不自动播），
     * 所以留一个广播入口。它走的是和真实焦点回调**完全相同**的入口
     * （AudioManager.OnAudioFocusChangeListener），验证的正是
     * JNI → C++ → QML 这一段有没有断，不是另写一条假路径。
     *
     *   adb shell am broadcast -a cn.furui.bilibili.SELFTEST --es what focus --ei code -1
     *   adb shell am broadcast -a cn.furui.bilibili.SELFTEST --es what noisy
     */
    private static void registerSelfTest(Context appContext) {
        if (sSelfTest != null || appContext == null) return;
        if ((appContext.getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) == 0)
            return;
        sSelfTest = new BroadcastReceiver() {
            @Override
            public void onReceive(Context c, Intent intent) {
                if (intent == null) return;
                String what = intent.getStringExtra("what");
                Log.i(TAG, "SELFTEST " + what);
                if ("noisy".equals(what)) {
                    notifyBecomingNoisy();
                    return;
                }
                int code = intent.getIntExtra("code", AudioManager.AUDIOFOCUS_LOSS);
                LISTENER.onAudioFocusChange(code);
            }
        };
        IntentFilter filter = new IntentFilter("cn.furui.bilibili.SELFTEST");
        try {
            if (Build.VERSION.SDK_INT >= 33)
                appContext.registerReceiver(sSelfTest, filter, Context.RECEIVER_EXPORTED);
            else
                appContext.registerReceiver(sSelfTest, filter);
        } catch (Throwable t) {
            Log.w(TAG, "registerReceiver(selftest) failed", t);
            sSelfTest = null;
        }
    }

    private static void registerNoisy(Context appContext) {
        if (sNoisy != null || appContext == null) return;
        sNoisy = new BroadcastReceiver() {
            @Override
            public void onReceive(Context c, Intent intent) {
                if (intent == null) return;
                if (AudioManager.ACTION_AUDIO_BECOMING_NOISY.equals(intent.getAction())) {
                    Log.i(TAG, "ACTION_AUDIO_BECOMING_NOISY");
                    notifyBecomingNoisy();
                }
            }
        };
        IntentFilter filter = new IntentFilter(AudioManager.ACTION_AUDIO_BECOMING_NOISY);
        try {
            // Android 13+ 注册广播必须带导出标记；这是系统保护的广播，用 EXPORTED 合法
            if (Build.VERSION.SDK_INT >= 33)
                appContext.registerReceiver(sNoisy, filter, Context.RECEIVER_EXPORTED);
            else
                appContext.registerReceiver(sNoisy, filter);
        } catch (Throwable t) {
            Log.w(TAG, "registerReceiver(noisy) failed", t);
            sNoisy = null;
        }
    }
}
