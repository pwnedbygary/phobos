package com.phobos.emulator.util

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** DisplayRefresh integer-multiple selection: RP6/PS1 NTSC rates, PAL rejection, deterministic ties and fallbacks. */
class DisplayRefreshTest {
    private fun mode(id: Int, hz: Double) = DisplayRefresh.Mode(id, hz)
    private val rp6 = listOf(mode(1, 60.000004), mode(2, 120.00001))

    @Test
    fun rp6Selects120For60AndRealPs1NtscIRates() {
        for (hz in listOf(60.0, 59.940052, 59.826098)) {
            assertEquals("preferHigh $hz", 2, DisplayRefresh.selectMode(rp6, hz, preferHighRefresh = true)?.modeId)
            assertEquals("prefer60 $hz", 1, DisplayRefresh.selectMode(rp6, hz, preferHighRefresh = false)?.modeId)
        }
        assertEquals(120.00001, DisplayRefresh.selectMode(rp6, 59.940052, preferHighRefresh = true)?.refreshRate!!, 0.0)
        assertEquals(120.00001, DisplayRefresh.selectMode(rp6, 59.826098, preferHighRefresh = true)?.refreshRate!!, 0.0)
        assertEquals(60.000004, DisplayRefresh.selectMode(rp6, 59.826098, preferHighRefresh = false)?.refreshRate!!, 0.0)
    }

    @Test
    fun realPs1PalRatesNeverSelect120OnRp6() {
        for (hz in listOf(50.003429, 49.764559)) {
            val selectedHigh = DisplayRefresh.selectMode(rp6, hz, preferHighRefresh = true)
            assertNotNull("PAL $hz has a fallback", selectedHigh)
            assertEquals("PAL $hz falls back to RP6 60 Hz mode", 1, selectedHigh!!.modeId)
            assertEquals(60.000004, selectedHigh.refreshRate, 0.0)
            assertTrue("PAL $hz must never select 120 Hz", selectedHigh.modeId != 2)
            assertNull("PAL $hz with only 120 Hz offered must not pick it", DisplayRefresh.selectMode(listOf(mode(2, 120.00001)), hz, true))
        }
        val palModes = listOf(mode(1, 50.0), mode(2, 60.000004), mode(3, 120.00001))
        assertEquals(1, DisplayRefresh.selectMode(palModes, 50.0, preferHighRefresh = true)?.modeId)
        assertEquals(1, DisplayRefresh.selectMode(palModes, 50.0, preferHighRefresh = false)?.modeId)
        assertEquals(2, DisplayRefresh.selectMode(listOf(mode(2, 60.000004), mode(3, 120.00001)), 50.0, true)?.modeId)
        assertNull(DisplayRefresh.selectMode(listOf(mode(3, 144.0)), 50.0, true))
    }

    @Test
    fun highestCleanIntegerMultipleWins() {
        val modes = listOf(mode(1, 60.000004), mode(2, 120.00001), mode(3, 180.00002), mode(4, 240.00002))
        assertEquals(4, DisplayRefresh.selectMode(modes, 60.0, preferHighRefresh = true)?.modeId)
        assertEquals(2, DisplayRefresh.selectMode(listOf(mode(1, 60.000004), mode(2, 120.00001)), 60.0, true)?.modeId)
        assertEquals(1, DisplayRefresh.selectMode(modes, 60.0, preferHighRefresh = false)?.modeId)
    }

    @Test
    fun deterministicClosestErrorBetweenSameMultipleModes() {
        val modes = listOf(mode(1, 119.88), mode(2, 120.0))
        assertEquals("59.94 is exact for 119.88", 1, DisplayRefresh.selectMode(modes, 59.94, true)?.modeId)
        assertEquals("60.0 is exact for 120.0", 2, DisplayRefresh.selectMode(modes, 60.0, true)?.modeId)
        val duplicates = listOf(mode(5, 120.00001), mode(2, 120.00001))
        assertEquals("duplicate rates break to the lower mode id", 2, DisplayRefresh.selectMode(duplicates, 60.0, true)?.modeId)
        val ntscModes = listOf(mode(1, 59.94), mode(2, 119.88))
        assertEquals(2, DisplayRefresh.selectMode(ntscModes, 59.94, preferHighRefresh = true)?.modeId)
        assertEquals(1, DisplayRefresh.selectMode(ntscModes, 59.94, preferHighRefresh = false)?.modeId)
    }

