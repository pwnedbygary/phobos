package com.phobos.emulator.input

import android.os.Build
import android.view.InputDevice
import android.view.MotionEvent
import android.view.View

/**
 * Low-latency input dispatch helper for the emulator screen.
 *
 * Android normally batches input MotionEvents to the display VSync (up to
 * 8.3–16.7 ms at 60/120 Hz). [enable] asks the window to dispatch game input
 * immediately instead:
 * - API 30+: `View.requestUnbufferedDispatch(int)` with only the
 *   `@InputSourceClass` bits (joystick, pointer, button), never full source
 *   constants such as `SOURCE_GAMEPAD` (which carries source bits in the high
 *   byte). Disabled with `SOURCE_CLASS_NONE` when leaving emulation.
 * - API 26–29: `View.requestUnbufferedDispatch(MotionEvent)` per touch event
 *   (ACTION_DOWN / ACTION_MOVE) while emulation is active.
 */
object UnbufferedInputDispatch {
    const val API_R = 30

    /** Only @InputSourceClass bits: joystick (0x10) | pointer (0x02) | button (0x01). */
    val SOURCE_CLASSES: Int =
        InputDevice.SOURCE_CLASS_JOYSTICK or
            InputDevice.SOURCE_CLASS_POINTER or
            InputDevice.SOURCE_CLASS_BUTTON

    /** The source-class mask to request for the current enabled state on API 30+. */
    fun sourceClasses(enabled: Boolean): Int =
        if (enabled) SOURCE_CLASSES else InputDevice.SOURCE_CLASS_NONE

    /**
     * Whether an event on API 26–29 should call the per-event unbuffered
     * request: only touch events, only ACTION_DOWN/ACTION_MOVE, only while
     * emulation input dispatch is enabled.
     */
    fun shouldRequestTouchEvent(sdkInt: Int, enabled: Boolean, action: Int, isTouchEvent: Boolean): Boolean =
        enabled && sdkInt < API_R && isTouchEvent &&
            (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_MOVE)

    /** Touch-screen/stylus pointer events (not mouse/trackpad/joystick). */
    fun isTouchSource(source: Int): Boolean =
        (source and InputDevice.SOURCE_CLASS_MASK) == InputDevice.SOURCE_CLASS_POINTER &&
            (source and (InputDevice.SOURCE_MOUSE and InputDevice.SOURCE_CLASS_MASK.inv())) == 0

    /**
     * Pure lifecycle state machine shared by the Android adapter and JVM tests.
     * API 30+ toggles the window's source-class request on enable/disable;
     * API 26–29 requests unbuffered dispatch per touch event instead.
     */
    class Controller(
        private val sdkInt: Int,
        private val requestSourceClasses: (Int) -> Unit,
        private val requestTouchEvent: () -> Unit,
    ) {
        var enabled: Boolean = false
            private set

        fun setEnabled(enable: Boolean) {
            if (enable == enabled) return
            enabled = enable
            if (sdkInt >= API_R) requestSourceClasses(sourceClasses(enable))
        }

        fun onTouchEvent(action: Int, isTouchEvent: Boolean) {
            if (UnbufferedInputDispatch.shouldRequestTouchEvent(sdkInt, enabled, action, isTouchEvent)) {
                requestTouchEvent()
            }
        }
    }
}

/**
 * Binds [UnbufferedInputDispatch.Controller] to an Android [View] (the
 * activity's decor view) and its touch `MotionEvent`s.
 */
class AndroidUnbufferedDispatch(
    private val view: View,
    sdkInt: Int = Build.VERSION.SDK_INT,
) {
    private var currentEvent: MotionEvent? = null
    private val controller = UnbufferedInputDispatch.Controller(
        sdkInt = sdkInt,
        requestSourceClasses = { classes ->
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                view.requestUnbufferedDispatch(classes)
            }
        },
        requestTouchEvent = {
            val event = currentEvent
            if (event != null && view.isAttachedToWindow) view.requestUnbufferedDispatch(event)
        },
    )

    val enabled: Boolean get() = controller.enabled

    fun setEnabled(enable: Boolean) = controller.setEnabled(enable)

    fun onTouchEvent(event: MotionEvent) {
        currentEvent = event
        try {
            controller.onTouchEvent(event.action, UnbufferedInputDispatch.isTouchSource(event.source))
        } finally {
            currentEvent = null
        }
    }
}
