package com.phobos.emulator.ui.carts

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test

class CartStickTest {

    @Before
    fun resetStick() {
        CartStick.reset()
    }

    @Test
    fun holdingRightStickContinuouslyRotatesUntilCentered() {
        assertTrue(CartStick.applyAxes(1.0f, 0.0f))
        assertTrue(CartStick.manual)
        val startYaw = CartStick.yaw

        // Multiple ticks with no new motion events should keep rotating smoothly.
        CartStick.tick(0.05)
        val afterFirstTick = CartStick.yaw
        CartStick.tick(0.05)
        val afterSecondTick = CartStick.yaw

        assertTrue("Expected yaw to increase on first tick", afterFirstTick > startYaw)
        assertTrue("Expected yaw to keep increasing while stick held", afterSecondTick > afterFirstTick)

        // Releasing back inside deadzone stops rotation immediately.
        assertFalse(CartStick.applyAxes(0.05f, 0.0f))
        CartStick.tick(0.05)
        assertEquals(afterSecondTick, CartStick.yaw, 1e-6)
    }

    @Test
    fun pushingUpZoomsInAndDownZoomsOutWithClamping() {
        // Negative Y (stick pushed up) zooms in by reducing distance multiplier.
        assertTrue(CartStick.applyAxes(0.0f, -1.0f))
        CartStick.tick(0.1)
        assertTrue("Expected stick up to zoom in (< 1.0)", CartStick.zoomScale < 1.0)

        // Clamped at lower bound.
        repeat(20) { CartStick.tick(0.1) }
        val minZoom = CartStick.zoomScale
        assertTrue("Zoom in should stay bounded above zero", minZoom > 0.4 && minZoom < 0.6)

        // Positive Y (stick pushed down) zooms out and clamps at upper bound.
        assertTrue(CartStick.applyAxes(0.0f, 1.0f))
        repeat(30) { CartStick.tick(0.1) }
        assertTrue("Expected stick down to zoom out (> 1.0)", CartStick.zoomScale > 1.5)
    }

    @Test
    fun resetRestoresPoseAndZoom() {
        CartStick.applyAxes(1.0f, -1.0f)
        CartStick.tick(0.1)
        CartStick.reset()

        assertFalse(CartStick.manual)
        assertEquals(0.0, CartStick.yaw, 1e-6)
        assertEquals(0.0, CartStick.pitch, 1e-6)
        assertEquals(1.0, CartStick.zoomScale, 1e-6)
    }

    @Test
    fun setMinZoomEnforcesDynamicFloorAndPullsBackWithoutDeadZone() {
        // Dynamic floor prevents zooming in past 0.85.
        CartStick.setMinZoom(0.85)
        assertTrue(CartStick.applyAxes(0.0f, -1.0f))
        repeat(20) { CartStick.tick(0.1) }
        assertEquals(0.85, CartStick.zoomScale, 1e-6)

        // Raising the floor (e.g. rotating to a wider face) immediately pulls zoomScale back.
        CartStick.setMinZoom(1.10)
        assertEquals(1.10, CartStick.zoomScale, 1e-6)

        // Pulling back out starts immediately with zero dead zone.
        assertTrue(CartStick.applyAxes(0.0f, 1.0f))
        CartStick.tick(0.05)
        assertTrue("Expected immediate zoom-out from dynamic floor", CartStick.zoomScale > 1.10)

        // reset() restores MIN_ZOOM so zooming in can reach 0.48 again.
        CartStick.reset()
        assertTrue(CartStick.applyAxes(0.0f, -1.0f))
        repeat(20) { CartStick.tick(0.1) }
        assertEquals(CartStick.MIN_ZOOM, CartStick.zoomScale, 1e-6)
    }
}
