package cn.furui.bilibili;

import android.graphics.Color;
import android.os.Build;
import android.os.Bundle;
import android.view.View;
import android.view.Window;
import android.view.WindowManager;

import org.qtproject.qt.android.bindings.QtActivity;

/**
 * 照 free_music_hunyuan FuruiActivity 原样移植的全面屏设置：
 *   · decorFitsSystemWindows(true)：软键盘继续走 adjustResize，输入框不会被键盘挡住；
 *   · SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN|LAYOUT_STABLE：内容画到状态栏下面，且旋转/切
 *     主题时 insets 高度稳定（legado ActivityExtensions.fullScreen() 的核心两行）；
 *   · 清掉半透明系统栏 flag、加 DRAWS_SYSTEM_BAR_BACKGROUNDS、状态栏透明。
 * 安全区数值全部由 C++ 的差额算法（PlatformAdapter::refreshInsets）算出后交给 QML。
 */
public class FuruiActivity extends QtActivity {
    @Override
    public void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        applyEdgeToEdge();
    }

    private void applyEdgeToEdge() {
        Window window = getWindow();
        if (window == null)
            return;
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            // Android 11+ 的官方开关：decor 不自动为系统栏留白，由 View 的 insets 处理。
            window.setDecorFitsSystemWindows(true);
        }
        View decor = window.getDecorView();
        // LAYOUT_FULLSCREEN + LAYOUT_STABLE：内容可以画到状态栏下，且旋转/切主题时
        // insets 高度稳定。这是 legado ActivityExtensions.fullScreen() 的核心两行。
        decor.setSystemUiVisibility(View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                | View.SYSTEM_UI_FLAG_LAYOUT_STABLE);
        window.clearFlags(WindowManager.LayoutParams.FLAG_TRANSLUCENT_STATUS
                | WindowManager.LayoutParams.FLAG_TRANSLUCENT_NAVIGATION);
        window.addFlags(WindowManager.LayoutParams.FLAG_DRAWS_SYSTEM_BAR_BACKGROUNDS);
        window.setStatusBarColor(Color.TRANSPARENT);
    }
}
