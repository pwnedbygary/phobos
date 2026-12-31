package com.phobos.emulator.util

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** Track 6: Android PS1 SurfaceView recreation epoch on CPU <-> Vulkan live transitions. */
class Ps1SurfaceEpochTest {
    @Test
    fun presentationModeMappingIsStrictlyPlayStation() {
        assertEquals(Ps1Presentation.NONE, Ps1Surface.presentation(false, "PlayStation", Ps1Renderer.VULKAN, 0))
        assertEquals(Ps1Presentation.NONE, Ps1Surface.presentation(true, "Nintendo 64", Ps1Renderer.VULKAN, 0))
        assertEquals(Ps1Presentation.NONE, Ps1Surface.presentation(true, "PlayStation Portable", Ps1Renderer.VULKAN, 0))
        assertEquals(Ps1Presentation.CPU, Ps1Surface.presentation(true, "PlayStation", Ps1Renderer.SOFTWARE, 0))
        assertEquals(Ps1Presentation.VULKAN, Ps1Surface.presentation(true, "PlayStation", Ps1Renderer.VULKAN, 0))
        assertEquals(Ps1Presentation.CPU, Ps1Surface.presentation(true, "PlayStation", Ps1Renderer.VULKAN, 1))
        assertEquals(Ps1Presentation.CPU, Ps1Surface.presentation(true, "PlayStation", Ps1Renderer.VULKAN, 2))
        assertEquals(Ps1Presentation.CPU, Ps1Surface.presentation(true, "PlayStation", "invalid", 0))
        assertEquals(Ps1Presentation.VULKAN, Ps1Surface.presentation(true, "PlayStation", "vulkan", 0))
    }

    @Test
    fun liveSoftwareVulkanAndRunAheadTransitionsIncrementEpoch() {
        val tracker = Ps1SurfaceEpochTracker()
        assertFalse(tracker.update(true, "PlayStation", Ps1Renderer.SOFTWARE, 0))
        assertEquals(0, tracker.epoch)
        // Software -> Vulkan live switch: CPU-presented -> Vulkan-presented.
        assertTrue(tracker.update(true, "PlayStation", Ps1Renderer.VULKAN, 0))
        assertEquals(1, tracker.epoch)
        // Vulkan selected, Run-Ahead 0 -> 1: Vulkan-presented -> CPU-presented.
        assertTrue(tracker.update(true, "PlayStation", Ps1Renderer.VULKAN, 1))
        assertEquals(2, tracker.epoch)
        // Run-Ahead 1 -> 2 stays CPU-presented: no new Surface.
        assertFalse(tracker.update(true, "PlayStation", Ps1Renderer.VULKAN, 2))
        assertEquals(2, tracker.epoch)
        // Run-Ahead 2 -> 0: CPU-presented -> Vulkan-presented.
        assertTrue(tracker.update(true, "PlayStation", Ps1Renderer.VULKAN, 0))
        assertEquals(3, tracker.epoch)
        // Vulkan -> Software: Vulkan-presented -> CPU-presented.
        assertTrue(tracker.update(true, "PlayStation", Ps1Renderer.SOFTWARE, 0))
        assertEquals(4, tracker.epoch)
        // Unchanged settings never recreate.
        assertFalse(tracker.update(true, "PlayStation", Ps1Renderer.SOFTWARE, 0))
        assertEquals(4, tracker.epoch)
        // Unrelated settings such as internal resolution do not call update; even if they did,
        // the same presentation mode would not increment.
        assertFalse(tracker.update(true, "PlayStation", Ps1Renderer.SOFTWARE, 0))
        assertEquals(4, tracker.epoch)
    }

    @Test
    fun reloadingPs1WithChangedSurfaceApiIncrements() {
        val tracker = Ps1SurfaceEpochTracker()
        assertFalse(tracker.update(true, "PlayStation", Ps1Renderer.SOFTWARE, 0))
        // Reload PS1 with Vulkan selected: the new game's surface API differs from the last PS1 one.
        assertTrue(tracker.update(true, "PlayStation", Ps1Renderer.VULKAN, 0))
        assertEquals(1, tracker.epoch)
        // Reload PS1 with the same surface API (even with a different internal resolution): no epoch change.
        assertFalse(tracker.update(true, "PlayStation", Ps1Renderer.VULKAN, 0))
        assertEquals(1, tracker.epoch)
        // Reload PS1 with Run-Ahead on: Vulkan-presented -> CPU-presented.
        assertTrue(tracker.update(true, "PlayStation", Ps1Renderer.VULKAN, 1))
        assertEquals(2, tracker.epoch)
    }

