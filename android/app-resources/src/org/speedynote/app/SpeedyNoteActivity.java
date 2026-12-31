package org.speedynote.app;

import android.app.UiModeManager;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.ActivityInfo;
import android.content.res.Configuration;
import android.graphics.Bitmap;
import android.graphics.drawable.ColorDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.HapticFeedbackConstants;
import android.view.MotionEvent;
import android.view.PointerIcon;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsetsController;
import android.view.WindowManager;

import org.qtproject.qt.android.bindings.QtActivity;

/**
 * Custom Activity for SpeedyNote.
 * 
 * Extends QtActivity to:
 * 1. Handle Activity results from the PDF file picker (BUG-A003)
 * 2. Handle Activity results from the .snbx package importer (Phase 2)
 * 3. Enable high-rate stylus input via requestUnbufferedDispatch() (BUG-A004)
 * 4. Give the window its colour before Qt draws in it
 * 
 * This is necessary because:
 * - PDF picker: We need to process the file picker result while SAF permission is valid
 * - Package importer: Same SAF handling for .snbx files
 * - Stylus input: Android batches touch events at 60Hz by default; we want 240Hz
 * - Colour: SpeedyNote may be light or dark whatever the system is, and has styles of its own
 */
public class SpeedyNoteActivity extends QtActivity {
    private static final String TAG = "SpeedyNoteActivity";
    
    // Singleton reference for JNI calls
    private static SpeedyNoteActivity sInstance;
    
    // Stylus eraser tool detection (BUG-A008: Hardware eraser not working)
    // Qt on Android doesn't properly translate Android's TOOL_TYPE_ERASER
    // to QPointingDevice::PointerType::Eraser, so we detect it here and
    // expose it via JNI for C++ to query.
    private static volatile boolean sEraserToolActive = false;
    
    // ===== Native Touch Tracking (for gesture reliability) =====
    // Qt's touch event layer can lose track of touch points after sleep/wake
    // or app switching. These values are tracked at the native Android level
    // and queried via JNI when Qt's touch count seems wrong.
    
    /** Current number of active touch points, tracked at the native Android level. */
    private static volatile int sNativeTouchCount = 0;
    
    /** Last time any touch event was received (epoch ms), for stale detection. */
    private static volatile long sLastTouchTimestamp = 0;
    
    /** Positions of active touch points (max 2 tracked): x1, y1, x2, y2. */
    private static volatile float[] sTouchPositions = new float[4];
    
    // Cached content view for unbuffered dispatch (performance optimization)
    // Avoids calling findViewById() on every touch event at 240Hz
    private View mCachedContentView = null;
    
