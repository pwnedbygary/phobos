package com.phobos.emulator.ui.hud

import com.phobos.emulator.PerformanceStats
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class HudRefreshRateTest {
    private val stats = PerformanceStats(0.0, 0.0, -1)
    private val host = HostSample()

    @Test
    fun displayRefreshRateFormatsWholeHzAndHidesInvalidValues() {
        assertEquals("60Hz", hudDisplayRefreshRate(60.0))
        assertEquals("60Hz", hudDisplayRefreshRate(59.94))
        assertEquals("120Hz", hudDisplayRefreshRate(120.00001))
        assertEquals("75Hz", hudDisplayRefreshRate(75.0))
        assertEquals("240Hz", hudDisplayRefreshRate(240.0))
        assertNull(hudDisplayRefreshRate(null))
        assertNull(hudDisplayRefreshRate(0.0))
        assertNull(hudDisplayRefreshRate(1.0))
        assertNull(hudDisplayRefreshRate(-60.0))
    }

    @Test
    fun systemRowShowsRefreshRateAfterResolution() {
        val row = hudRow(
            HudItem.SYSTEM, HudConfig(), stats, host,
            "PS1", "2560\u00D7960", 0, hudDisplayRefreshRate(120.00001),
        )
        assertEquals("SYS", row?.first)
        val segs = row!!.third
        assertEquals(listOf("PS1", "  ", "2560\u00D7960", "  ", "120Hz"), segs.map { it.text })
        assertTrue(segs[0].bold)
        assertEquals(segs[2].color, segs[4].color)
    }

    @Test
    fun systemRowWithoutRefreshRateStaysUnchanged() {
        val row = hudRow(HudItem.SYSTEM, HudConfig(), stats, host, "PS1", "640\u00D7240", 0)
        assertEquals(listOf("PS1", "  ", "640\u00D7240"), row!!.third.map { it.text })
        val onlyLabel = hudRow(HudItem.SYSTEM, HudConfig(), stats, host, "PS1", null, 0, "120Hz")
        assertEquals(listOf("PS1", "  ", "120Hz"), onlyLabel!!.third.map { it.text })
    }

    @Test
    fun liveRefreshRatesStayWithinSystemRowReserve() {
        val worst = hudWorstSegs(HudItem.SYSTEM, HudConfig(), "PS1")!!.sumOf { it.text.length }
        for (hz in listOf(50.0, 59.94, 60.0, 75.0, 90.0, 120.0, 144.0, 240.0)) {
            val row = hudRow(
                HudItem.SYSTEM, HudConfig(), stats, host,
                "PS1", hudRenderResolution(1920, 1080), 0, hudDisplayRefreshRate(hz),
            )
            val live = "SYS ".length + row!!.third.sumOf { it.text.length }
            assertTrue("$hz Hz is wider than the ${worst}-character SYS reserve", live <= worst)
        }
    }
}