    @Test
    fun unrelatedSystemsAndUnloadsDoNotIncrement() {
        val tracker = Ps1SurfaceEpochTracker()
        assertFalse(tracker.update(true, "Nintendo 64", Ps1Renderer.VULKAN, 0))
        assertFalse(tracker.update(true, "PlayStation Portable", Ps1Renderer.VULKAN, 0))
        assertFalse(tracker.update(true, "SNES", Ps1Renderer.SOFTWARE, 0))
        assertEquals(0, tracker.epoch)
        // Unloaded PS1: no presentation transition.
        assertFalse(tracker.update(false, "PlayStation", Ps1Renderer.VULKAN, 0))
        assertEquals(0, tracker.epoch)
        // Loaded PlayStation: establishes the baseline without recreating on first attach.
        assertFalse(tracker.update(true, "PlayStation", Ps1Renderer.VULKAN, 0))
        assertEquals(0, tracker.epoch)
        // Changing settings while another system is loaded never touches the PS1 epoch.
        assertFalse(tracker.update(true, "SNES", Ps1Renderer.SOFTWARE, 0))
        assertEquals(0, tracker.epoch)
    }

    @Test
    fun rapidTogglesUseLatestRequestedPeerWithoutDataStoreRefresh() {
        val changes = mutableListOf<Int>()
        val native = mutableListOf<String>()
        val controller = Ps1SurfaceEpochController { changes += it }
        controller.syncRequested(Ps1Renderer.SOFTWARE, 0)
        controller.setLoaded(true, "PlayStation")
        assertEquals(0, controller.epoch)

        // Rapid Run-Ahead=1 -> Renderer=Vulkan -> Run-Ahead=0 without any DataStore emission in between.
        // The Vulkan selection with RA=1 is still CPU-presented, so only RA=0 is the CPU -> Vulkan transition.
        controller.updateRunAhead(1) { native += "ra:$it" }
        controller.updateRenderer(Ps1Renderer.VULKAN) { native += "r:$it" }
        controller.updateRunAhead(0) { native += "ra:$it" }
        assertEquals(1, controller.epoch)
        assertEquals(listOf(1), changes)
        assertEquals(listOf("ra:1", "r:Vulkan", "ra:0"), native)

        // Reverse sequence: Vulkan -> Software increments; RA 1 -> 0 while Software is CPU both ways
        // (no increment); then Vulkan increments again.
        controller.updateRenderer(Ps1Renderer.SOFTWARE) { native += "r:$it" }
        controller.updateRunAhead(1) { native += "ra:$it" }
        controller.updateRunAhead(0) { native += "ra:$it" }
        controller.updateRenderer(Ps1Renderer.VULKAN) { native += "r:$it" }
        assertEquals(3, controller.epoch)
        assertEquals(listOf(1, 2, 3), changes)

        // Start from Software RA0; RA=1 then Renderer=Vulkan (still CPU) then RA=0 -> Vulkan transition.
        controller.updateRenderer(Ps1Renderer.SOFTWARE) { native += "r:$it" }
        controller.updateRunAhead(1) { native += "ra:$it" }
        controller.updateRenderer(Ps1Renderer.VULKAN) { native += "r:$it" }
        controller.updateRunAhead(0) { native += "ra:$it" }
        assertEquals(5, controller.epoch)
        assertEquals(listOf(1, 2, 3, 4, 5), changes)
        assertEquals(Ps1Renderer.VULKAN, controller.currentRenderer)
        assertEquals(0, controller.currentRunAhead)
    }

    @Test
    fun controllerReloadAndUnrelatedSystemTransitions() {
        val controller = Ps1SurfaceEpochController()
        controller.syncRequested(Ps1Renderer.SOFTWARE, 0)
        controller.setLoaded(true, "PlayStation")
        assertEquals(0, controller.epoch)
        // Settings changes while another system is loaded never increment.
        controller.setLoaded(true, "SNES")
        controller.updateRenderer(Ps1Renderer.VULKAN)
        controller.updateRunAhead(1)
        controller.updateRunAhead(0)
        assertEquals(0, controller.epoch)
        // Loading PS1 with the requested API (Vulkan, RA0) differs from the last PS1 API (Software): increment.
        controller.setLoaded(true, "PlayStation")
        assertEquals(1, controller.epoch)
        // Reload with the same API: no increment.
        controller.setLoaded(false, "")
        controller.syncRequested(Ps1Renderer.VULKAN, 0)
        controller.setLoaded(true, "PlayStation")
        assertEquals(1, controller.epoch)
        // Reload with Run-Ahead on (CPU-presented): increment.
        controller.setLoaded(false, "")
        controller.syncRequested(Ps1Renderer.VULKAN, 1)
        controller.setLoaded(true, "PlayStation")
        assertEquals(2, controller.epoch)
        // Unloaded updates never increment.
        controller.setLoaded(false, "")
        controller.updateRunAhead(0)
        controller.updateRenderer(Ps1Renderer.SOFTWARE)
        assertEquals(2, controller.epoch)
    }
}
