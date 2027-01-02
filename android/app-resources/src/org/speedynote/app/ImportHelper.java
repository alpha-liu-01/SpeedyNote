package org.speedynote.app;

import android.app.Activity;
import android.content.ContentResolver;
import android.content.Context;
import android.content.Intent;
import android.net.Uri;
import android.util.Log;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import android.content.ClipData;

/**
 * Helper class for picking and importing .snbx package files on Android.
 * 
 * This class handles the Storage Access Framework (SAF) properly by:
 * 1. Opening the file picker for .snbx files
 * 2. Copying the file to local storage while the temporary permission is valid
 * 3. Returning the local file path to C++
 * 
 * Part of the Share/Import feature (Phase 2).
 * 
 * Similar pattern to PdfFileHelper, but for notebook packages.
 */
public class ImportHelper {
    private static final String TAG = "ImportHelper";
    private static final int REQUEST_CODE_PICK_SNBX = 9002;
    
    private static Activity sActivity;
    private static String sPendingDestDir;
    private static String sPendingSuffixes = "";
    
    // Native callbacks to C++
    private static native void onPackageFilesPicked(String[] localPaths);
    private static native void onPackagePickCancelled();
    private static native void onCopying();
    
    /**
     * Opens the system file picker to select one or more .snbx packages.
     * Called from C++ via JNI.
     * 
     * @param activity The current Activity
     * @param destDir Directory to copy the .snbx file(s) to (for extraction)
     * @param suffixes Other files than packages: what their names may end in, without the dot and with
     *                 blanks between. Those that end in something else are reported, but not copied.
     */
    public static void pickPackageFile(Activity activity, String destDir, String suffixes) {
        sActivity = activity;
        sPendingDestDir = destDir;
        sPendingSuffixes = suffixes;
        
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        
        // Accept any file type since .snbx is a custom extension
        // Android doesn't have a registered MIME type for .snbx
        intent.setType("*/*");
        
        // Enable multi-file selection (Phase 3: Batch Import)
        intent.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true);
        
