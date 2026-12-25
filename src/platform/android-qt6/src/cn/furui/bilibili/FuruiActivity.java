package cn.furui.bilibili;

import android.content.Intent;
import android.os.Bundle;
import android.util.Log;
import android.view.KeyEvent;

import org.qtproject.qt.android.bindings.QtActivity;

/**
 * 照 FuruiFrench 真机验证过的方案接入 SystemUi（见 SystemUi.java 顶部注释）：
 *   · prepare() 早于 super.onCreate()：SHORT_EDGES + 主题底色要赶在 Qt 读窗口
 *     尺寸之前生效；
 *   · onCreate / onPostResume / 获得焦点三个时机都跑一遍 setup()，加上 2s 守卫
 *     线程，对抗 Qt 6.11 attach 后把 cutoutMode 重置回 never（挖孔区域露黑的根源）；
 *   · 安全区数值仍由 C++ 的差额算法（PlatformAdapter::refreshInsets）算出后交给 QML。
 */
public class FuruiActivity extends QtActivity {
    @Override
    public void onCreate(Bundle savedInstanceState) {
        SystemUi.prepare(this);
        // 意见反馈选图要用 startActivityForResult，必须拿到真正的 Activity
        FeedbackHelper.setActivity(this);
        super.onCreate(savedInstanceState);
        SystemUi.setup(this);
    }

    @Override
    protected void onDestroy() {
        FeedbackHelper.setActivity(null);
        super.onDestroy();
    }

    @Override
    protected void onPostResume() {
        super.onPostResume();
        SystemUi.setup(this);
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus)
            SystemUi.setup(this);
    }

    // 意见反馈选照片的返回结果（FeedbackHelper 只认自己的 requestCode）
    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        FeedbackHelper.onActivityResult(requestCode, resultCode, data);
    }

    // 车机实体媒体键：BYD 等机型把 NEXT/PREV 当普通 KeyEvent 发给前台
    // Activity，不走 MediaSession 回调（与福瑞音乐同款处理）。这里先接住并
    // 转成播放命令；UP 也吞掉，避免 Qt 再收到一次配对事件（QML 侧也有
    // Key_Media* 兜底，两边只会命中一边）。
    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        final int code = event.getKeyCode();
        if (code == KeyEvent.KEYCODE_MEDIA_NEXT
                || code == KeyEvent.KEYCODE_MEDIA_PREVIOUS
                || code == KeyEvent.KEYCODE_MEDIA_PLAY_PAUSE
                || code == KeyEvent.KEYCODE_MEDIA_PLAY
                || code == KeyEvent.KEYCODE_MEDIA_PAUSE
                || code == KeyEvent.KEYCODE_MEDIA_SKIP_FORWARD
                || code == KeyEvent.KEYCODE_MEDIA_SKIP_BACKWARD) {
            if (event.getAction() == KeyEvent.ACTION_DOWN) {
                Log.w("FuruiMedia", "media key code=" + code);
                MediaSessionService.handleMediaKey(code);
            }
            return true;
        }
        return super.dispatchKeyEvent(event);
    }
}
