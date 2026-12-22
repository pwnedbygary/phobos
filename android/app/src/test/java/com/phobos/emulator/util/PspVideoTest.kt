package com.phobos.emulator.util

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class PspVideoTest {
    @Test
    fun drawingThreadsAreAutoOrACount() {
        assertEquals(listOf(0, 1, 2, 4, 6, 8), PspDrawingThreads.choices)
        assertEquals(PspDrawingThreads.AUTO, PspDrawingThreads.choices.first())
        assertEquals("Auto (all cores but one)", PspDrawingThreads.label(0))
        assertEquals("1 (the emulation thread)", PspDrawingThreads.label(1))
        assertEquals("6", PspDrawingThreads.label(6))
    }

    @Test
    fun theCoreIsToldAChoiceOrAuto() {
        for (threads in PspDrawingThreads.choices) assertEquals(threads, PspDrawingThreads.forCore(threads))
        assertEquals(0, PspDrawingThreads.forCore(3))
        assertEquals(0, PspDrawingThreads.forCore(-1))
        assertEquals(0, PspDrawingThreads.forCore(64))
    }

    @Test
    fun renderersAreSoftwareAndVulkan() {
        // One Vulkan: the core's fast renderer. The accurate one is a developer property's, not Settings'.
        assertEquals(listOf(0, 1), PspRenderer.choices)
        assertEquals(PspRenderer.SOFTWARE, PspRenderer.choices.first())
        assertEquals("Software (exact)", PspRenderer.label(PspRenderer.SOFTWARE))
        assertEquals("Vulkan", PspRenderer.label(PspRenderer.VULKAN))
        assertEquals("Vulkan", PspRenderer.label(PspRenderer.VULKAN_FAST))  // a setting saved by the fast mode
        assertEquals(PspRenderer.SOFTWARE, PspRenderer.forCore(PspRenderer.SOFTWARE))
        assertEquals(2, PspRenderer.forCore(PspRenderer.VULKAN))             // the core's fast mode
        assertEquals(2, PspRenderer.forCore(PspRenderer.VULKAN_FAST))        // a setting saved by the fast mode
        assertEquals(PspRenderer.SOFTWARE, PspRenderer.forCore(3))
        assertEquals(PspRenderer.SOFTWARE, PspRenderer.forCore(-1))
        for (renderer in PspRenderer.choices) assertTrue(PspRenderer.description(renderer).isNotEmpty())
    }

    @Test
    fun aSavedRendererShowsAsTheTwoChoices() {
        // Saved values from when Settings offered the accurate mode (1) and the fast mode (2) both show as Vulkan.
        assertEquals(PspRenderer.SOFTWARE, PspRenderer.forDisplay(PspRenderer.SOFTWARE))
        assertEquals(PspRenderer.VULKAN, PspRenderer.forDisplay(PspRenderer.VULKAN))
        assertEquals(PspRenderer.VULKAN, PspRenderer.forDisplay(PspRenderer.VULKAN_FAST))
        assertEquals(PspRenderer.SOFTWARE, PspRenderer.forDisplay(3))   // a value from elsewhere
        assertEquals(PspRenderer.SOFTWARE, PspRenderer.forDisplay(-1))
        // And a game started with either saved value is the same game.
        assertEquals(PspStartSettings.of(PspRenderer.VULKAN, 5, 0), PspStartSettings.of(PspRenderer.VULKAN_FAST, 5, 0))
        assertTrue(PspStartSettings.of(PspRenderer.VULKAN, 5, 0).renderer == 2)
    }

    @Test
    fun graphicsOverlapIsOffOrOnAsTheCoreTakesIt() {
        assertEquals(listOf(0, 1), PspGraphicsOverlap.choices)
        assertEquals(PspGraphicsOverlap.OFF, PspGraphicsOverlap.choices.first())
        assertEquals("Off", PspGraphicsOverlap.label(PspGraphicsOverlap.OFF))
        assertEquals("On", PspGraphicsOverlap.label(PspGraphicsOverlap.ON))
        for (mode in PspGraphicsOverlap.choices) {
            assertEquals(mode, PspGraphicsOverlap.forCore(mode))
            assertTrue(PspGraphicsOverlap.description(mode).isNotEmpty())
        }
        assertEquals(PspGraphicsOverlap.OFF, PspGraphicsOverlap.forCore(2))  // Auto isn't offered yet
        assertEquals(PspGraphicsOverlap.OFF, PspGraphicsOverlap.forCore(-1))
        // the core's option "GE Thread"
        assertEquals("Off", PspGraphicsOverlap.option(PspGraphicsOverlap.OFF))
        assertEquals("On", PspGraphicsOverlap.option(PspGraphicsOverlap.ON))
        assertEquals("Off", PspGraphicsOverlap.option(5))
    }

    @Test
    fun liveSettingsDoNotNeedARestartButStartSettingsDo() {
        val base = PspStartSettings.of(PspRenderer.VULKAN, 2, 4, graphicsOverlap = PspGraphicsOverlap.OFF, fastFileIo = false)
        assertTrue(base.runsAs(PspStartSettings.of(PspRenderer.VULKAN, 2, 4, graphicsOverlap = PspGraphicsOverlap.OFF, fastFileIo = false)))
        // Resolution, drawing threads, graphics overlap and fast file I/O apply immediately: changing them never needs
        // a restart.
        assertTrue(base.runsAs(PspStartSettings.of(PspRenderer.VULKAN, 7, 4, graphicsOverlap = PspGraphicsOverlap.OFF, fastFileIo = false)))
        assertTrue(base.runsAs(PspStartSettings.of(PspRenderer.VULKAN, 2, 0, graphicsOverlap = PspGraphicsOverlap.OFF, fastFileIo = false)))
        assertTrue(base.runsAs(PspStartSettings.of(PspRenderer.VULKAN, 2, 4, graphicsOverlap = PspGraphicsOverlap.ON, fastFileIo = false)))
        assertTrue(base.runsAs(PspStartSettings.of(PspRenderer.VULKAN, 10, 8, graphicsOverlap = PspGraphicsOverlap.ON, fastFileIo = false)))
        assertTrue(base.runsAs(PspStartSettings.of(PspRenderer.VULKAN, 2, 4, fastFileIo = true)))
        // Renderer and GE timing are taken as the game starts: changing either needs a restart.
        assertFalse(base.runsAs(PspStartSettings.of(PspRenderer.SOFTWARE, 2, 4, fastFileIo = false)))
        assertFalse(base.runsAs(PspStartSettings.of(PspRenderer.VULKAN, 2, 4, geTiming = false, fastFileIo = false)))
        // The software renderer draws at Native whatever the resolution; a saved fast choice (2) and a saved accurate
        // one (1) are both Vulkan now: the same game.
        val software = PspStartSettings.of(PspRenderer.SOFTWARE, 1, 0)
        assertTrue(software.runsAs(PspStartSettings.of(PspRenderer.SOFTWARE, 1, 0)))
        assertFalse(software.runsAs(PspStartSettings.of(PspRenderer.VULKAN, 1, 0)))
        assertTrue(software.runsAs(PspStartSettings.of(PspRenderer.SOFTWARE, 4, 0)))
        assertTrue(software.runsAs(PspStartSettings.of(PspRenderer.SOFTWARE, 1, 4)))
        assertTrue(software.runsAs(PspStartSettings.of(PspRenderer.SOFTWARE, 1, 0, graphicsOverlap = PspGraphicsOverlap.ON)))
        val vulkan = PspStartSettings.of(PspRenderer.VULKAN, 2, 0)
        assertTrue(vulkan.runsAs(PspStartSettings.of(PspRenderer.VULKAN_FAST, 3, 1, graphicsOverlap = PspGraphicsOverlap.ON)))
        // As the core is told them: a value from elsewhere is its default.
        assertEquals(PspStartSettings(PspRenderer.SOFTWARE, PspResolution.NATIVE, PspDrawingThreads.AUTO), PspStartSettings.of(7, 0, 3))
        assertEquals(PspStartSettings(PspRenderer.SOFTWARE, PspResolution.NATIVE, PspDrawingThreads.AUTO, graphicsOverlap = PspGraphicsOverlap.OFF),
            PspStartSettings.of(7, 0, 3, graphicsOverlap = 9))
        // The GE timed as a PSP's unless Fast is chosen.
        assertTrue(PspStartSettings.of(PspRenderer.SOFTWARE, 1, 0).geTiming)
        assertFalse(software.runsAs(PspStartSettings.of(PspRenderer.SOFTWARE, 1, 0, geTiming = false)))
        assertTrue(software.runsAs(PspStartSettings.of(9, 1, 5)))
    }

    @Test
    fun thePictureIsDrawnAtTheNearestWholeMultiple() {
        assertEquals(4, pictureMultiple(480f, 272f, 1906f, 1080f))  // the RP6 held sideways: 3.97 times
        assertEquals(2, pictureMultiple(480f, 272f, 1080f, 612f))   // upright: 2.25 times
        assertEquals(3, pictureMultiple(480f, 272f, 1440f, 816f))   // Integer Scaled: 3 times exactly
        assertEquals(4, pictureMultiple(480f, 272f, 1920f, 1080f))  // Stretched: 4 across, 3.97 down
        assertEquals(1, pictureMultiple(480f, 272f, 400f, 227f))    // smaller than the picture
        assertEquals(4, pictureMultiple(480f, 272f, 3840f, 2160f))  // 4 at most
        assertEquals(1, pictureMultiple(0f, 0f, 1906f, 1080f))      // no picture yet
    }
}
