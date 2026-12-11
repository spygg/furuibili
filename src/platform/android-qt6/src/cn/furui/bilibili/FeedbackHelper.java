package cn.furui.bilibili;

import android.app.Activity;
import android.content.ClipData;
import android.content.Context;
import android.content.Intent;
import android.net.Uri;
import android.os.Build;
import android.util.Base64;
import android.widget.Toast;

import androidx.core.content.FileProvider;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.InputStream;
import java.lang.ref.WeakReference;
import java.util.ArrayList;

/**
 * 意见反馈的书签：选照片 + 调起系统邮件应用。
 *
 * 为什么放在 Java 侧：
 *   · startActivityForResult 的结果必须由 Activity 接，C++ 拿不到 onActivityResult；
 *   · Android 7+ 跨应用传文件必须走 FileProvider，Java 侧一行就能转 content://；
 *   · mailto: 没有标准附件字段，只有 Intent 的 EXTRA_STREAM 才带得了照片和日志。
 *
 * C++ 侧（core/feedbackmanager.cpp）通过 JNI 调 pickPhotos / sendEmail / readBase64，
 * 照片选完由 native onPhotosPicked(String[]) 回传 content:// URI 列表。
 */
public final class FeedbackHelper {
    private static final int REQ_PICK_PHOTOS = 9017;
    private static final String EMAIL = "justrock@outlook.com";
    private static final int MAX_IMAGE_BYTES = 16 * 1024 * 1024;

    // C++ 侧 QNativeInterface::QAndroidApplication::context() 给的是 Application
    // Context，不是 Activity —— 直接 (Activity) ctx 强转会失败，startActivityForResult
    // 根本走不到（这就是选图点了没反应的原因）。FuruiActivity 在 onCreate 里登记自己，
    // 这里用弱引用兜底（与 SystemUi 的做法一致）。
    private static WeakReference<Activity> sActivity = new WeakReference<>(null);

    private FeedbackHelper() {}

    public static native void onPhotosPicked(String[] uris);

    /** 由 FuruiActivity.onCreate 登记当前 Activity。 */
    public static void setActivity(Activity activity) {
        sActivity = new WeakReference<>(activity);
    }

    /** 优先用登记的 Activity；拿不到再退到传入 Context 本身。 */
    private static Activity resolveActivity(Context ctx) {
        Activity a = sActivity.get();
        if (a != null && !a.isFinishing())
            return a;
        if (ctx instanceof Activity)
            return (Activity) ctx;
        return null;
    }

    public static String deviceLabel() {
        return Build.MANUFACTURER + " " + Build.MODEL + " / Android " + Build.VERSION.RELEASE;
    }

