package com.phobos.emulator.ui.cartridge

import androidx.compose.ui.unit.dp
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class CartridgePortraitLayoutTest {
    @Test
    fun compactBreakpointMatches600Dp() {
        assertEquals(600.dp, CARTRIDGE_COMPACT_WIDTH)
    }

    @Test
    fun portraitWidthsAreCompact() {
        assertTrue(isCompactCartridgeWidth(360.dp))
        assertTrue(isCompactCartridgeWidth(437.65f.dp))
        assertTrue(isCompactCartridgeWidth(599.9f.dp))
    }

    @Test
    fun landscapeAndTabletWidthsAreNotCompact() {
        assertFalse(isCompactCartridgeWidth(600.dp))
        assertFalse(isCompactCartridgeWidth(800.dp))
        assertFalse(isCompactCartridgeWidth(960.dp))
    }
}
