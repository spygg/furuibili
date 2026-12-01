// 福瑞哔哩 - 更新包「复制到下载目录」辅助
//
// 为什么需要它：车机（比亚迪 DiLink 等）常禁止应用直接拉起系统安装器，只允许在
// 系统文件管理器里点 APK 安装；而更新包下载在应用私有目录 files/update/，文件管理器
// 根本看不见。这里把它复制到公共「下载」目录。
//
// targetSdk 34 + Android 10+ 分区存储：不能直写 /sdcard/Download，必须经
// MediaStore.Downloads 插入；Android 9 及以下走传统 File 拷贝。
//
// 移植自洛雪音乐 reference/free_music_hunyuan 的 UpdateInstaller（同一套逻辑，
// 换成 cn.furui.bilibili 包名，Activity 入参放宽为 Context —— MediaStore 只需要
// ContentResolver，用 Context 就能调，省掉 QtNative.activity() 的依赖）。
package cn.furui.bilibili;

import android.content.ContentResolver;
import android.content.ContentUris;
import android.content.ContentValues;
import android.content.Context;
import android.database.Cursor;
import android.net.Uri;
import android.os.Build;
import android.os.Environment;
import android.provider.MediaStore;
import android.util.Log;

import java.io.File;
import java.io.FileInputStream;
import java.io.InputStream;
import java.io.OutputStream;

public final class UpdateInstaller {
    private static final String TAG = "FuruiUpdate";

    private UpdateInstaller() {}

    private static String baseName(String displayName) {
        int dot = displayName.lastIndexOf('.');
        return dot > 0 ? displayName.substring(0, dot) : displayName;
    }

    /**
     * 判断下载目录里的某个文件名是否属于 displayName 这个更新包（含系统生成的
     * "xxx (1).apk" / "xxx (2).apk" 历史副本）。只认「同名」或「主干+空格+(数字)+.apk」，
     * 避免误删用户自己放的其他文件、或别的更新包。
     */
    private static boolean isSameUpdate(String name, String displayName) {
        if (name == null) return false;
        if (name.equals(displayName)) return true;
        String base = baseName(displayName);
        if (!name.startsWith(base + " (") || !name.endsWith(".apk")) return false;
        String mid = name.substring(base.length() + 2, name.length() - 4);
        if (mid.length() == 0) return false;
        for (int i = 0; i < mid.length(); ++i)
            if (!Character.isDigit(mid.charAt(i))) return false;
        return true;
    }

