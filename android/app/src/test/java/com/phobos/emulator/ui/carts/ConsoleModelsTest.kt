package com.phobos.emulator.ui.carts

import com.phobos.emulator.launch.LaunchSystems
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class ConsoleModelsTest {

    @Test fun everyLaunchSystemAndSpectrum128HasAConsoleSpec() {
        val expectedSystems = LaunchSystems.systemNames + "ZX Spectrum 128"
        for (system in expectedSystems) {
            assertNotNull("Missing ConsoleSpec for $system", ConsoleModels.specFor(system))
        }
        assertEquals(35, ConsoleModels.allSpecs().size)
    }

    @Test fun cartouchePlatformsMapToExpectedModelIds() {
        val expected = mapOf(
            "Famicom" to "nes",
            "Super Famicom" to "snes",
            "Nintendo 64" to "n64",
            "Game Boy" to "gb",
            "Game Boy Color" to "gbc",
            "Game Boy Advance" to "gba_sp",
            "Master System" to "mastersystem",
            "Mega Drive" to "megadrive",
            "PlayStation" to "psx",
            "PlayStation Portable" to "psp",
            "Atari 2600" to "atari2600",
            "Game Gear" to "gamegear",
        )
        for ((system, modelId) in expected) {
            val spec = ConsoleModels.specFor(system)
            assertNotNull("Expected spec for $system", spec)
            assertEquals("Wrong modelId for $system", modelId, spec!!.modelId)
            assertTrue("Expected hasConsoleModel($system) == true", ConsoleModels.hasConsoleModel(system))
        }

        val withModelCount = ConsoleModels.allSpecs().count { it.modelId != null }
        assertEquals(expected.size, withModelCount)

        for (spec in ConsoleModels.allSpecs()) {
            if (spec.system !in expected) {
                assertNull("Did not expect unmodeled system ${spec.system} to have a modelId", spec.modelId)
                assertFalse("Expected hasConsoleModel(${spec.system}) == false", ConsoleModels.hasConsoleModel(spec.system))
            }
        }
    }

    @Test fun platformCategoriesMatchHardwareFormFactor() {
        val expectedHandhelds = setOf(
            "Game Boy",
            "Game Boy Color",
            "Game Boy Advance",
            "Game Gear",
            "Neo Geo Pocket",
            "Neo Geo Pocket Color",
            "WonderSwan",
            "WonderSwan Color",
            "Pocket Challenge V2",
            "PlayStation Portable",
        )
        val expectedComputers = setOf("MSX", "MSX2", "ZX Spectrum", "ZX Spectrum 128")

        for (spec in ConsoleModels.allSpecs()) {
            val expectedCategory = when {
                spec.system == "Arcade" -> PlatformCategory.ARCADE
                spec.system in expectedHandhelds -> PlatformCategory.HANDHELD
                spec.system in expectedComputers -> PlatformCategory.COMPUTER
                else -> PlatformCategory.CONSOLE
            }
            assertEquals("Wrong category for ${spec.system}", expectedCategory, spec.category)
        }
    }
}
