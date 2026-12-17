package com.phobos.emulator.ui.cartridge

import com.phobos.emulator.data.GameTitleDisplay
import org.junit.Assert.assertEquals
import org.junit.Test

class CartTitleTest {

    @Test
    fun stripsExtensionAndTags() {
        assertEquals(
            "Chrono Trigger - Refined Text Edition",
            cartTitle("Chrono Trigger - Refined Text Edition [v2.0].zip"),
        )
        assertEquals(
            "Super Mario All-Stars & Super Mario World",
            cartTitle("Super Mario All-Stars & Super Mario World (USA).sfc"),
        )
        assertEquals("Sonic the Hedgehog", cartTitle("Sonic the Hedgehog (USA) (Rev 1).md"))
        assertEquals("Metal Gear Solid", cartTitle("Metal Gear Solid (Disc 1).cue"))
    }

    @Test
    fun keepsADiscTitleWhenThereIsOne() {
        assertEquals("A PSP Title", cartTitle("ULUS00000.iso", "A PSP Title"))
    }

    @Test
    fun anEmptyResultFallsBackToTheFile() {
        assertEquals("(USA)", cartTitle("(USA).zip"))
    }

    @Test
    fun cartTitleRespectsGameTitleDisplayModes() {
        val jpFile = "Boku no Natsuyasumi (Japan) [v1.1].iso"
        val jpDisc = "ぼくのなつやすみ"
        assertEquals("Boku no Natsuyasumi", cartTitle(jpFile, jpDisc, GameTitleDisplay.ENGLISH))
        assertEquals("ぼくのなつやすみ", cartTitle(jpFile, jpDisc, GameTitleDisplay.UNTRANSLATED))
        assertEquals("Boku no Natsuyasumi (Japan) [v1.1]", cartTitle(jpFile, jpDisc, GameTitleDisplay.FILENAME))

        val enFile = "ULUS00000 (USA).iso"
        val enDisc = "A PSP Title (USA)"
        assertEquals("A PSP Title", cartTitle(enFile, enDisc, GameTitleDisplay.ENGLISH))
        assertEquals("A PSP Title (USA)", cartTitle(enFile, enDisc, GameTitleDisplay.UNTRANSLATED))
        assertEquals("ULUS00000 (USA)", cartTitle(enFile, enDisc, GameTitleDisplay.FILENAME))
    }
}
