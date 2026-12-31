package com.phobos.emulator.input

import android.view.InputDevice
import android.view.MotionEvent
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class UnbufferedInputDispatchTest {
    @Test
    fun maskContainsOnlySourceClassBitsAndNeverFullSourceConstants() {
        val expected = InputDevice.SOURCE_CLASS_JOYSTICK or
            InputDevice.SOURCE_CLASS_POINTER or
            InputDevice.SOURCE_CLASS_BUTTON
        assertEquals(expected, UnbufferedInputDispatch.SOURCE_CLASSES)
        assertEquals(0x13, UnbufferedInputDispatch.SOURCE_CLASSES)
        assertEquals(0, UnbufferedInputDispatch.SOURCE_CLASSES and InputDevice.SOURCE_CLASS_MASK.inv())

        // SOURCE_GAMEPAD (0x401) includes the 0x400 source bit in the high byte.
        // Passing it to requestUnbufferedDispatch(int) is the bug; the high bit
        // must not be part of our mask.
        val fullSourceBits = InputDevice.SOURCE_GAMEPAD and InputDevice.SOURCE_CLASS_MASK.inv()
        assertTrue(fullSourceBits != 0)
        assertEquals(0, UnbufferedInputDispatch.SOURCE_CLASSES and fullSourceBits)
        assertNotEquals(InputDevice.SOURCE_GAMEPAD, UnbufferedInputDispatch.SOURCE_CLASSES)
        assertEquals(InputDevice.SOURCE_CLASS_NONE, UnbufferedInputDispatch.sourceClasses(false))
        assertEquals(expected, UnbufferedInputDispatch.sourceClasses(true))
    }

    @Test
    fun api30ControllerEnablesAndClearsSourceClasses() {
        val calls = mutableListOf<Int>()
        val controller = UnbufferedInputDispatch.Controller(
            sdkInt = 30,
            requestSourceClasses = { calls += it },
            requestTouchEvent = { error("API 30+ must not use per-event requests") },
        )
        assertFalse(controller.enabled)
        controller.setEnabled(true)
        assertEquals(listOf(UnbufferedInputDispatch.SOURCE_CLASSES), calls)
        assertTrue(controller.enabled)

        // Idempotent enable does not re-request.
        controller.setEnabled(true)
        assertEquals(1, calls.size)

        // Retain the per-class mask until leaving emulation/backgrounding, then clear.
        controller.setEnabled(false)
        assertEquals(listOf(UnbufferedInputDispatch.SOURCE_CLASSES, InputDevice.SOURCE_CLASS_NONE), calls)
        assertFalse(controller.enabled)
        controller.setEnabled(false)
        assertEquals(2, calls.size)

        // Touch events are ignored on API 30+ (window-level source classes handle it).
        controller.setEnabled(true)
        controller.onTouchEvent(MotionEvent.ACTION_DOWN, isTouchEvent = true)
        controller.onTouchEvent(MotionEvent.ACTION_MOVE, isTouchEvent = true)
        assertEquals(3, calls.size)
    }

    @Test
    fun api26To29ControllerRequestsOnlyForTouchDownAndMoveWhileEnabled() {
        for (sdk in 26..29) {
            var sourceClassCalls = 0
            var touchRequests = 0
            val controller = UnbufferedInputDispatch.Controller(
                sdkInt = sdk,
                requestSourceClasses = { sourceClassCalls++ },
                requestTouchEvent = { touchRequests++ },
            )
            controller.setEnabled(true)
            assertEquals("API $sdk must not use requestUnbufferedDispatch(int)", 0, sourceClassCalls)

            controller.onTouchEvent(MotionEvent.ACTION_DOWN, isTouchEvent = true)
            controller.onTouchEvent(MotionEvent.ACTION_MOVE, isTouchEvent = true)
            assertEquals("API $sdk DOWN+MOVE", 2, touchRequests)

            controller.onTouchEvent(MotionEvent.ACTION_UP, isTouchEvent = true)
            controller.onTouchEvent(MotionEvent.ACTION_CANCEL, isTouchEvent = true)
            controller.onTouchEvent(MotionEvent.ACTION_DOWN, isTouchEvent = false) // joystick/generic motion
            controller.onTouchEvent(MotionEvent.ACTION_MOVE, isTouchEvent = false)
            assertEquals("API $sdk rejects up/cancel/non-touch", 2, touchRequests)

            controller.setEnabled(false)
            controller.onTouchEvent(MotionEvent.ACTION_DOWN, isTouchEvent = true)
            controller.onTouchEvent(MotionEvent.ACTION_MOVE, isTouchEvent = true)
            assertEquals("API $sdk disabled", 2, touchRequests)
            assertEquals(0, sourceClassCalls)
        }
    }

    @Test
    fun touchGuardRequiresEnabledTouchEventAndDownOrMove() {
        assertTrue(UnbufferedInputDispatch.shouldRequestTouchEvent(26, true, MotionEvent.ACTION_DOWN, true))
        assertTrue(UnbufferedInputDispatch.shouldRequestTouchEvent(29, true, MotionEvent.ACTION_MOVE, true))
        assertFalse(UnbufferedInputDispatch.shouldRequestTouchEvent(26, false, MotionEvent.ACTION_DOWN, true))
        assertFalse(UnbufferedInputDispatch.shouldRequestTouchEvent(26, true, MotionEvent.ACTION_UP, true))
        assertFalse(UnbufferedInputDispatch.shouldRequestTouchEvent(26, true, MotionEvent.ACTION_DOWN, false))
        assertFalse(UnbufferedInputDispatch.shouldRequestTouchEvent(30, true, MotionEvent.ACTION_DOWN, true))
    }

    @Test
    fun touchSourceExcludesMouseAndNonPointerSources() {
        assertTrue(UnbufferedInputDispatch.isTouchSource(InputDevice.SOURCE_TOUCHSCREEN))
        assertTrue(UnbufferedInputDispatch.isTouchSource(InputDevice.SOURCE_STYLUS))
        assertFalse(UnbufferedInputDispatch.isTouchSource(InputDevice.SOURCE_MOUSE))
        assertFalse(UnbufferedInputDispatch.isTouchSource(InputDevice.SOURCE_GAMEPAD))
        assertFalse(UnbufferedInputDispatch.isTouchSource(InputDevice.SOURCE_JOYSTICK))
    }
}
