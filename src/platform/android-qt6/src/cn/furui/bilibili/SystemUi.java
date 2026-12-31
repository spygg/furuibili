package cn.furui.bilibili;

import android.app.Activity;
import android.content.Context;
import android.content.pm.ActivityInfo;
import android.graphics.Color;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.Drawable;
import android.os.Build;
import android.util.Log;
import android.view.View;
import android.view.Window;
import android.view.WindowInsetsController;
import android.view.WindowManager;

import java.lang.ref.WeakReference;

/**
 * 全面屏（edge-to-edge）适配 —— 照 FuruiFrench 真机验证过的方案移植。
 *
 * 问题：默认窗口被系统 fit 在挖孔/状态栏之下，挖孔区域露出系统黑底；
 * 且 Qt 6.11 在 attach 后约 0.5s 会把 layoutInDisplayCutoutMode 重置回 never，
 * 浅色主题下顶部就是一条黑带。
 *
 * 处理：
 *   · layoutInDisplayCutoutMode = SHORT_EDGES，允许内容画进挖孔两侧；
 *   · statusBarColor / decorView 背景按主题色补刷（C++ 经 setLightSystemBars 下发），
 *     即使窗口仍被系统 fit，状态栏区域也被画上主题底色，不会露黑；
 *   · 300ms × 7 的守卫线程反复重申窗口属性，对抗 Qt attach 后的重置；
 *   · 冷启动按系统深浅色给初值，避免启动瞬间闪黑。
 *
 * 安全区（状态栏/导航条/挖孔高度）不在这层上报 —— C++ 的 PlatformAdapter
 * 用差额算法直接读 WindowInsets，职责单一。
 */
public class SystemUi {
    private static final String TAG = "FuruiSystemUi";

    /** onCreate 时记下 Activity；C++ 侧传进来的是 Context，不能直接当 Activity 强转。 */
    private static WeakReference<Activity> sActivity = new WeakReference<>(null);
    /**
     * 最近一次 C++ 下发的系统栏底色（挖孔区域/状态栏背景，与 QML 页面底色同色）。
     * onWindowFocusChanged / onPostResume 会反复走 setup()，必须重刷这个值。
     * 注意不能用 -1 当「未设置」哨兵：浅色底 #F4F5F7 虽不是 -1，但白色系很容易
     * 撞上 jint 溢出陷阱，统一用布尔哨兵（FuruiFrench 真机实测的坑）。
     */
    private static volatile boolean sHasBg = false;
    private static volatile int sLastBg = 0xFFF4F5F7;
    private static WeakReference<Activity> sBarsActivity = new WeakReference<>(null);
    private static boolean sHasBarsState = false;
    private static boolean sLastLight = true;
    private static volatile int sOrientationSeq = 0;
    private static int sBarsBg = 0;
    private static WeakReference<Activity> sKeepActivity = new WeakReference<>(null);
    private static volatile int sKeepState = -1;

    /**
     * 统一的 edge-to-edge 属性应用（prepare / setup / 守卫线程都走这里）：
     * legacy flags（LAYOUT_FULLSCREEN|LAYOUT_STABLE）+ SHORT_EDGES + 主题底色。
     * 幂等，重复调用无副作用。
     */
    /**
     * 是否启用系统 fit（setDecorFitsSystemWindows(true)）：仅「车机」为 true。
     * 车机特征：状态栏可见时 WindowInsets 不上报顶部高度（自绘状态栏），也没有
     * 导航条 inset。判定在第一次 applyEdgeToEdge 时做一次并缓存（null=还没读到
     * 可靠的 insets，延到下一轮再判）；一旦判定不再翻转，避免全屏播放等状态栏
     * 隐藏的瞬间被误判成车机。
     */
    private static volatile Boolean sUseSystemFit = null;

