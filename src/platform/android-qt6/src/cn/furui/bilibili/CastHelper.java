package cn.furui.bilibili;

import android.content.Context;
import android.net.wifi.WifiManager;

/**
 * 投屏的 Android 侧补丁。
 *
 * SSDP 发现要往 239.255.255.250:1900 发组播并接收回包，而 Android 默认
 * 会把非组播锁持有者的组播包丢掉 —— C++ 的 QUdpSocket 代码完全正确，
 * 但收不到任何响应，表现就是「扫不到电视」。所以扫描前后必须拿/放 MulticastLock。
 */
public final class CastHelper {
    private static WifiManager.MulticastLock sLock;

    private CastHelper() {}

    /** 开始扫描前调用；拿不到锁也不算失败（部分 ROM 不需要锁）。 */
    public static void acquire(Context ctx) {
        try {
            WifiManager wifi = (WifiManager) ctx.getApplicationContext()
                                    .getSystemService(Context.WIFI_SERVICE);
            if (wifi == null)
                return;
            if (sLock != null) {
                // 已有实例直接复用，避免覆盖静态引用后旧锁永远无法 release
                if (!sLock.isHeld())
                    sLock.acquire();
                return;
            }
            sLock = wifi.createMulticastLock("furui-cast");
            sLock.setReferenceCounted(true);
            sLock.acquire();
            android.util.Log.i("CastHelper", "已获取 WiFi 组播锁");
        } catch (Exception e) {
            android.util.Log.w("CastHelper", "获取组播锁失败（部分设备不需要）", e);
        }
    }

    /** 扫描结束调用，别让锁一直抱着耗电。 */
    public static void release() {
        if (sLock == null)
            return;
        try {
            if (sLock.isHeld())
                sLock.release();
        } catch (Exception ignored) {
        }
        sLock = null;
    }
}