    /** 打开系统相册（可多选），结果由 FuruiActivity.onActivityResult 转回来。 */
    public static void pickPhotos(Context ctx) {
        Intent pick = new Intent(Intent.ACTION_GET_CONTENT);
        pick.setType("image/*");
        pick.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true);
        pick.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        try {
            Activity act = resolveActivity(ctx);
            if (act != null) {
                android.util.Log.i("FeedbackHelper", "startActivityForResult 选图");
                act.startActivityForResult(
                        Intent.createChooser(pick, "选择照片（可多选）"), REQ_PICK_PHOTOS);
            } else {
                // 没有 Activity 就没有 onActivityResult，只能单开一个选图窗口（拿不回结果）
                android.util.Log.w("FeedbackHelper", "拿不到 Activity，退化为单次选图");
                pick.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
                ctx.startActivity(Intent.createChooser(pick, "选择照片"));
            }
        } catch (Exception e) {
            android.util.Log.e("FeedbackHelper", "选图 Intent 失败", e);
            Toast.makeText(ctx, "无法打开相册", Toast.LENGTH_SHORT).show();
        }
    }

    /** 只处理我们自己的请求码，别抢 Qt / 其它模块的 onActivityResult。 */
    public static void onActivityResult(int requestCode, int resultCode, Intent data) {
        if (requestCode != REQ_PICK_PHOTOS || resultCode != Activity.RESULT_OK || data == null)
            return;
        ArrayList<String> uris = new ArrayList<String>();
        ClipData clip = data.getClipData();
        if (clip != null) {
            for (int i = 0; i < clip.getItemCount(); i++) {
                Uri uri = clip.getItemAt(i).getUri();
                if (uri != null)
                    uris.add(uri.toString());
            }
        } else if (data.getData() != null) {
            uris.add(data.getData().toString());
        }
        onPhotosPicked(uris.toArray(new String[0]));
    }

    /**
     * 把 content:// 图片读成 Base64 交给 C++（C++ 侧写进 AppDataLocation/feedback）。
     * 直接传 InputStream 给 JNI 太绕，Base64 只有一次内存拷贝且不会碰 JNI 数组类型。
     */
    public static String readBase64(Context ctx, String uriText) {
        InputStream in = null;
        try {
            in = ctx.getContentResolver().openInputStream(Uri.parse(uriText));
            if (in == null)
                return null;
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            byte[] buf = new byte[8192];
            int total = 0, n;
            while ((n = in.read(buf)) != -1) {
                total += n;
                // 单张图上限 16MB：超出基本是误选的原图，硬塞进邮件只会失败
                if (total > MAX_IMAGE_BYTES)
                    return null;
                out.write(buf, 0, n);
            }
            return Base64.encodeToString(out.toByteArray(), Base64.NO_WRAP);
        } catch (Exception e) {
            return null;
        } finally {
            if (in != null) {
                try { in.close(); } catch (Exception ignored) {}
            }
        }
    }

    /** 把正文、收件人、照片/日志附件交给系统邮件应用，返回是否找到了可用应用。 */
    public static boolean sendEmail(Context ctx, String subject, String body, String[] paths) {
        try {
            final String authority = ctx.getPackageName() + ".qtprovider";
            Intent intent = new Intent(Intent.ACTION_SEND_MULTIPLE);
            // 不设 setData(mailto:)：设了 data 就会同时按 data 过滤，很多只注册
            // <data android:scheme="mailto"/> 而不带 MIME 的邮件 App 会一个都匹配不上，
            // 结果就是「没找到邮件应用」。收件人用 EXTRA_EMAIL 传，这是邮件 App 的标准入口。
            intent.setType("message/rfc822");
            intent.putExtra(Intent.EXTRA_EMAIL, new String[]{EMAIL});
            intent.putExtra(Intent.EXTRA_SUBJECT, subject);
            intent.putExtra(Intent.EXTRA_TEXT, body);

            ArrayList<Uri> attachments = new ArrayList<Uri>();
            if (paths != null) {
                for (String path : paths) {
                    if (path == null)
                        continue;
                    File file = new File(path);
                    if (!file.exists() || file.length() == 0)
                        continue;
                    attachments.add(FileProvider.getUriForFile(ctx, authority, file));
                }
            }
            if (!attachments.isEmpty())
                intent.putParcelableArrayListExtra(Intent.EXTRA_STREAM, attachments);
            intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);

            // MIME 逐级放宽：Gmail 认 message/rfc822，国内邮箱多认 text/plain，
            // 都不认就退到 */*（附件混着 jpg 与 txt，单一 MIME 本来就不精确）
            if (intent.resolveActivity(ctx.getPackageManager()) == null)
                intent.setType("text/plain");
            if (intent.resolveActivity(ctx.getPackageManager()) == null)
                intent.setType("*/*");
            if (intent.resolveActivity(ctx.getPackageManager()) == null)
                return false;

            Intent chooser = Intent.createChooser(intent, "选择邮件应用");
            Activity act = resolveActivity(ctx);
            if (act != null) {
                act.startActivity(chooser);
            } else {
                chooser.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
                ctx.startActivity(chooser);
            }
            return true;
        } catch (Exception e) {
            android.util.Log.e("FeedbackHelper", "发邮件 Intent 失败", e);
            return false;
        }
    }
}
