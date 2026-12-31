package cn.furui.bilibili;

import android.app.Activity;
import android.content.ClipData;
import android.content.Context;
import android.content.Intent;
import android.net.Uri;
import android.os.Build;
import android.widget.Toast;

import androidx.core.content.FileProvider;

import java.io.File;
import java.io.FileOutputStream;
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
 * C++ 侧（core/feedbackmanager.cpp）通过 JNI 调 pickPhotos / sendEmail，
 * 照片在 Java 后台线程流式复制到应用目录后，由 native onPhotosPicked(String[]) 回传本地路径。
 */
public final class FeedbackHelper {
    private static final int REQ_PICK_PHOTOS = 9017;
    private static final String EMAIL = "justrock@outlook.com";
    private static final int MAX_IMAGE_BYTES = 16 * 1024 * 1024;
    private static volatile String sFeedbackDir = null;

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
        if (a != null && !a.isFinishing() && !a.isDestroyed())
            return a;
        if (ctx instanceof Activity) {
            Activity fromCtx = (Activity) ctx;
            if (!fromCtx.isFinishing() && !fromCtx.isDestroyed())
                return fromCtx;
        }
        return null;
    }

    public static String deviceLabel() {
        return Build.MANUFACTURER + " " + Build.MODEL + " / Android " + Build.VERSION.RELEASE;
    }

    /** 打开系统相册（可多选），结果由 FuruiActivity.onActivityResult 转回来。 */
    public static void pickPhotos(Context ctx, String feedbackDir) {
        if (ctx == null)
            return;
        sFeedbackDir = feedbackDir;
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
        Activity act = sActivity.get();
        if (act == null)
            return;
        copyPhotosAsync(act.getApplicationContext(), uris.toArray(new String[0]), sFeedbackDir);
    }

    /**
     * 在后台线程把 content:// 原图按 8KB 块流式写进应用 feedback 目录，完成后回传本地路径。
     * 避免整张图在 Java byte[]、Base64、QString 之间多次复制导致的数百 MB 内存峰值。
     */
    private static void copyPhotosAsync(final Context ctx, final String[] uris, final String destDir) {
        final String dirPath = (destDir != null && destDir.length() > 0)
                ? destDir : new File(ctx.getFilesDir(), "feedback").getAbsolutePath();
        new Thread(new Runnable() {
            @Override
            public void run() {
                File dir = new File(dirPath);
                dir.mkdirs();
                ArrayList<String> copied = new ArrayList<String>();
                for (String u : uris) {
                    String path = copyOnePhoto(ctx, u, dir);
                    if (path != null)
                        copied.add(path);
                }
                try {
                    onPhotosPicked(copied.toArray(new String[0]));
                } catch (Throwable t) {
                    android.util.Log.w("FeedbackHelper", "native onPhotosPicked failed", t);
                }
            }
        }, "feedback-photo-copy").start();
    }

    private static String copyOnePhoto(Context ctx, String uriText, File dir) {
        File tmp = null;
        InputStream in = null;
        FileOutputStream out = null;
        try {
            in = ctx.getContentResolver().openInputStream(Uri.parse(uriText));
            if (in == null)
                return null;
            String ext = "jpg";
            byte[] head = new byte[12];
            int headLen = 0, n;
            while (headLen < head.length) {
                n = in.read(head, headLen, head.length - headLen);
                if (n < 0) break;
                headLen += n;
            }
            if (headLen >= 8 && (head[0] & 0xFF) == 0x89 && head[1] == 'P' && head[2] == 'N' && head[3] == 'G') {
                ext = "png";
            } else if (headLen >= 6 && head[0] == 'G' && head[1] == 'I' && head[2] == 'F') {
                ext = "gif";
            } else if (headLen >= 2 && head[0] == 'B' && head[1] == 'M') {
                ext = "bmp";
            } else if (headLen >= 12 && head[0] == 'R' && head[1] == 'I' && head[2] == 'F' && head[3] == 'F'
                    && head[8] == 'W' && head[9] == 'E' && head[10] == 'B' && head[11] == 'P') {
                ext = "webp";
            }

            String base = "photo-" + System.currentTimeMillis() + "-" + System.nanoTime();
            tmp = new File(dir, base + ".part");
            File dst = new File(dir, base + "." + ext);
            out = new FileOutputStream(tmp);
            int total = headLen;
            if (headLen > 0)
                out.write(head, 0, headLen);
            byte[] buf = new byte[8192];
            while ((n = in.read(buf)) != -1) {
                if (n <= 0)
                    continue;
                total += n;
                if (total > MAX_IMAGE_BYTES) {
                    out.close();
                    out = null;
                    tmp.delete();
                    return null;
                }
                out.write(buf, 0, n);
            }
            out.close();
            out = null;
            in.close();
            in = null;
            if (!tmp.renameTo(dst)) {
                tmp.delete();
                return null;
            }
            return dst.getAbsolutePath();
        } catch (Exception e) {
            return null;
        } finally {
            if (in != null) { try { in.close(); } catch (Exception ignored) {} }
            if (out != null) { try { out.close(); } catch (Exception ignored) {} }
            if (tmp != null && tmp.exists()) { try { tmp.delete(); } catch (Exception ignored) {} }
        }
    }

    /** 把正文、收件人、照片/日志附件交给系统邮件应用，返回是否找到了可用应用。 */
    public static boolean sendEmail(Context ctx, String subject, String body, String[] paths) {
        if (ctx == null)
            return false;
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
                    try {
                        attachments.add(FileProvider.getUriForFile(ctx, authority, file));
                    } catch (Exception e) {
                        // 单个附件不在 FileProvider 根目录内时跳过它，不拖垮整封邮件
                        android.util.Log.w("FeedbackHelper", "跳过无法共享的附件: " + path, e);
                    }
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
            chooser.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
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
