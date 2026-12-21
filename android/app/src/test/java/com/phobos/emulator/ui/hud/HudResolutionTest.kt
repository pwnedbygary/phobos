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
    fun liveN64UpscaleAndPspResolutionStepsFormatAsTheRendererReportsThem() {
        // N64 Vulkan scanout size reported by scanoutSize(): 1x, 2x and back to 1x.
        val n64 = listOf(640 to 240, 1280 to 480, 2560 to 960, 640 to 240)
        assertEquals(
            listOf("640\u00D7240", "1280\u00D7480", "2560\u00D7960", "640\u00D7240"),
            n64.map { (w, h) -> hudRenderResolution(w, h) },
        )
        // PSP Vulkan internal resolution steps (480x272 * actual scale).
        val psp = listOf(1, 2, 4, 10, 1).map { scale -> hudRenderResolution(480 * scale, 272 * scale) }
        assertEquals(listOf("480\u00D7272", "960\u00D7544", "1920\u00D71088", "4800\u00D72720", "480\u00D7272"), psp)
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