        // These flags grant read permission that persists until the Activity result is processed
        intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        
        Log.d(TAG, "Opening file picker for .snbx packages (multi-select), destDir=" + destDir);
        activity.startActivityForResult(intent, REQUEST_CODE_PICK_SNBX);
    }
    
    /**
     * Called from SpeedyNoteActivity's onActivityResult.
     * Must be called from the UI thread.
     * 
     * Handles both single-file and multi-file selection results.
     * 
     * @return true if this was our request and we handled it, false otherwise
     */
    public static boolean handleActivityResult(int requestCode, int resultCode, Intent data) {
        if (requestCode != REQUEST_CODE_PICK_SNBX) {
            return false; // Not our request
        }
        
        final Context context = sActivity;
        final String destDir = sPendingDestDir;
        final String suffixes = sPendingSuffixes;
        sActivity = null;
        sPendingDestDir = null;
        sPendingSuffixes = "";
        
        final ArrayList<Uri> uris = new ArrayList<>();
        if (resultCode == Activity.RESULT_OK && data != null) {
            final ClipData several = data.getClipData();
            for (int i = 0; several != null && i < several.getItemCount(); i++) {
                if (several.getItemAt(i).getUri() != null) {
                    uris.add(several.getItemAt(i).getUri());
                }
            }
            if (several == null && data.getData() != null) {
                uris.add(data.getData());
            }
        }
        if (context == null) {
            for (Uri uri : uris) {
                SpeedyNoteActivity.keepPicked(uri);
            }
            return true;
        }
        if (uris.isEmpty()) {
            onPackagePickCancelled();
            return true;
        }
        
        // Now, while they may be read. Not here: they may come from a server.
        onCopying();
        new Thread(() -> {
            final ArrayList<String> paths = new ArrayList<>();
            for (Uri uri : uris) {
                final String name = PdfFileHelper.nameOf(context, uri);
                if (!suffixes.isEmpty()) {
                    final String other = name == null ? "?" : name;
                    final String end = other.substring(other.lastIndexOf('.') + 1).toLowerCase(java.util.Locale.ROOT);
                    final boolean fits = java.util.Arrays.asList(suffixes.split(" ")).contains(end);
                    final String path = fits ? copyUriToLocal(context, uri, destDir, "." + end) : null;
                    paths.add(path != null ? path : new File(destDir, other).getPath());
                    continue;
                }
                if (name == null || !name.toLowerCase(java.util.Locale.ROOT).endsWith(".snbx")) {
                    Log.w(TAG, "Not a notebook: " + name);
                    continue;
                }
                final String path = copyUriToLocal(context, uri, destDir);
                if (path != null) {
                    paths.add(path);
                }
            }
            if (paths.isEmpty()) {
                onPackagePickCancelled();
            } else {
                onPackageFilesPicked(paths.toArray(new String[0]));
            }
        }, "copy").start();
        return true;
    }
    
    /**
     * Copies a content:// URI to local storage.
     * This MUST be called while the SAF permission is still valid.
     */
    static String copyUriToLocal(Context context, Uri uri, String destDir) {
        return copyUriToLocal(context, uri, destDir, ".snbx");
    }

    /** @param suffix What its name ends in there, in any case, with the dot */
    private static String copyUriToLocal(Context context, Uri uri, String destDir, String suffix) {
        if (context == null || uri == null || destDir == null) {
            return null;
        }
        
        // Get the original filename
        String filename = PdfFileHelper.nameOf(context, uri);
        if (filename == null || filename.isEmpty()) {
            filename = "imported_" + System.currentTimeMillis() + suffix;
        }
        
        // Ensure it ends with that
        if (!filename.toLowerCase(java.util.Locale.ROOT).endsWith(suffix)) {
            filename = filename + suffix;
        }
        
        // Ensure destination directory exists
        File destDirFile = new File(destDir);
        if (!destDirFile.exists()) {
            if (!destDirFile.mkdirs()) {
                Log.e(TAG, "Failed to create destination directory: " + destDir);
                return null;
            }
        }
        
        // Generate unique filename if needed
        File destFile = new File(destDir, filename);
        if (destFile.exists()) {
            String baseName = filename.substring(0, filename.length() - suffix.length());
            int counter = 1;
            while (destFile.exists()) {
                filename = baseName + "_" + counter + suffix;
                destFile = new File(destDir, filename);
                counter++;
                
                // Safety limit
                if (counter > 1000) {
                    Log.e(TAG, "Too many duplicate filenames");
                    return null;
                }
            }
            Log.d(TAG, "Using unique filename: " + filename);
        }
        
        // Copy the file
        ContentResolver resolver = context.getContentResolver();
        InputStream inputStream = null;
        OutputStream outputStream = null;
        
        try {
            inputStream = resolver.openInputStream(uri);
            if (inputStream == null) {
                Log.e(TAG, "Failed to open input stream");
                return null;
            }
            
            outputStream = new FileOutputStream(destFile);
            
            byte[] buffer = new byte[65536]; // 64KB buffer
            int bytesRead;
            long totalBytes = 0;
            
            while ((bytesRead = inputStream.read(buffer)) != -1) {
                outputStream.write(buffer, 0, bytesRead);
                totalBytes += bytesRead;
            }
            
            Log.d(TAG, "Copied " + totalBytes + " bytes to " + destFile.getAbsolutePath());
            return destFile.getAbsolutePath();
            
        } catch (Exception e) {
            Log.e(TAG, "Error copying file: " + e.getMessage());
            e.printStackTrace();
            // Clean up partial file
            if (destFile.exists()) {
                destFile.delete();
            }
            return null;
        } finally {
            try {
                if (inputStream != null) inputStream.close();
                if (outputStream != null) outputStream.close();
            } catch (Exception e) {
                // Ignore close errors
            }
        }
    }
}
