package org.speedynote.app;

import android.app.Activity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;

/**
 * Lets input through the GPU canvas to the window it is in.
 *
 * With a window of its own (GpuCanvasWindow) the canvas is a view on top of the
 * main window's view. Qt's view takes every touch it gets, whatever the window's
 * flags say. So the listeners here come first and hand all input to the view
 * below, as if the canvas was not there. Fingers, pen, hover, long presses, the
 * keyboard's focus and drops then work as for any other widget.
 */
public class CanvasInput {
    /**
     * Called from C++ via JNI, for the same view each time it gets a surface.
     *
     * @param canvas The canvas window's view
     */
    public static void passOn(Activity activity, View canvas) {
        if (activity == null || canvas == null) {
            return;
        }
        activity.runOnUiThread(() -> {
            if (canvas.getTag() == CanvasInput.class) {
                return;
            }
            canvas.setTag(CanvasInput.class);
            canvas.setOnTouchListener((view, event) -> hand(view, event, true));
            canvas.setOnGenericMotionListener((view, event) -> hand(view, event, false));
            // Again whenever it moves to another window: Qt sets its own then
            canvas.addOnAttachStateChangeListener(new View.OnAttachStateChangeListener() {
                @Override
                public void onViewAttachedToWindow(View view) {
                    attached(view);
                }

                @Override
                public void onViewDetachedFromWindow(View view) {}
            });
            if (canvas.isAttachedToWindow()) {
                attached(canvas);
            }
        });
    }

    private static void attached(View canvas) {
        canvas.setOnDragListener((view, event) -> false);
        if (canvas.getParent() instanceof ViewGroup) {
            // Or fingers on two canvases, or on one and beside it, would arrive
            // as two gestures, which the window below takes for one
            ((ViewGroup) canvas.getParent()).setMotionEventSplittingEnabled(false);
        }
    }

    private static boolean hand(View canvas, MotionEvent event, boolean touch) {
        if (!(canvas.getParent() instanceof View)) {
            return false;
        }
        View below = (View) canvas.getParent();
        MotionEvent moved = MotionEvent.obtain(event);
        moved.offsetLocation(canvas.getLeft() - below.getScrollX(),
                             canvas.getTop() - below.getScrollY());
        boolean taken = touch ? below.onTouchEvent(moved) : below.onGenericMotionEvent(moved);
        moved.recycle();
        return taken;
    }
}
