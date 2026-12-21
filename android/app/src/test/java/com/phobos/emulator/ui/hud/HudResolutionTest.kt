package com.phobos.emulator.ui.hud

import com.phobos.emulator.PerformanceStats
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class HudResolutionTest {
    @Test
    fun actualRendererResolutionIsFormattedWithMultiplicationSign() {
        assertEquals("2560\u00D7960", hudRenderResolution(2560, 960))
        assertEquals("640\u00D7240", hudRenderResolution(640, 240))
        assertEquals("480\u00D7272", hudRenderResolution(480, 272))
    }

    @Test
    fun missingOrInvalidResolutionShowsNothing() {
        assertNull(hudRenderResolution(0, 0))
        assertNull(hudRenderResolution(640, 0))
        assertNull(hudRenderResolution(0, 480))
        assertNull(hudRenderResolution(-1, 240))
    }

    @Test
    fun statsWithoutAFrameHaveNoResolution() {
        val stats = PerformanceStats(0.0, 0.0, -1)
        assertEquals(0, stats.renderWidth)
        assertEquals(0, stats.renderHeight)
        assertNull(hudRenderResolution(stats.renderWidth, stats.renderHeight))
    }
}
