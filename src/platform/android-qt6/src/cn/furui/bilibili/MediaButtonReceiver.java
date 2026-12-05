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
        // 全系统广播：别的 App 正在放歌时不要跟着切
        if (!MediaSessionService.hasAudioFocus())
            return;
        MediaSessionService.handleMediaKey(key.getKeyCode());
    }
}