    /**
     * 删除下载目录里同名的旧更新包（含 (1)(2) 历史副本），保证覆盖而非累积。
     * 文件名带版本号，同名即同一版本，覆盖是正确语义。幂等，失败不阻断本次复制。
     */
    private static void removeSameNamed(ContentResolver resolver, String displayName) {
        try {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
                // 分区存储：MediaStore 里删记录即删文件。先按前缀查，再在 Java 侧
                // 用 isSameUpdate 精确筛 —— DISPLAY_NAME 精确匹配清不掉 (1)(2) 残留。
                String base = baseName(displayName);
                String sel = MediaStore.Downloads.DISPLAY_NAME + " LIKE ?";
                Cursor c = resolver.query(MediaStore.Downloads.EXTERNAL_CONTENT_URI,
                        new String[]{MediaStore.Downloads._ID, MediaStore.Downloads.DISPLAY_NAME},
                        sel, new String[]{base + "%"}, null);
                if (c != null) {
                    try {
                        int idCol = c.getColumnIndexOrThrow(MediaStore.Downloads._ID);
                        int nameCol = c.getColumnIndexOrThrow(MediaStore.Downloads.DISPLAY_NAME);
                        while (c.moveToNext()) {
                            String name = c.getString(nameCol);
                            if (!isSameUpdate(name, displayName)) continue;
                            long id = c.getLong(idCol);
                            try {
                                resolver.delete(ContentUris.withAppendedId(
                                        MediaStore.Downloads.EXTERNAL_CONTENT_URI, id), null, null);
                            } catch (Throwable ignored) {}
                        }
                    } finally {
                        c.close();
                    }
                }
            } else {
                // Android 9-：公共 Download 可直写，删掉同名文件及 (1)(2) 副本，
                // 并清掉 MediaStore.Files 里指向这些路径的旧记录。
                File dir = Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DOWNLOADS);
                if (dir == null) return;
                File[] files = dir.listFiles();
                if (files != null) {
                    for (File f : files)
                        if (isSameUpdate(f.getName(), displayName)) {
                            //noinspection ResultOfMethodCallIgnored
                            f.delete();
                        }
                }
                String base = baseName(displayName);
                String sel = MediaStore.MediaColumns.DATA + " LIKE ?";
                Cursor c = resolver.query(MediaStore.Files.getContentUri("external"),
                        new String[]{MediaStore.MediaColumns._ID, MediaStore.MediaColumns.DATA},
                        sel, new String[]{"%" + base + "%"}, null);
                if (c != null) {
                    try {
                        int idCol = c.getColumnIndexOrThrow(MediaStore.MediaColumns._ID);
                        int dataCol = c.getColumnIndexOrThrow(MediaStore.MediaColumns.DATA);
                        while (c.moveToNext()) {
                            String data = c.getString(dataCol);
                            if (data == null || !isSameUpdate(new File(data).getName(), displayName)) continue;
                            long id = c.getLong(idCol);
                            try {
                                resolver.delete(ContentUris.withAppendedId(
                                        MediaStore.Files.getContentUri("external"), id), null, null);
                            } catch (Throwable ignored) {}
                        }
                    } finally {
                        c.close();
                    }
                }
            }
        } catch (Throwable t) {
            Log.w(TAG, "removeSameNamed failed (non-fatal)", t);
        }
    }

    /** 回读 MediaStore 里该 URI 的实际 DISPLAY_NAME（可能被系统自动加了序号）。 */
    private static String queryDisplayName(ContentResolver resolver, Uri uri) {
        Cursor c = null;
        try {
            c = resolver.query(uri, new String[]{MediaStore.MediaColumns.DISPLAY_NAME},
                               null, null, null);
            if (c != null && c.moveToFirst()) {
                int col = c.getColumnIndexOrThrow(MediaStore.MediaColumns.DISPLAY_NAME);
                return c.getString(col);
            }
        } catch (Throwable ignored) {
        } finally {
            if (c != null) c.close();
        }
        return null;
    }

    /**
     * 把应用私有目录里的更新包复制到公共「下载」目录，返回文件展示名（空串＝失败）。
     *
     * 安全覆盖：先用临时名写入，写成功后才删旧包并改名。这样写入失败（磁盘满/权限）
     * 时旧的同名包仍完好，用户不会失去可安装的那一版。
     */
    public static String copyToDownloads(Context context, String apkPath, String displayName) {
        if (context == null || apkPath == null || displayName == null) return "";
        File src = new File(apkPath);
        if (!src.exists() || !src.isFile()) return "";
        try {
            ContentResolver resolver = context.getContentResolver();
            final String tmpName = ".furui_" + System.currentTimeMillis() + ".part";
            Uri target;
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
                // Android 10+：分区存储，用 MediaStore 写公共 Download，无需存储权限
                ContentValues v = new ContentValues();
                v.put(MediaStore.Downloads.DISPLAY_NAME, tmpName);
                v.put(MediaStore.Downloads.MIME_TYPE, "application/vnd.android.package-archive");
                v.put(MediaStore.Downloads.RELATIVE_PATH, Environment.DIRECTORY_DOWNLOADS);
                v.put(MediaStore.Downloads.IS_PENDING, 1);
                target = resolver.insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, v);
                if (target == null) {
                    Log.w(TAG, "copyToDownloads: MediaStore insert returned null");
                    return "";
                }
            } else {
                // Android 9 及以下：分区存储未启用，直接写公共 Download
                File dir = Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DOWNLOADS);
                if (dir == null) return "";
                //noinspection ResultOfMethodCallIgnored
                dir.mkdirs();
                File dest = new File(dir, tmpName);
                ContentValues v = new ContentValues();
                v.put(MediaStore.MediaColumns.DISPLAY_NAME, tmpName);
                v.put(MediaStore.MediaColumns.MIME_TYPE, "application/vnd.android.package-archive");
                v.put(MediaStore.MediaColumns.DATA, dest.getAbsolutePath());
                target = resolver.insert(MediaStore.Files.getContentUri("external"), v);
                if (target == null) return "";
            }

            boolean copied = false;
            InputStream in = null;
            OutputStream out = null;
            try {
                in = new FileInputStream(src);
                out = resolver.openOutputStream(target);
                if (out == null) {
                    Log.w(TAG, "copyToDownloads: openOutputStream returned null");
                } else {
                    byte[] buf = new byte[256 * 1024];
                    int n;
                    while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
                    copied = true;
                }
            } catch (Throwable writeErr) {
                Log.w(TAG, "copyToDownloads write failed", writeErr);
            } finally {
                // 必须先关闭输出流再复位 IS_PENDING / 删除回滚，否则 MediaStore 可能
                // 仍持有未 flush 的句柄，出现空文件或删不掉。
                if (out != null) try { out.close(); } catch (Throwable ignored) {}
                if (in != null) try { in.close(); } catch (Throwable ignored) {}
            }
            // 任何失败路径（含 out==null）都走这里回滚，不残留 IS_PENDING=1 幽灵记录
            if (!copied) {
                try { resolver.delete(target, null, null); } catch (Throwable ignored) {}
                return "";
            }

            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
                ContentValues done = new ContentValues();
                done.put(MediaStore.Downloads.IS_PENDING, 0);
                // 复位失败（部分车机 ROM）：文件停在 pending 对文件管理器不可见，
                // 视为失败并删除，让上层如实提示，而不是报成功却找不到文件。
                if (resolver.update(target, done, null, null) == 0) {
                    Log.w(TAG, "copyToDownloads: reset IS_PENDING failed");
                    try { resolver.delete(target, null, null); } catch (Throwable ignored) {}
                    return "";
                }
                // 旧同名包（含历史 (1)(2) 副本）现在才删：新包已写成功，不会丢包
                removeSameNamed(resolver, displayName);
                ContentValues rename = new ContentValues();
                rename.put(MediaStore.Downloads.DISPLAY_NAME, displayName);
                if (resolver.update(target, rename, null, null) == 0) {
                    // 改名失败的极端情况：文件仍在下载目录，只是叫临时名。
                    // 回读真实名字返回，用户仍能在文件管理器里找到并安装。
                    String tmpActual = queryDisplayName(resolver, target);
                    Log.w(TAG, "copyToDownloads: rename failed, keep tmp name " + tmpActual);
                    return tmpActual != null ? tmpActual : "";
                }
                String actual = queryDisplayName(resolver, target);
                Log.i(TAG, "copyToDownloads ok: " + (actual != null ? actual : displayName));
                return actual != null ? actual : displayName;
            }

            // Android 9-：先把新包从临时名改为正式名，再同步 MediaStore.Files 记录
            File dir = Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DOWNLOADS);
            File dest = dir != null ? new File(dir, displayName) : null;
            File tmp = dir != null ? new File(dir, tmpName) : null;
            if (dest == null || tmp == null || !tmp.exists()) {
                Log.w(TAG, "copyToDownloads: tmp file missing");
                try { resolver.delete(target, null, null); } catch (Throwable ignored) {}
                return "";
            }
            removeSameNamed(resolver, displayName);
            if (!tmp.renameTo(dest)) {
                Log.w(TAG, "copyToDownloads: rename tmp failed");
                try { resolver.delete(target, null, null); } catch (Throwable ignored) {}
                return "";
            }
            try {
                ContentValues fix = new ContentValues();
                fix.put(MediaStore.MediaColumns.DISPLAY_NAME, displayName);
                fix.put(MediaStore.MediaColumns.DATA, dest.getAbsolutePath());
                resolver.update(target, fix, null, null);
            } catch (Throwable ignored) {}
            Log.i(TAG, "copyToDownloads ok: " + displayName + " -> " + dest.getAbsolutePath());
            return displayName;
        } catch (Throwable t) {
            Log.w(TAG, "copyToDownloads failed", t);
            return "";
        }
    }
}