    @Test
    fun fallbackCleanlyWhenNoCleanMultipleOffered() {
        // Only 60 Hz exists for 60 Hz content: keep 60.
        assertEquals(1, DisplayRefresh.selectMode(listOf(mode(1, 60.000004)), 60.0, true)?.modeId)
        // 60 Hz content on a 144 Hz-only panel: not an integer multiple and too far -> null.
        assertNull(DisplayRefresh.selectMode(listOf(mode(1, 144.0)), 60.0, true))
        assertTrue(DisplayRefresh.selectMode(emptyList(), 60.0, true) == null)
        assertNull(DisplayRefresh.selectMode(rp6, 10.0, true))
        // 50 Hz content on RP6 picks the 60 Hz mode, never 120.
        assertEquals(1, DisplayRefresh.selectMode(rp6, 50.0, true)?.modeId)
    }

    @Test
    fun defaultClosestSelectionPreservedWhenHighRefreshOff() {
        val modes = listOf(mode(1, 59.94), mode(2, 60.0), mode(3, 120.0))
        assertEquals(2, DisplayRefresh.selectMode(modes, 60.0, false)?.modeId)
        assertEquals(3, DisplayRefresh.selectMode(modes, 119.88, false)?.modeId)
        assertEquals(1, DisplayRefresh.selectMode(modes, 59.94, false)?.modeId)
        assertNull(DisplayRefresh.selectMode(listOf(mode(3, 120.0)), 50.0, false))
    }

    @Test
    fun surfaceFrameRateClearsConflicting60HzVoteOnHighRefreshMultiple() {
        val m60 = mode(1, 60.000004)
        val m120 = mode(2, 120.00001)
        // High-refresh integer multiple (120 Hz for ~60 Hz PS1): clear surface vote (0.0) so
        // Qualcomm Penguin doesn't stall vkQueuePresentKHR while preferredDisplayModeId holds 120 Hz.
        assertEquals(0.0, DisplayRefresh.surfaceFrameRate(m120, 59.826098, preferHighRefresh = true), 0.0)
        assertEquals(0.0, DisplayRefresh.surfaceFrameRate(m120, 59.940052, preferHighRefresh = true), 0.0)
        // 60 Hz mode, PAL 50 Hz fallback, or preferHighRefresh=false: keep exact contentHz vote.
        assertEquals(59.826098, DisplayRefresh.surfaceFrameRate(m60, 59.826098, preferHighRefresh = true), 0.0)
        assertEquals(59.826098, DisplayRefresh.surfaceFrameRate(m60, 59.826098, preferHighRefresh = false), 0.0)
        assertEquals(50.003429, DisplayRefresh.surfaceFrameRate(m60, 50.003429, preferHighRefresh = true), 0.0)
        assertEquals(59.826098, DisplayRefresh.surfaceFrameRate(null, 59.826098, preferHighRefresh = true), 0.0)
        assertEquals(0.0, DisplayRefresh.surfaceFrameRate(m60, 0.0, preferHighRefresh = false), 0.0)
        // A mode above 1.5x that is NOT a clean integer multiple (e.g. 90 Hz picked for ~50 Hz PAL) must
        // not clear the surface vote; only clean k >= 2 multiples within MULTIPLE_TOLERANCE do.
        val m90 = mode(3, 90.0)
        assertEquals(50.003429, DisplayRefresh.surfaceFrameRate(m90, 50.003429, preferHighRefresh = true), 0.0)
        assertEquals(59.94, DisplayRefresh.surfaceFrameRate(mode(4, 144.0), 59.94, preferHighRefresh = true), 0.0)
        // A clean integer multiple (90 Hz for 45 Hz) still clears the vote.
        assertEquals(0.0, DisplayRefresh.surfaceFrameRate(m90, 45.0, preferHighRefresh = true), 0.0)
    }

