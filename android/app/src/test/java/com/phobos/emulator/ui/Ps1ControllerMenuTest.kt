package com.phobos.emulator.ui

import com.phobos.emulator.util.Ps1ControllerFeel
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** PS1-only visibility of the DualShock controller-feel controls in the pause menu. */
class Ps1ControllerMenuTest {
    @Test
    fun ps1ControllerFeelMenuIsPlayStationOnly() {
        assertTrue(showPs1ControllerFeel("PlayStation"))
        for (system in listOf(
            "PlayStation Portable", "Nintendo 64", "Nintendo 64DD", "SNES", "Super Famicom",
            "Game Boy", "Game Boy Color", "Game Boy Advance", "Mega Drive", "Mega CD",
            "Neo Geo", "Neo Geo CD", "PC Engine", "PC Engine CD", "MSX", "ZX Spectrum",
            "WonderSwan", "Atari 2600", "Arcade", "Sony PlayStation", "",
        )) {
            assertFalse("must not show PS1 controls for '$system'", showPs1ControllerFeel(system))
        }
    }

    @Test
    fun ps1ControllerFeelOptionsCoverDuckStationRange() {
        assertEquals(Ps1ControllerFeel.DEFAULT_SENSITIVITY, 133)
        assertEquals(Ps1ControllerFeel.DEFAULT_DEADZONE, 0)
        assertTrue(Ps1ControllerFeel.DEFAULT_ANALOG_IN_DIGITAL)
        assertTrue(133 in Ps1ControllerFeel.sensitivityOptions)
        assertTrue(Ps1ControllerFeel.sensitivityOptions.all { it in 100..150 })
        assertTrue(Ps1ControllerFeel.deadzoneOptions.all { it in 0..30 })
        assertEquals(100, Ps1ControllerFeel.sensitivityOptions.first())
        assertEquals(150, Ps1ControllerFeel.sensitivityOptions.last())
        assertEquals(0, Ps1ControllerFeel.deadzoneOptions.first())
        assertEquals(30, Ps1ControllerFeel.deadzoneOptions.last())
    }
}