    /** 返回 null 表示当前状态不能判定（insets 未就绪或正处于全屏播放），延后重试。 */
    private static Boolean detectCarLike(Window window, Activity activity) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.R)
            return Boolean.FALSE; // API 30 以下没有 fit 开关，走 legacy 差额算法
        try {
            final View decor = window.getDecorView();
            final android.view.WindowInsets root = decor.getRootWindowInsets();
            if (root == null)
                return null;
            final int top = root.getInsets(android.view.WindowInsets.Type.statusBars()).top;
            final int bottom = root.getInsets(android.view.WindowInsets.Type.systemBars()).bottom;
            if (top > 0 || bottom > 0)
                return Boolean.FALSE; // 明确是手机/平板，永久锁定
            // 全屏播放时系统栏被隐藏，insets 全 0 是暂时现象，不能据此误判成车机：
            // 一旦误判，setDecorFitsSystemWindows(true) 会永久改变首页布局。
            if ((window.getAttributes().flags & WindowManager.LayoutParams.FLAG_FULLSCREEN) != 0)
                return null;
            if (activity.getRequestedOrientation() == ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE)
                return null;
            return Boolean.TRUE;
        } catch (Exception e) {
            Log.w(TAG, "detectCarLike failed", e);
            return Boolean.FALSE; // 读不到按手机路径走，保守
        }
    }

    private static void applyEdgeToEdge(Activity activity) {
        final Window window = activity.getWindow();
        if (window == null)
            return;
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R && sUseSystemFit == null)
            sUseSystemFit = detectCarLike(window, activity);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R && Boolean.TRUE.equals(sUseSystemFit)) {
            // 照福瑞音乐（FuruiActivity.setupTransparentStatusBar）：R+ 的官方开关让
            // 系统自动把窗口 fit 到系统栏之下。车机的自绘状态栏不通过 WindowInsets
            // 上报高度（v1.3.12 的 48dp 兜底判不出），唯一可靠的让出路径就是系统 fit；
            // 真机上系统 fit 后 Qt 差额算法会把已让出量折抵掉，QML 不会双倍补边。
            //
            // 只在车机上启用：手机上 fit 与下面的 legacy LAYOUT_FULLSCREEN 并存，
            // 窗口仍锚定 y=0（顶部不让出）却被裁掉导航条高度，insets 又被消费成 0，
            // C++ 差额算法判成「已让出」不补边 → 内容顶到状态栏底下（v1.3.13
            // YY001094 挖孔机真机回归：首页顶栏/视频页播放器被状态栏盖住一半）。
            window.setDecorFitsSystemWindows(true);
        }
        final View decor = window.getDecorView();
        // 只在值确实不同时写回：守卫每 300ms 跑一轮、生命周期重复调用 setup，
        // 大多数轮次 Qt 并没有重置属性，跳过无谓的 WindowManager 往返。
        final int vis = decor.getSystemUiVisibility();
        final int wantedVis = vis | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                | View.SYSTEM_UI_FLAG_LAYOUT_STABLE;
        if (wantedVis != vis)
            decor.setSystemUiVisibility(wantedVis);
        WindowManager.LayoutParams lp = window.getAttributes();
        boolean changed = false;
        if ((lp.flags & WindowManager.LayoutParams.FLAG_DRAWS_SYSTEM_BAR_BACKGROUNDS) == 0) {
            lp.flags |= WindowManager.LayoutParams.FLAG_DRAWS_SYSTEM_BAR_BACKGROUNDS;
            changed = true;
        }
        final int translucent = WindowManager.LayoutParams.FLAG_TRANSLUCENT_STATUS
                | WindowManager.LayoutParams.FLAG_TRANSLUCENT_NAVIGATION;
        if ((lp.flags & translucent) != 0) {
            lp.flags &= ~translucent;
            changed = true;
        }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P
                && lp.layoutInDisplayCutoutMode
                        != WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES) {
            lp.layoutInDisplayCutoutMode =
                    WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            changed = true;
        }
        if (changed)
            window.setAttributes(lp);
        applyBarColors(window);
        if (window.getNavigationBarColor() != Color.TRANSPARENT)
            window.setNavigationBarColor(Color.TRANSPARENT);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q
                && sNavContrastActivity.get() != activity) {
            sNavContrastActivity = new WeakReference<>(activity);
            window.setNavigationBarContrastEnforced(false);
        }
    }

    /**
     * Qt 6.11 在 attach 后约 0.5~1s 会把 layoutInDisplayCutoutMode 重置回 never
     * （FuruiFrench 真机 dumpsys 取证），系统因此把整个窗口 fit 到挖孔/状态栏之下，
     * 顶部露出黑条。生命周期里的重刷不够及时（focus 回调先于 Qt 的重置），所以
     * 这里放一个约 2s 的守卫：每 300ms 重申一次 edge-to-edge 属性，期间无论 Qt
     * 何时重置都会被补回。
     */
    private static int sGuardRounds = 0;
    private static WeakReference<Activity> sGuardedActivity = new WeakReference<>(null);
    private static WeakReference<Activity> sNavContrastActivity = new WeakReference<>(null);

    private static final Runnable sGuardTick = new Runnable() {
        @Override
        public void run() {
            final Activity activity = sActivity.get();
            if (activity == null || activity.isFinishing() || activity.isDestroyed()
                    || sGuardRounds <= 0)
                return;
            applyEdgeToEdge(activity);
            sGuardRounds--;
            activity.getWindow().getDecorView().postDelayed(this, 300);
        }
    };

    private static void armGuard(Activity activity) {
        sGuardRounds = 7;
        activity.getWindow().getDecorView().removeCallbacks(sGuardTick);
        activity.getWindow().getDecorView().postDelayed(sGuardTick, 300);
    }

    /** 必须在 Activity.super.onCreate() **之前**调用：cutoutMode 要赶在 Qt 读窗口尺寸前生效。 */
    public static void prepare(Activity activity) {
        if (activity == null || activity.getWindow() == null)
            return;
        sActivity = new WeakReference<>(activity);
        if (sKeepActivity.get() != activity) {
            sKeepActivity = new WeakReference<>(activity);
            sKeepState = -1;
        }
        // C++ 主题下发前的冷启动初值：按系统深浅色给底色（应用默认「跟随系统」，
        // 两者一致），避免启动瞬间挖孔区域闪黑或闪白。色值取 Theme.bg 的两套值。
        final int night = activity.getResources().getConfiguration().uiMode
                & android.content.res.Configuration.UI_MODE_NIGHT_MASK;
        sLastBg = night == android.content.res.Configuration.UI_MODE_NIGHT_YES
                ? 0xFF101116 : 0xFFF4F5F7;
        sHasBg = true;
        applyEdgeToEdge(activity);
    }

    public static void setup(Activity activity) {
        if (activity == null)
            return;
        sActivity = new WeakReference<>(activity);
        if (activity.getWindow() == null)
            return;
        applyEdgeToEdge(activity);
        // 守卫只针对「Qt attach 后重置 cutoutMode」这一趟：每个 Activity 只布防一次，
        // 生命周期里重复触发的 setup 不再重新拉起 7 轮定时器。
        if (sGuardedActivity.get() != activity) {
            sGuardedActivity = new WeakReference<>(activity);
            armGuard(activity);
        }
    }

    /**
     * 状态栏/导航栏图标明暗 + 挖孔区域底色：浅色主题用深色图标，深色主题用浅色图标。
     * 底色由 C++ 按当前 QML 页面底色（Theme.bg）显式下发，保证挖孔区域与页面无缝、
     * 且随应用主题（默认跟随系统深浅色）实时切换。
     *
     * C++ 侧可能在非 UI 线程调用；Window/View 的 API 只能在 Android 主线程执行，
     * 否则触发 CalledFromWrongThreadException，所以统一切到 UI 线程。
     */
    public static void setLightSystemBars(Context context, boolean light, int bgColor) {
        final Activity activity = resolveActivity(context);
        if (activity == null)
            return;
        // 同 Activity 同参数重复下发直接跳过（C++ 在主题初始化/变更时可能连发多次）。
        if (sHasBarsState && sBarsActivity.get() == activity
                && sLastLight == light && sBarsBg == bgColor)
            return;
        sBarsActivity = new WeakReference<>(activity);
        sHasBarsState = true;
        sLastLight = light;
        sBarsBg = bgColor;
        sLastBg = bgColor;
        sHasBg = true;
        activity.runOnUiThread(new Runnable() {
            @Override
            public void run() {
                if (activity.isFinishing() || activity.isDestroyed())
                    return;
                // 新的 Activity / 主题状态已覆盖本次下发时直接丢弃旧任务
                if (sBarsActivity.get() != activity || sLastLight != light)
                    return;
                applySystemBars(activity, light);
            }
        });
    }

    private static void applySystemBars(final Activity activity, final boolean light) {
        if (activity.isFinishing() || activity.isDestroyed())
            return;
        Window window = activity.getWindow();
        if (window == null)
            return;
        // 状态栏那条区域要么被 QML 内容盖住（窗口铺满时），要么由系统用
        // statusBarColor 绘制（窗口被 fit 时）——两种情况下刷主题色都正确。
        applyBarColors(window);

        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            applyLightBars(window, light);
            // Qt 在窗口 attach / 页面切换时会重设系统栏外观，延后一帧再补一次
            // （图标明暗 + 挖孔区域底色一起补）。
            window.getDecorView().postDelayed(new Runnable() {
                @Override
                public void run() {
                    if (activity.isFinishing() || activity.isDestroyed())
                        return;
                    // 延迟补刷期间若换了 Activity 或主题，旧任务不能覆盖新状态
                    if (sBarsActivity.get() != activity || sLastLight != light)
                        return;
                    final Window w = activity.getWindow();
                    if (w == null)
                        return;
                    applyBarColors(w);
                    applyLightBars(w, light);
                }
            }, 120);
            return;
        }
        View decor = window.getDecorView();
        int flags = decor.getSystemUiVisibility();
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            flags = light ? (flags | View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR
                    | View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR)
                    : (flags & ~(View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR
                    | View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR));
        } else if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
            flags = light ? (flags | View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR)
                    : (flags & ~View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR);
        }
        decor.setSystemUiVisibility(flags);
    }

    /** 状态栏/窗口背景统一切换点：所有路径（prepare/setup/applySystemBars）都走这里。 */
    private static void applyBarColors(Window window) {
        if (window == null)
            return;
        // 手机：状态栏透明沉浸 —— 窗口已有 LAYOUT_FULLSCREEN，QML 内容直接铺到
        // 状态栏后面，视频页播放器从 y=0 起与官方一致（若刷不透明底色，铺进
        // 状态栏区域的画面就被一条白/灰条盖住，播放器只能整体下移，整页看起来
        // 「太靠下」）。挖孔区域由 QML 页面背景填充，decor 背景色兜底防露黑。
        // 车机：窗口被系统 fit，QML 画不到状态栏区域，仍用主题底色填状态栏。
        final int statusColor = Boolean.TRUE.equals(sUseSystemFit) ? sLastBg : Color.TRANSPARENT;
        if (window.getStatusBarColor() != statusColor)
            window.setStatusBarColor(statusColor);
        final View decor = window.getDecorView();
        final Drawable bg = decor.getBackground();
        if (!(bg instanceof ColorDrawable) || ((ColorDrawable) bg).getColor() != sLastBg)
            decor.setBackgroundColor(sLastBg);
    }

    private static void applyLightBars(Window window, boolean light) {
        if (window == null)
            return;
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            WindowInsetsController controller = window.getInsetsController();
            if (controller == null)
                return;
            int mask = WindowInsetsController.APPEARANCE_LIGHT_STATUS_BARS
                    | WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS;
            controller.setSystemBarsAppearance(light ? mask : 0, mask);
        }
    }

    /**
     * 前台播放时保持屏幕常亮。
     *
     * 用窗口标志 FLAG_KEEP_SCREEN_ON，而不是 PARTIAL_WAKE_LOCK：前者只在窗口可见时
     * 生效，页面切后台/锁屏后系统自动恢复休眠，不需要额外权限，也不会出现「后台听歌
     * 屏幕一直亮着」的耗电问题。C++ 侧只在「播放中且应用在前台」时下发 true。
     */
    public static void setKeepScreenOn(Context context, boolean on) {
        final Activity activity = resolveActivity(context);
        if (activity == null)
            return;
        final int want = on ? 1 : 0;
        if (sKeepActivity.get() == activity && sKeepState == want)
            return;
        activity.runOnUiThread(new Runnable() {
            @Override
            public void run() {
                if (activity.isFinishing() || activity.isDestroyed())
                    return;
                // 旧 Activity 的延迟任务不能覆盖新 Activity 的状态
                final Activity currentActivity = sActivity.get();
                if (currentActivity != null && currentActivity != activity)
                    return;
                Window window = activity.getWindow();
                if (window == null)
                    return;
                final boolean current = (window.getAttributes().flags
                        & WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON) != 0;
                if (current != on) {
                    if (on)
                        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
                    else
                        window.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
                }
                // 只有真正应用到窗口后才记录缓存，失败时下次还能重试
                sKeepActivity = new WeakReference<>(activity);
                sKeepState = want;
            }
        });
    }

    /**
     * 视频全屏时强制横屏，退出全屏时按设备形态恢复。
     *
     * QWindow::contentOrientation 在 Android 上只是「建议方向」，Manifest 里
     * screenOrientation=unspecified 且多数手机默认关闭自动旋转时，它不会真正
     * 让 Activity 转横屏（表现就是点了全屏只变成竖屏铺满）。必须直接调
     * Activity.setRequestedOrientation 才可靠。
     *
     * 有传感器时优先 SENSOR_LANDSCAPE：它能让系统真正旋转 Display（GSI/TrebleDroid
     * 上实测 806x360），而一上来就硬锁 LANDSCAPE 反而会被某些 ROM 塞进 360x161 的
     * letterbox。若自动旋转关闭导致 SENSOR_LANDSCAPE 没转成横屏，延时补发硬锁
     * LANDSCAPE，保证「点全屏一定横屏全屏」。
     *
     * 退出时手机显式 PORTRAIT：若恢复 UNSPECIFIED，用户横着拿手机或自动旋转
     * 开着时 Activity 会继续停在横屏，首页按横屏布局渲染（侧栏 + 多列 + 大字号），
     * 看起来就是「从播放页退出后布局变了」。车机/平板（portraitOnExit=false）
     * 保持 UNSPECIFIED，不破坏原生横屏形态。
     */
    public static void setOrientation(Context context, final boolean landscape,
                                      final boolean portraitOnExit) {
        final Activity activity = resolveActivity(context);
        if (activity == null)
            return;
        activity.runOnUiThread(new Runnable() {
            @Override
            public void run() {
                final boolean hasSensor = activity.getPackageManager().hasSystemFeature(
                        android.content.pm.PackageManager.FEATURE_SENSOR_ACCELEROMETER);
                final int sensorLandscape = hasSensor
                        ? ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE
                        : ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE;
                final int want = landscape
                        ? sensorLandscape
                        : (portraitOnExit ? ActivityInfo.SCREEN_ORIENTATION_PORTRAIT
                                          : ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED);
                final int seq = ++sOrientationSeq;
                applyOrientation(activity, want);
                Log.i(TAG, "setOrientation landscape=" + landscape
                        + " portraitOnExit=" + portraitOnExit + " want=" + want);
                // 旋转动画 + Qt/ROM 异步覆盖的兜底：横屏请求若没真正转成横屏，
                // 补发硬锁 LANDSCAPE；退出时若方向被 Qt 改回，重申目标方向。
                activity.getWindow().getDecorView().postDelayed(new Runnable() {
                    @Override
                    public void run() {
                        if (seq != sOrientationSeq) return;
                        final View decor = activity.getWindow().getDecorView();
                        final boolean isLandscape = decor.getWidth() > decor.getHeight();
                        if (landscape) {
                            if (!isLandscape) {
                                applyOrientation(activity,
                                        ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE);
                                Log.i(TAG, "setOrientation fallback LANDSCAPE");
                            }
                        } else if (activity.getRequestedOrientation() != want) {
                            applyOrientation(activity, want);
                        }
                    }
                }, 900);
                // 旋转/全屏切换会让部分 ROM 重置 edge-to-edge 属性（LAYOUT_FULLSCREEN /
                // cutoutMode），把整个 Qt 表面下移一个状态栏高度：退出全屏回首页时
                // 状态栏变黑且顶部多出一条空白。延时重申窗口属性与状态栏外观，
                // 把表面拉回 (0,0) 铺满（PLU110 真机实测）。
                activity.getWindow().getDecorView().postDelayed(new Runnable() {
                    @Override
                    public void run() {
                        if (seq != sOrientationSeq) return;
                        applyEdgeToEdge(activity);
                        applySystemBars(activity, sLastLight);
                    }
                }, 600);
                activity.getWindow().getDecorView().postDelayed(new Runnable() {
                    @Override
                    public void run() {
                        if (seq != sOrientationSeq) return;
                        applyEdgeToEdge(activity);
                        applySystemBars(activity, sLastLight);
                    }
                }, 1400);
            }
        });
    }

    private static void applyOrientation(Activity activity, int want) {
        if (activity.getRequestedOrientation() != want)
            activity.setRequestedOrientation(want);
    }

    /**
     * 重启应用：硬解看门狗判定 MediaCodec 无输出后由 C++ 调用。
     * 环境变量（QT_FFMPEG_DECODING_HW_DEVICE_TYPES）在 Qt 进程内只读一次，
     * 运行时改不生效，只能重启进程。用 AlarmManager 调度 400ms 后拉起
     * 主 Activity（FLAG_CLEAR_TASK 清干净任务栈），随后结束当前进程——
     * 不能直接 startActivity 再退出：新 Activity 在同一个进程里，会一起被杀。
     */
    public static void restartApp(Context context) {
        final Activity activity = resolveActivity(context);
        android.content.Intent intent = new android.content.Intent();
        intent.setClassName(context.getPackageName(),
                activity != null ? activity.getClass().getName()
                                 : "cn.furui.bilibili.FuruiActivity");
        intent.addFlags(android.content.Intent.FLAG_ACTIVITY_NEW_TASK
                | android.content.Intent.FLAG_ACTIVITY_CLEAR_TASK);
        final android.app.PendingIntent pi = android.app.PendingIntent.getActivity(
                context, 4001, intent,
                android.app.PendingIntent.FLAG_ONE_SHOT
                        | (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M
                                   ? android.app.PendingIntent.FLAG_IMMUTABLE : 0));
        final android.app.AlarmManager am =
                (android.app.AlarmManager) context.getSystemService(Context.ALARM_SERVICE);
        if (am != null)
            am.set(android.app.AlarmManager.ELAPSED_REALTIME,
                    android.os.SystemClock.elapsedRealtime() + 400, pi);
        if (activity != null)
            activity.finishAffinity();
        Runtime.getRuntime().exit(0);
    }

    private static Activity resolveActivity(Context context) {
        Activity fromRef = sActivity.get();
        if (fromRef != null && !fromRef.isFinishing() && !fromRef.isDestroyed())
            return fromRef;
        if (context instanceof Activity) {
            Activity a = (Activity) context;
            if (!a.isFinishing() && !a.isDestroyed())
                return a;
        }
        return null;
    }
}