    @Override
    public void onCreate(android.os.Bundle savedInstanceState) {
        setTheme(R.style.SpeedyNote);  // no longer the start screen
        super.onCreate(savedInstanceState);
        sInstance = this;
        applyScreenOrientation();
        applyKeptColor();
        if (savedInstanceState == null) {
            keepGivenFile(getIntent());
        }
    }
    
    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        keepGivenFile(intent);
    }
    
    // ===== Screen orientation (PlatformServices::setScreenOrientation) =====

    // Android UI thread only. Keep the request across Activity replacement, not an old Activity.
    private static Integer sRequestedOrientation;

    public static void setScreenOrientation(int mode) {
        new Handler(Looper.getMainLooper()).post(() -> {
            sRequestedOrientation = mode == 1 ? ActivityInfo.SCREEN_ORIENTATION_FULL_SENSOR
                : mode == 2 ? ActivityInfo.SCREEN_ORIENTATION_LOCKED
                : ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED;
            if (sInstance != null) {
                sInstance.applyScreenOrientation();
            }
        });
    }

    private void applyScreenOrientation() {
        if (sRequestedOrientation == null || isFinishing() || isDestroyed() || isInMultiWindowMode()) {
            return;
        }
        // Android owns rotation, including on tablets where it may ignore the request.
        // Don't fight the system by asking again on every configuration change.
        try {
            if (getRequestedOrientation() != sRequestedOrientation) {
                setRequestedOrientation(sRequestedOrientation);
            }
        } catch (IllegalStateException | SecurityException e) {
            Log.w(TAG, "The system refused the screen orientation request", e);
        }
    }

    @Override
    public void onMultiWindowModeChanged(boolean inMultiWindowMode, Configuration config) {
        super.onMultiWindowModeChanged(inMultiWindowMode, config);
        if (!inMultiWindowMode && sInstance == this) {
            applyScreenOrientation();
        }
    }

    // ===== Another density while running: display size in the settings, DeX, a window on another display =====
    
    private int mDensity = 0;
    
    /**
     * Qt asks for the density when the display says that it has changed. The activity still has the
     * old one then, and Qt would find the new one much later, in the middle of something else.
     */
    @Override
    public void onConfigurationChanged(Configuration now) {
        if (now.densityDpi != mDensity) {
            mDensity = now.densityDpi;
            try {
                final java.lang.reflect.Method update = Class.forName("org.qtproject.qt.android.QtDisplayManager")
                    .getDeclaredMethod("updateScreenDensity", android.app.Activity.class);
                update.setAccessible(true);
                update.invoke(null, this);
            } catch (ReflectiveOperationException | RuntimeException e) {
                Log.w(TAG, "Qt can't be told about the density: " + e);
            }
        }
        super.onConfigurationChanged(now);
    }
    
    // ===== Files that other apps want to be opened here (PlatformServices::takeFiles) =====
    
    private static final java.util.ArrayDeque<Uri> sGiven = new java.util.ArrayDeque<>();
    
    private static void keepGivenFile(Intent intent) {
        // Android repeats the intent when the app is opened again from the list of recent ones
        if (intent != null && Intent.ACTION_VIEW.equals(intent.getAction()) && intent.getData() != null
            && (intent.getFlags() & Intent.FLAG_ACTIVITY_LAUNCHED_FROM_HISTORY) == 0) {
            synchronized (sGiven) {
                sGiven.add(intent.getData());
            }
        }
    }
    
    /**
     * What was picked, though SpeedyNote was ended meanwhile (the system does so when it needs the
     * memory) and nobody knows any more what it was for: then it is opened.
     */
    static void keepPicked(Uri uri) {
        if (uri != null) {
            synchronized (sGiven) {
                sGiven.add(uri);
            }
        }
    }
    
    public static boolean isGivenFile() {
        synchronized (sGiven) {
            return !sGiven.isEmpty();
        }
    }
    
    /**
     * Copies the next one, as SpeedyNote may read it only for now: a PDF to where picked ones
     * are, a notebook to a temporary place. Takes as long as that takes, so not on the UI thread.
     * @return where it is, or an empty text if that failed
     */
    public static String takeGivenFile(String pdfFolder, String temporaryFolder) {
        final SpeedyNoteActivity activity = sInstance;
        final Uri uri;
        synchronized (sGiven) {
            uri = sGiven.poll();
        }
        if (activity == null || uri == null) {
            return "";
        }
        try {
            final String name = PdfFileHelper.nameOf(activity, uri);
            final String type = activity.getContentResolver().getType(uri);
            final boolean pdf = "application/pdf".equals(type) || (name != null && name.toLowerCase(java.util.Locale.ROOT).endsWith(".pdf"));
            final String path = pdf ? PdfFileHelper.copyUriToLocal(activity, uri, pdfFolder)
                                    : ImportHelper.copyUriToLocal(activity, uri, temporaryFolder);
            return path == null ? "" : path;
        } catch (RuntimeException e) {
            Log.e(TAG, "The file can't be read: " + e.getMessage());
            return "";
        }
    }
    
    @Override
    protected void onDestroy() {
        if (sInstance == this) {
            sInstance = null;
        }
        super.onDestroy();
    }
    
    // ===== Colours (PlatformServices::setWindowColor and accent) =====
    
    private static final String LOOK = "look";
    
    private static boolean isNight(Context context) {
        return (context.getResources().getConfiguration().uiMode & Configuration.UI_MODE_NIGHT_MASK)
            == Configuration.UI_MODE_NIGHT_YES;
    }
    
    /**
     * The colour of the window as it was the last time. Not if the system has changed between
     * light and dark since: then the colour in the resources is the better guess.
     */
    private void applyKeptColor() {
        final SharedPreferences kept = getSharedPreferences(LOOK, MODE_PRIVATE);
        if (kept.contains("color") && (!kept.getBoolean("follows", true) || kept.getBoolean("night", false) == isNight(this))) {
            getWindow().setBackgroundDrawable(new ColorDrawable(kept.getInt("color", 0)));
        }
    }
    
    /** What is seen of the window where Qt hasn't drawn yet, now and at the next start. */
    public static void setWindowColor(int color, boolean dark, boolean follows) {
        final SpeedyNoteActivity activity = sInstance;
        if (activity == null) {
            return;
        }
        activity.runOnUiThread(() -> {
            activity.getWindow().setBackgroundDrawable(new ColorDrawable(color));
            activity.mDark = dark;
            activity.applyBars();
            activity.getSharedPreferences(LOOK, MODE_PRIVATE).edit()
                .putInt("color", color).putBoolean("night", dark).putBoolean("follows", follows).apply();
            if (Build.VERSION.SDK_INT >= 31) {
                // Android keeps this, too, and draws its start screen with it. AUTO: as the system.
                activity.getSystemService(UiModeManager.class).setApplicationNightMode(
                    follows ? UiModeManager.MODE_NIGHT_AUTO : dark ? UiModeManager.MODE_NIGHT_YES : UiModeManager.MODE_NIGHT_NO);
            }
        });
    }
    
    private Boolean mDark = null;
    
    /** Clock and battery, and the buttons of the lower bar, can be read on what is under them. */
    @SuppressWarnings("deprecation")
    private void applyBars() {
        if (mDark == null) {
            return;
        }
        final View decor = getWindow().getDecorView();
        if (Build.VERSION.SDK_INT >= 30) {
            final WindowInsetsController bars = decor.getWindowInsetsController();
            final int dark = WindowInsetsController.APPEARANCE_LIGHT_STATUS_BARS | WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS;
            if (bars != null) {
                bars.setSystemBarsAppearance(mDark ? 0 : dark, dark);
            }
        } else {
            final int dark = View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR | View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR;
            decor.setSystemUiVisibility(mDark ? decor.getSystemUiVisibility() & ~dark : decor.getSystemUiVisibility() | dark);
        }
        if (Build.VERSION.SDK_INT >= 29) {
            getWindow().setStatusBarContrastEnforced(false);
            getWindow().setNavigationBarContrastEnforced(false);
        }
    }
    
    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) {
            applyBars();  // Qt sets them, too, when it changes what the window covers
        }
    }
    
    // ===== The screen stays on, and a tick under the finger (PlatformServices::keepAwake, tick) =====
    
    public static void keepAwake(boolean on) {
        final SpeedyNoteActivity activity = sInstance;
        if (activity != null) {
            activity.runOnUiThread(() -> {
                if (on) {
                    activity.getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
                } else {
                    activity.getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
                }
            });
        }
    }
    
    /** Android does nothing if the user has turned it off. */
    public static void tick() {
        final SpeedyNoteActivity activity = sInstance;
        if (activity != null) {
            activity.runOnUiThread(() -> activity.getWindow().getDecorView().performHapticFeedback(HapticFeedbackConstants.LONG_PRESS));
        }
    }
    
    /** The colour that Android 12 makes from the wallpaper, or 0. */
    public static int getAccentColor() {
        final SpeedyNoteActivity activity = sInstance;
        return activity == null || Build.VERSION.SDK_INT < 31 ? 0
            : activity.getColor(android.R.color.system_accent1_600);
    }
    
    // ===== The keyboard on the screen =====
    
    /** With the UI in Qt Quick. The one with widgets needs the "adjustPan" of the manifest. */
    private static boolean sMakesRoom = false;
    
    public static void makesRoomForKeyboard() {
        final SpeedyNoteActivity activity = sInstance;
        sMakesRoom = true;
        if (activity != null) {
            activity.runOnUiThread(() -> activity.onWindowAttributesChanged(activity.getWindow().getAttributes()));
        }
    }
    
    /** Qt sets the mode of the manifest again whenever it opens the keyboard. */
    @Override
    public void onWindowAttributesChanged(WindowManager.LayoutParams params) {
        if (sMakesRoom) {
            params.softInputMode = (params.softInputMode & ~WindowManager.LayoutParams.SOFT_INPUT_MASK_ADJUST)
                | WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE;
        }
        super.onWindowAttributesChanged(params);
    }
    
    /** Puts the app in the background, as Home does. Called from C++ (AndroidServices). */
    public static void toBackground() {
        final SpeedyNoteActivity activity = sInstance;
        if (activity != null) {
            activity.runOnUiThread(() -> activity.moveTaskToBack(true));
        }
    }
    
    /**
     * What is shown where a pen hovers or a mouse is: a square picture (ARGB) with the point in its
     * middle, or null for what the system shows. Called from C++ (AndroidServices).
     */
    public static void setPointer(int[] pixels, int size) {
        final SpeedyNoteActivity activity = sInstance;
        if (activity == null) {
            return;
        }
        activity.runOnUiThread(() -> {
            PointerView view = activity.mPointerView;
            if (view == null) {
                view = activity.mPointerView = new PointerView(activity);
            }
            if (view.getParent() == null) {
                activity.addContentView(view, new ViewGroup.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
            }
            view.mIcon = pixels == null ? null : PointerIcon.create(
                Bitmap.createBitmap(pixels, size, size, Bitmap.Config.ARGB_8888), size / 2f, size / 2f);
        });
    }
    
    private PointerView mPointerView = null;
    
    /**
     * Lies on everything and shows nothing, but says what the pointer looks like. A view
     * has to be asked for that: setPointerIcon() is only for the mouse, not for the pen.
     * It takes no input, so all of that goes to Qt's views below.
     */
    private static final class PointerView extends View {
        PointerIcon mIcon = null;
        
        PointerView(Context context) {
            super(context);
            setWillNotDraw(true);
            setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
        }
        
        @Override
        public PointerIcon onResolvePointerIcon(MotionEvent event, int pointerIndex) {
            return mIcon != null ? mIcon : super.onResolvePointerIcon(event, pointerIndex);
        }
    }
    
    /**
     * Check if the stylus eraser tool is currently active.
     * Called from C++ via JNI because Qt doesn't properly detect eraser tool type.
     * 
     * @return true if eraser tip is being used, false for pen tip or other input
     */
    public static boolean isEraserToolActive() {
        return sEraserToolActive;
    }
    
    // ===== Native Touch Query Methods (called from C++ via JNI) =====
    
    /**
     * Get the current native touch count.
     * Called from C++ to verify Qt's touch state when gestures seem unreliable.
     * 
     * @return Number of fingers currently touching the screen (0-10)
     */
    public static int getNativeTouchCount() {
        return sNativeTouchCount;
    }
    
    /**
     * Get milliseconds since last touch event.
     * Used to detect if native touch state is stale.
     * 
     * @return Time in milliseconds since last touch event
     */
    public static long getTimeSinceLastTouch() {
        return System.currentTimeMillis() - sLastTouchTimestamp;
    }
    
    /**
     * Get native touch positions (x1, y1, x2, y2).
     * Returns positions of first 2 touch points for pinch gesture verification.
     * 
     * @return float array with [x1, y1, x2, y2] in screen coordinates
     */
    public static float[] getNativeTouchPositions() {
        return sTouchPositions;
    }
    
    /**
     * Intercept all touch events for:
     * 1. Requesting unbuffered dispatch (240Hz stylus input)
     * 2. Detecting eraser tool type (BUG-A008 fix)
     * 
     * On API 31+, this tells Android to deliver touch/stylus events at the
     * hardware's native rate (e.g., 240Hz) instead of batching them at 60Hz.
     * This results in smoother, more responsive drawing.
     * 
     * Performance: All operations here are O(1) with cached values.
     * - Content view is cached (avoids findViewById at 240Hz)
     * - Eraser check uses early-exit loop
     */
    @Override
    public boolean dispatchTouchEvent(MotionEvent event) {
        noteEraser(event);
        if (turns(event)) {
            return true;
        }
        
        // ===== Track native touch count for gesture reliability =====
        // Qt's touch tracking can become corrupted after sleep/wake.
        // Track ground truth at native Android level for JNI verification.
        int action = event.getActionMasked();
        
        if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_POINTER_DOWN) {
            sNativeTouchCount = event.getPointerCount();
        } else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
            sNativeTouchCount = 0;
        } else if (action == MotionEvent.ACTION_POINTER_UP) {
            sNativeTouchCount = event.getPointerCount() - 1;
        } else if (action == MotionEvent.ACTION_MOVE) {
            sNativeTouchCount = event.getPointerCount();
        }
        
        sLastTouchTimestamp = System.currentTimeMillis();
        
        // Track positions of first 2 touch points (for pinch gesture verification)
        if (event.getPointerCount() >= 1) {
            sTouchPositions[0] = event.getX(0);
            sTouchPositions[1] = event.getY(0);
        }
        if (event.getPointerCount() >= 2) {
            sTouchPositions[2] = event.getX(1);
            sTouchPositions[3] = event.getY(1);
        }
        
        // Request unbuffered dispatch for high-rate stylus input (API 31+)
        // Use cached content view to avoid findViewById() overhead at 240Hz
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            if (mCachedContentView == null) {
                mCachedContentView = findViewById(android.R.id.content);
            }
            if (mCachedContentView != null) {
                mCachedContentView.requestUnbufferedDispatch(event);
            }
        }
        return super.dispatchTouchEvent(event);
    }
    
    private int mTouchedRotation;
    private boolean mTurned;
    private float mLastX, mLastY;
    
    /**
     * The screen turns while the pen or a finger is on it. Android then bends the places it
     * reports, as the picture turns below them, and a line would run across the page. Qt gets
     * an end where the last good place was, and nothing more of this touch.
     * @return true if the event is not for Qt
     */
    private boolean turns(MotionEvent event) {
        final int action = event.getActionMasked();
        final int rotation = getWindowManager().getDefaultDisplay().getRotation();
        if (action == MotionEvent.ACTION_DOWN) {
            mTurned = false;
            mTouchedRotation = rotation;
        } else if (mTurned) {
            return true;
        } else if (rotation != mTouchedRotation) {
            mTurned = true;
            sNativeTouchCount = 0;
            final MotionEvent end = MotionEvent.obtainNoHistory(event);
            end.setAction(event.getToolType(0) == MotionEvent.TOOL_TYPE_FINGER ? MotionEvent.ACTION_CANCEL : MotionEvent.ACTION_UP);
            end.offsetLocation(mLastX - event.getX(), mLastY - event.getY());
            super.dispatchTouchEvent(end);
            end.recycle();
            return true;
        }
        mLastX = event.getX();
        mLastY = event.getY();
        return false;
    }
    
    /** The pen hovers: its eraser end shows a cursor before it touches. */
    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent event) {
        noteEraser(event);
        return super.dispatchGenericMotionEvent(event);
    }
    
    /**
     * Which end of the pen it is, before Qt gets the event. Fingers don't change it, but a
     * mouse does: to Qt a pen that hovers is one, too.
     */
    private static void noteEraser(MotionEvent event) {
        int toolType = event.getToolType(0);
        if (toolType == MotionEvent.TOOL_TYPE_STYLUS || toolType == MotionEvent.TOOL_TYPE_ERASER
            || toolType == MotionEvent.TOOL_TYPE_MOUSE) {
            sEraserToolActive = (toolType == MotionEvent.TOOL_TYPE_ERASER);
        }
    }
    
    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        Log.d(TAG, "onActivityResult: requestCode=" + requestCode + ", resultCode=" + resultCode);
        
        // First, let our PDF helper try to handle it
        if (PdfFileHelper.handleActivityResult(requestCode, resultCode, data)) {
            Log.d(TAG, "PdfFileHelper handled the result");
            return;
        }
        
        // Try the package import helper
        if (ImportHelper.handleActivityResult(requestCode, resultCode, data)) {
            Log.d(TAG, "ImportHelper handled the result");
            return;
        }
        
        // If not handled, pass to Qt's default handling
        super.onActivityResult(requestCode, resultCode, data);
    }
}