    @Test
    fun nullSelectionClearsPriorPreferredDisplayMode() {
        // When selectMode returns null, preferContentRate clears any prior game's preferredDisplayModeId
        // (via shouldClearPreferredDisplayMode) instead of leaving its display mode stuck.
        assertTrue(DisplayRefresh.shouldClearPreferredDisplayMode(
            DisplayRefresh.selectMode(emptyList(), 60.0, preferHighRefresh = true)))
        assertTrue(DisplayRefresh.shouldClearPreferredDisplayMode(
            DisplayRefresh.selectMode(listOf(mode(2, 120.00001)), 75.0, preferHighRefresh = true)))
        assertTrue(DisplayRefresh.shouldClearPreferredDisplayMode(
            DisplayRefresh.selectMode(listOf(mode(3, 90.0)), 50.0, preferHighRefresh = true)))
        assertTrue(DisplayRefresh.shouldClearPreferredDisplayMode(
            DisplayRefresh.selectMode(listOf(mode(4, 144.0)), 60.0, preferHighRefresh = false)))
        assertTrue(DisplayRefresh.shouldClearPreferredDisplayMode(
            DisplayRefresh.selectMode(rp6, 10.0, preferHighRefresh = true)))
        val kept = DisplayRefresh.selectMode(rp6, 60.0, preferHighRefresh = true)
        assertNotNull(kept)
        assertTrue(!DisplayRefresh.shouldClearPreferredDisplayMode(kept))
    }

    @Test
    fun lowLatencyHighRefreshSafetyForNonMultipleContentRates() {
        // Clean-multiple ~60 Hz content (PS1/NTSC and other 60 Hz cores) keeps 120 Hz and clears the conflict vote.
        for (hz in listOf(60.0, 59.940052, 59.826098)) {
            val selected = DisplayRefresh.selectMode(rp6, hz, preferHighRefresh = true)
            assertEquals("clean multiple $hz selects 120", 2, selected?.modeId)
            assertEquals(0.0, DisplayRefresh.surfaceFrameRate(selected, hz, preferHighRefresh = true), 0.0)
        }
        // Neo Geo CD ~59.19 Hz is 1.36% from 2x 120 Hz (outside the 0.5% clean-multiple tolerance): it
        // must fall back to 60 Hz and keep its exact content-rate surface vote instead of clearing it.
        for (hz in listOf(59.19, 59.185, 59.2)) {
            val selected = DisplayRefresh.selectMode(rp6, hz, preferHighRefresh = true)
            assertEquals("Neo Geo $hz falls back to 60 Hz", 1, selected?.modeId)
            assertTrue("Neo Geo $hz must never select 120 Hz", selected?.modeId != 2)
            assertEquals(hz, DisplayRefresh.surfaceFrameRate(selected, hz, preferHighRefresh = true), 1e-6)
        }
        // WonderSwan ~75 Hz is not a clean multiple of 120 Hz (25% off): never select 120; with only 120
        // offered there is no usable mode, and on RP6 it falls back to 60 Hz with the 75 Hz content vote.
        val ws = DisplayRefresh.selectMode(rp6, 75.0, preferHighRefresh = true)
        assertEquals(1, ws?.modeId)
        assertTrue(ws?.modeId != 2)
        assertEquals(75.0, DisplayRefresh.surfaceFrameRate(ws, 75.0, preferHighRefresh = true), 0.0)
        assertNull(DisplayRefresh.selectMode(listOf(mode(2, 120.00001)), 75.0, preferHighRefresh = true))
        // PAL 50 Hz keeps its 60 Hz fallback (never 120) and exact content vote on every toggle state.
        for (prefer in listOf(true, false)) {
            val pal = DisplayRefresh.selectMode(rp6, 50.0, preferHighRefresh = prefer)
            assertEquals(1, pal?.modeId)
            assertEquals(50.0, DisplayRefresh.surfaceFrameRate(pal, 50.0, preferHighRefresh = prefer), 0.0)
        }
        // Toggling the setting off downshifts clean-multiple 60 Hz content to the 60 Hz mode and restores
        // its exact content-rate surface vote (no 120 Hz retention, no cleared vote).
        for (hz in listOf(60.0, 59.940052, 59.826098)) {
            val selected = DisplayRefresh.selectMode(rp6, hz, preferHighRefresh = false)
            assertEquals(1, selected?.modeId)
            assertEquals(hz, DisplayRefresh.surfaceFrameRate(selected, hz, preferHighRefresh = false), 1e-6)
        }
    }
}
