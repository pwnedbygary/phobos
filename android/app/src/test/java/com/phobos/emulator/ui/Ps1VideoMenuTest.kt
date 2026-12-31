package com.phobos.emulator.ui

import com.phobos.emulator.util.Ps1InternalResolution
import com.phobos.emulator.util.Ps1Renderer
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** PS1-only visibility of the renderer and internal-resolution controls in the pause menu. */
class Ps1VideoMenuTest {
    private val otherSystems = listOf(
        "PlayStation Portable", "Nintendo 64", "Nintendo 64DD", "SNES", "Super Famicom",
        "Game Boy", "Game Boy Color", "Game Boy Advance", "Mega Drive", "Mega CD",
        "Neo Geo", "Neo Geo CD", "PC Engine", "PC Engine CD", "MSX", "MSX2", "ZX Spectrum",
        "WonderSwan", "Atari 2600", "Arcade", "Sony PlayStation", "",
    )

    @Test
    fun ps1VideoMenuIsStrictlyPlayStationOnly() {
        assertTrue(showPs1VideoSettings("PlayStation"))
        assertTrue(showPs1ControllerFeel("PlayStation"))
        for (system in otherSystems) {
            assertFalse("must not show PS1 renderer/resolution for '$system'", showPs1VideoSettings(system))
            assertFalse("must not show PS1 controller feel for '$system'", showPs1ControllerFeel(system))
        }
    }

    @Test
    fun ps1RendererAndResolutionLabelsArePlain() {
        assertEquals("Software", Ps1Renderer.normalize("Software"))
        assertEquals("Vulkan", Ps1Renderer.normalize("Vulkan"))
        assertEquals("Software", Ps1Renderer.normalize("invalid"))
        assertEquals("Software (exact)", Ps1Renderer.label("Software"))
        assertEquals("Vulkan", Ps1Renderer.label("Vulkan"))
        assertEquals("1x (Native)", Ps1InternalResolution.label(1))
        assertEquals("2x", Ps1InternalResolution.label(2))
        assertEquals("3x", Ps1InternalResolution.label(3))
        assertEquals("4x", Ps1InternalResolution.label(4))
        assertEquals(listOf(1, 2, 3, 4), Ps1InternalResolution.choices)
        assertEquals(1, Ps1InternalResolution.clamp(0))
        assertEquals(4, Ps1InternalResolution.clamp(5))
        val vk = Ps1InternalResolution.description(Ps1Renderer.VULKAN)
        val sw = Ps1InternalResolution.description(Ps1Renderer.SOFTWARE)
        assertTrue(vk.contains("3D geometry", ignoreCase = true))
        assertTrue(vk.contains("Run-Ahead uses 1x Software", ignoreCase = false))
        assertTrue(sw.contains("Run-Ahead", ignoreCase = true) && sw.contains("1x", ignoreCase = true))
        assertTrue(Ps1Renderer.description(Ps1Renderer.VULKAN).contains("3D geometry", ignoreCase = true))
        assertTrue(Ps1Renderer.description(Ps1Renderer.VULKAN).contains("Run-Ahead uses 1x Software"))
    }
}
