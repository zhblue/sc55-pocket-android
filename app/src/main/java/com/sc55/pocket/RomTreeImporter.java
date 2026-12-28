package com.sc55.pocket;

import android.annotation.TargetApi;
import android.content.ContentResolver;
import android.content.Context;
import android.database.Cursor;
import android.net.Uri;
import android.os.Build;
import android.provider.DocumentsContract;

import java.io.File;

/**
 * SAF 文件夹树导入（ACTION_OPEN_DOCUMENT_TREE / buildDocumentUriUsingTree 为 API 21+）。
 * 单独放在一个类里，Android 4.4 上不会加载本类，避免触发高版本 API 解析。
 */
@TargetApi(Build.VERSION_CODES.LOLLIPOP)
final class RomTreeImporter {
    private RomTreeImporter() {}

    static int importTree(Context ctx, Uri treeUri, File romDir) {
        ContentResolver cr = ctx.getContentResolver();
        Uri docUri = DocumentsContract.buildDocumentUriUsingTree(treeUri,
                DocumentsContract.getTreeDocumentId(treeUri));
        return walk(ctx, cr, docUri, romDir, 0);
    }

    private static int walk(Context ctx, ContentResolver cr, Uri dirUri, File romDir, int depth) {
        if (depth > 4) return 0;
        int count = 0;
        Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(dirUri,
                DocumentsContract.getDocumentId(dirUri));
        try (Cursor c = cr.query(children, new String[]{
                DocumentsContract.Document.COLUMN_DOCUMENT_ID,
                DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                DocumentsContract.Document.COLUMN_MIME_TYPE,
                DocumentsContract.Document.COLUMN_SIZE}, null, null, null)) {
            if (c == null) return 0;
            while (c.moveToNext()) {
                String id = c.getString(0);
                String name = c.getString(1);
                String mime = c.getString(2);
                long size = c.getLong(3);
                if (name == null) continue;
                Uri child = DocumentsContract.buildDocumentUriUsingTree(dirUri, id);
                if (DocumentsContract.Document.MIME_TYPE_DIR.equals(mime)) {
                    count += walk(ctx, cr, child, romDir, depth + 1);
                } else if (size > 0 && size <= 4L * 1024 * 1024) {
                    // 引擎按 SHA-256 内容哈希识别 5 个 ROM，不依赖文件名
                    if (FileImporter.copyToDir(ctx, child, romDir)) count++;
                }
            }
        } catch (Exception e) {
            android.util.Log.w("SC55Pocket", "tree scan failed", e);
        }
        return count;
    }
}
