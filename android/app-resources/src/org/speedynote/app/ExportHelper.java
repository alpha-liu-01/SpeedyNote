package org.speedynote.app;

import android.app.Activity;
import android.content.ContentResolver;
import android.content.Intent;
import android.net.Uri;
import android.provider.DocumentsContract;
import android.util.Log;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.OutputStream;

/** Save finished exports with the Storage Access Framework. No lasting storage permission. */
public final class ExportHelper {
    private static final int REQUEST_SAVE = 9003;
    private static final String TAG = "ExportHelper";
    private static ExportHelper pending; // Android UI thread only, across activity recreation

    private final String[] paths;
    private final String mime;

    private ExportHelper(String[] paths, String mime) {
        this.paths = paths;
        this.mime = mime;
    }

    private static native void onSaved(int count);

    public static boolean save(Activity activity, String[] paths, String mime) {
        if (activity == null || paths == null || paths.length == 0) {
            return false;
        }
        activity.runOnUiThread(() -> {
            try {
                Intent pick;
                if (paths.length == 1) {
                    pick = new Intent(Intent.ACTION_CREATE_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE);
                    pick.setType(mime);
                    pick.putExtra(Intent.EXTRA_TITLE, new File(paths[0]).getName());
                } else {
                    pick = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
                }
                pending = new ExportHelper(paths, mime);
                activity.startActivityForResult(pick, REQUEST_SAVE);
            } catch (RuntimeException e) {
                pending = null;
                Log.w(TAG, "Cannot open the save picker", e);
                onSaved(0);
            }
        });
        return true;
    }

    static boolean handleActivityResult(Activity activity, int request, int result, Intent data) {
        if (request != REQUEST_SAVE) {
            return false;
        }
        final ExportHelper job = pending;
        pending = null;
        if (job == null) {
            return true; // Android restarted the process while the picker was open
        }
        final Uri destination = data == null ? null : data.getData();
        if (result == Activity.RESULT_CANCELED) {
            onSaved(-1);
        } else if (result != Activity.RESULT_OK || destination == null
                   || !ContentResolver.SCHEME_CONTENT.equals(destination.getScheme())) {
            onSaved(0);
        } else {
            final ContentResolver resolver = activity.getContentResolver();
            new Thread(() -> onSaved(job.copy(resolver, destination)), "Save exports").start();
        }
        return true;
    }

    // A provider may be on a network drive. Use one bounded buffer even for large PDFs.
    private int copy(ContentResolver resolver, Uri destination) {
        int saved = 0;
        final byte[] buffer = new byte[64 * 1024];
        for (String path : paths) {
            Uri created = null;
            try (FileInputStream source = new FileInputStream(path)) {
                Uri target = destination;
                if (paths.length > 1) {
                    final Uri folder = DocumentsContract.buildDocumentUriUsingTree(
                        destination, DocumentsContract.getTreeDocumentId(destination));
                    // Create a new child. The provider resolves name collisions.
                    created = DocumentsContract.createDocument(resolver, folder, mime, new File(path).getName());
                    if (created == null) {
                        throw new IOException("Cannot create a document");
                    }
                    target = created;
                }
                try (OutputStream output = resolver.openOutputStream(target, "w")) {
                    if (output == null) {
                        throw new IOException("Cannot write to the destination");
                    }
                    int n;
                    while ((n = source.read(buffer)) != -1) {
                        output.write(buffer, 0, n);
                    }
                }
                ++saved;
            } catch (IOException | RuntimeException e) {
                Log.w(TAG, "Cannot save an export", e);
                // Only remove children we created ourselves, never a URI from another app.
                if (created != null) {
                    try {
                        DocumentsContract.deleteDocument(resolver, created);
                    } catch (IOException | RuntimeException ignored) {
                        Log.w(TAG, "Cannot remove the incomplete document");
                    }
                }
            }
        }
        return saved;
    }
}
