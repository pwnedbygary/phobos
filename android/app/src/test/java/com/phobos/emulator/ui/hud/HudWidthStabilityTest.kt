package com.phobos.emulator.ui.hud

import androidx.compose.ui.graphics.Color
import com.phobos.emulator.PerformanceStats
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * The horizontal HUD breaks its lines on the width each item reserves at its worst reading, so a
 * live reading must never be wider than that reserve: a value gaining or losing a digit would
 * then move items between lines. Character counts stand in for widths here — digits are tabular
 * and every difference between a live reading and its reserve is a digit or a whole segment, so
 * a live item can only be as wide as its reserve when these counts hold.
 */
class HudWidthStabilityTest {
    private fun width(segs: List<Seg>?) = segs?.sumOf { it.text.length } ?: 0

    private fun labelledWidth(row: Triple<String, Color, List<Seg>>?) = row?.let { (label, _, segs) -> label.length + 1 + width(segs) } ?: 0

    private fun reserve(entry: HudItem) = width(hudWorstSegs(entry, HudConfig(), "N64"))

    @Test fun liveCpuReadingsStayWithinTheReserve() {
        val worst = reserve(HudItem.CPU)
        for (cpu in listOf(0f, 7f, 98f, 99f, 100f, 100.4f, 240f, 800f)) {
            for (temp in listOf(35f, 60f, 99f, 149f)) {
                val live = labelledWidth(
                    hudRow(HudItem.CPU, HudConfig(), PerformanceStats(0.0, 0.0, 7), HostSample(emuThreadCpuPercent = cpu, cpuTempC = temp, emuCoreFreqMhz = 3187), "N64", null, 0)
                )
                assertTrue("CPU $cpu% $temp°C is wider than its $worst-character reserve", live <= worst)
            }
        }
        // The core index and clock alone, and a two-digit core, also stay within the reserve.
        val detail = labelledWidth(hudRow(HudItem.CPU, HudConfig(cpu = false), PerformanceStats(0.0, 0.0, 10), HostSample(emuCoreFreqMhz = 9990), "N64", null, 0))
        assertTrue(detail <= worst)
    }

    @Test fun liveGpuReadingsStayWithinTheReserve() {
        val worst = reserve(HudItem.GPU)
        for (busy in listOf(0, 68, 99, 100)) {
            for (freq in listOf(0, 401, 999, 9999)) {
                for (temp in listOf(35f, 51f, 99f, 149f)) {
                    val live = labelledWidth(hudRow(HudItem.GPU, HudConfig(), PerformanceStats(0.0, 0.0, -1), HostSample(gpuBusyPercent = busy, gpuFreqMhz = freq, gpuTempC = temp), "N64", null, 0))
                    assertTrue("GPU $busy% ${freq}MHz $temp°C is wider than its $worst-character reserve", live <= worst)
                }
            }
        }
    }

    @Test fun liveMemoryReadingsStayWithinTheReserve() {
        val worst = reserve(HudItem.RAM)
        for (rss in listOf(0, 412, 2262, 9999)) {
            for ((used, total) in listOf(650L to 11480L, 100L to 200L, 101889L to 163840L, 0L to 0L)) {
                val live = labelledWidth(hudRow(HudItem.RAM, HudConfig(), PerformanceStats(0.0, 0.0, -1), HostSample(processRssMb = rss, systemUsedMb = used, systemTotalMb = total), "N64", null, 0))
                assertTrue("RAM ${rss}MB $used/$total MB is wider than its $worst-character reserve", live <= worst)
            }
        }
    }

    @Test fun liveBatteryReadingsStayWithinTheReserve() {
        // The reserve includes the charging bolt, so plugging in must not widen the item.
        val worst = reserve(HudItem.BATTERY)
        for (percent in listOf(0, 45, 99, 100)) {
            for (charging in listOf(true, false)) {
                for (power in listOf(null, 0.05f, 4.3f, 60f)) {
                    val live = labelledWidth(
                        hudRow(
                            HudItem.BATTERY,
                            HudConfig(),
                            PerformanceStats(0.0, 0.0, -1),
                            HostSample(batteryPercent = percent, batteryCharging = charging, batteryPowerW = power, batteryTempC = 36f),
                            "N64", null, 0,
                        )
                    )
                    assertTrue("BAT $percent% charging=$charging $power W is wider than its $worst-character reserve", live <= worst)
                }
            }
        }
    }

    @Test fun liveThermalAndClockReadingsStayWithinTheReserve() {
        val worstThermal = reserve(HudItem.THERMAL)
        for (status in listOf(0, 2, 5, 6, 9)) {
            for (headroom in listOf(null, 0.05f, 0.42f, 9.99f)) {
                val live = labelledWidth(hudRow(HudItem.THERMAL, HudConfig(), PerformanceStats(0.0, 0.0, -1), HostSample(thermalStatus = status, thermalHeadroom = headroom), "N64", null, 0))
                assertTrue("THM status $status headroom $headroom is wider than its $worstThermal-character reserve", live <= worstThermal)
            }
        }
        val worstClock = reserve(HudItem.CLOCK)
        for (seconds in listOf(0L, 59L, 3599L, 3600L, 359_999L)) {
            val live = labelledWidth(hudRow(HudItem.CLOCK, HudConfig(), PerformanceStats(0.0, 0.0, -1), HostSample(), "N64", null, seconds))
            assertTrue("TIME ${seconds}s is wider than its $worstClock-character reserve", live <= worstClock)
        }
    }

