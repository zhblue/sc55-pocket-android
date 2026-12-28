package com.sc55.pocket;

import android.content.ContentResolver;
import android.content.Context;
import android.database.Cursor;
import android.net.Uri;
import android.provider.OpenableColumns;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.Locale;

/** 把系统文件选择器返回的 content:// Uri 复制到应用私有目录（API 19+ 通用）。 */
final class FileImporter {
    private FileImporter() {}

    static boolean copyToDir(Context ctx, Uri uri, File dir) {
        ContentResolver cr = ctx.getContentResolver();
        String name = null;
        try (Cursor c = cr.query(uri, new String[]{OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst()) {
                int idx = c.getColumnIndex(OpenableColumns.DISPLAY_NAME);
                if (idx >= 0) name = c.getString(idx);
            }
        } catch (Exception ignored) {}
        if (name == null || name.trim().isEmpty()) {
            String last = uri.getLastPathSegment();
            name = last != null ? last.substring(last.lastIndexOf('/') + 1) : "import.bin";
        }
        name = name.replace('/', '_').replace('\\', '_');
        String lower = name.toLowerCase(Locale.ROOT);
        if ("midi".equals(dir.getName()) && !lower.endsWith(".mid") && !lower.endsWith(".kar")) return false;
        File out = new File(dir, name);
        try (InputStream in = cr.openInputStream(uri);
             OutputStream os = new FileOutputStream(out)) {
            if (in == null) return false;
            byte[] buf = new byte[16384];
            int n;
            while ((n = in.read(buf)) > 0) os.write(buf, 0, n);
            return true;
        } catch (IOException e) {
            android.util.Log.w("SC55Pocket", "copy failed " + name, e);
            return false;
        }
    }
}
