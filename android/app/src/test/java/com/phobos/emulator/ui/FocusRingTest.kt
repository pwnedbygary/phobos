package com.phobos.emulator.ui

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class FocusRingTest {
    @Test
    fun returnsHalfStrokeForNormalSizes() {
        assertEquals(4.5f, focusRingInset(width = 300f, height = 48f, strokePx = 9f)!!, 0.0001f)
        assertEquals(1.5f, focusRingInset(width = 10f, height = 10f, strokePx = 3f)!!, 0.0001f)
    }

    @Test
    fun returnsNullForZeroDimensions() {
        assertNull(focusRingInset(width = 0f, height = 0f, strokePx = 9f))
        assertNull(focusRingInset(width = 300f, height = 0f, strokePx = 9f))
        assertNull(focusRingInset(width = 0f, height = 48f, strokePx = 9f))
    }

    @Test
    fun returnsNullWhenWidthOrHeightDoesNotExceedDoubleInset() {
        // strokePx = 9f -> insetPx = 4.5f -> 2 * insetPx = 9f
        assertNull(focusRingInset(width = 9f, height = 48f, strokePx = 9f))
        assertNull(focusRingInset(width = 300f, height = 9f, strokePx = 9f))
        assertNull(focusRingInset(width = 5f, height = 48f, strokePx = 9f))
        assertNull(focusRingInset(width = 300f, height = 4f, strokePx = 9f))
    }

    @Test
    fun returnsNullForNegativeZeroStrokeOrNonFiniteValues() {
        assertNull(focusRingInset(width = -10f, height = 48f, strokePx = 9f))
        assertNull(focusRingInset(width = 300f, height = -1f, strokePx = 9f))
        assertNull(focusRingInset(width = 300f, height = 48f, strokePx = 0f))
        assertNull(focusRingInset(width = 300f, height = 48f, strokePx = -3f))
        assertNull(focusRingInset(width = Float.NaN, height = 48f, strokePx = 9f))
        assertNull(focusRingInset(width = 300f, height = Float.POSITIVE_INFINITY, strokePx = 9f))
        assertNull(focusRingInset(width = 300f, height = 48f, strokePx = Float.NaN))
        assertNull(focusRingInset(width = 300f, height = 48f, strokePx = Float.POSITIVE_INFINITY))
    }
}