    @Test fun liveFpsAndFrameTimeStayWithinTheReserve() {
        val worstFps = width(hudWorstSegs(HudItem.FPS, HudConfig(), "N64"))
        val worstMs = width(hudWorstSegs(HudItem.FRAME_TIME, HudConfig(), "N64"))
        for (fps in listOf(0.0, 29.9, 59.9, 60.0, 100.0, 240.0, 999.9)) {
            val live = if (fps > 0) String.format("%.1f", fps).length + " FPS".length else "--".length + " FPS".length
            assertTrue("FPS $fps is wider than its $worstFps-character reserve", live <= worstFps)
        }
        for (ms in listOf(3.3f, 16.7f, 33.3f, 166.7f, 999.9f)) {
            assertTrue("frame time $ms ms is wider than its $worstMs-character reserve", String.format("%.1f", ms).length + "ms".length <= worstMs)
        }
    }

    @Test fun devicesWithoutAReadingHideTheRow() {
        val config = HudConfig()
        val stats = PerformanceStats(0.0, 0.0, -1)
        assertNull(hudRow(HudItem.CPU, config, stats, HostSample(), null, null, 0))
        assertNull(hudRow(HudItem.GPU, config, stats, HostSample(), null, null, 0))
        assertNull(hudRow(HudItem.RAM, config, stats, HostSample(), null, null, 0))
        assertNull(hudRow(HudItem.BATTERY, config, stats, HostSample(), null, null, 0))
        assertNull(hudRow(HudItem.THERMAL, config, stats, HostSample(), null, null, 0))
        assertNull(hudRow(HudItem.SYSTEM, config, stats, HostSample(), null, null, 0))
        assertNull(hudRow(HudItem.FPS, config, stats, HostSample(), null, null, 0))
    }

    @Test fun reservesCoverTheWorstReadingOfEveryItem() {
        // Every reserve is what the worst-case host and stats produce, label included.
        val config = HudConfig()
        for (entry in HudItem.entries) {
            if (entry == HudItem.GRAPH || entry == HudItem.FPS || entry == HudItem.FRAME_TIME) continue
            val worst = width(hudWorstSegs(entry, config, "N64"))
            val live = labelledWidth(hudRow(entry, config, hudWorstStats(), hudWorstHost(), "N64", hudRenderResolution(7680, 4320), hudWorstSecondsForTest))
            assertTrue("$entry reserve is narrower than the worst reading", worst >= live)
        }
    }

    @Test fun autoSizedHorizontalContainerWidthStaysFixedAndCompact() {
        val reserves = listOf(120, 90, 260)
        val gap = 20
        val maxWidth = 1920
        val lines = hudFlowLines(reserves, maxWidth, gap)
        assertEquals(listOf(0..2), lines)
        val lowLive = hudFlowWidth(lines, reserves, listOf(95, 70, 210), gap, maxWidth, fill = false, hasBoundedWidth = true)
        val highLive = hudFlowWidth(lines, reserves, listOf(120, 90, 260), gap, maxWidth, fill = false, hasBoundedWidth = true)
        assertEquals(120 + 90 + 260 + 2 * gap, lowLive)
        assertEquals(lowLive, highLive)
        assertTrue("auto-sized pill should not stretch to full screen width", lowLive < maxWidth)
    }

    @Test fun filledHorizontalContainerUsesBoundedMaxWidth() {
        val reserves = listOf(120, 90)
        val gap = 20
        val maxWidth = 800
        val lines = hudFlowLines(reserves, maxWidth, gap)
        assertEquals(maxWidth, hudFlowWidth(lines, reserves, listOf(95, 70), gap, maxWidth, fill = true, hasBoundedWidth = true))
    }

    @Test fun multiLineHorizontalContainerKeepsLinesAndWidthStable() {
        val reserves = listOf(130, 90, 128, 360, 320, 380, 310, 260, 240, 220)
        val gap = 20
        val maxWidth = 1888
        val lines = hudFlowLines(reserves, maxWidth, gap)
        assertEquals(listOf(0..6, 7..9), lines)
        val wLow = hudFlowWidth(lines, reserves, listOf(105, 72, 128, 290, 250, 330, 220, 160, 190, 180), gap, maxWidth, fill = false, hasBoundedWidth = true)
        val wHigh = hudFlowWidth(lines, reserves, listOf(130, 90, 128, 360, 320, 380, 310, 260, 240, 220), gap, maxWidth, fill = false, hasBoundedWidth = true)
        assertEquals(wLow, wHigh)
        assertTrue(wLow <= maxWidth)
    }
}

private const val hudWorstSecondsForTest = 359_999L