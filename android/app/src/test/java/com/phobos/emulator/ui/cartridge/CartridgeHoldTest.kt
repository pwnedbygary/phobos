package com.phobos.emulator.ui.cartridge

import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class CartridgeHoldTest {

    @Test
    fun shortPressIsAClick() {
        val hold = CartridgeHold()
        assertTrue(hold.down(0))
        assertTrue(hold.up(canceled = false))
    }

    @Test
    fun heldPressOpensMenuOnceAndDoesNotClick() {
        val hold = CartridgeHold()
        assertTrue(hold.down(0))
        assertTrue(hold.timeout())
        assertFalse(hold.timeout())
        assertFalse(hold.up(canceled = false))
    }

    @Test
    fun repeatsDoNotStartAnotherPress() {
        val hold = CartridgeHold()
        assertTrue(hold.down(0))
        assertFalse(hold.down(1))
        assertTrue(hold.up(canceled = false))
    }

    @Test
    fun cancelledPressIsNeitherHoldNorClick() {
        val hold = CartridgeHold()
        assertTrue(hold.down(0))
        assertFalse(hold.up(canceled = true))
        assertFalse(hold.timeout())
    }

    @Test
    fun cancelForgetsThePress() {
        val hold = CartridgeHold()
        assertTrue(hold.down(0))
        hold.cancel()
        assertFalse(hold.timeout())
        assertFalse(hold.up(canceled = false))
    }
}
