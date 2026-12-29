// 福瑞哔哩 - 媒体按钮广播接收器
//
// 车机/蓝牙耳机可能发 android.intent.action.MEDIA_BUTTON 广播（而不是走 MediaSession
// transport controls）。这里转成 MediaSessionService 的统一命令入口。
package cn.furui.bilibili;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.os.Build;
import android.view.KeyEvent;

public class MediaButtonReceiver extends BroadcastReceiver {
    @Override
    public void onReceive(Context context, Intent intent) {
        if (intent == null || !Intent.ACTION_MEDIA_BUTTON.equals(intent.getAction()))
            return;
        KeyEvent key;
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU)
            key = intent.getParcelableExtra(Intent.EXTRA_KEY_EVENT, KeyEvent.class);
        else
            key = intent.getParcelableExtra(Intent.EXTRA_KEY_EVENT);
        if (key == null
                || (key.getAction() != KeyEvent.ACTION_DOWN
                    && key.getAction() != KeyEvent.ACTION_UP))
            return;
        // 全系统广播：别的 App 正在放歌时不要跟着切。
        // 本应用的焦点实际由 AudioFocusHelper（AudioGate）持有，C++ 侧不调
        // MediaSessionService.acquireFocus —— 只查后者 sFocused 会恒为 false，
        // 车机/蓝牙耳机按键永远失效。两处持有任一焦点都接受本应用的按键。
        if (!MediaSessionService.hasAudioFocus() && !AudioFocusHelper.hasAudioFocus())
            return;
        MediaSessionService.handleMediaKey(key.getKeyCode());
    }
}
