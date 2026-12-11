package cn.furui.bilibili;

import android.content.Intent;
import android.os.Bundle;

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
}
