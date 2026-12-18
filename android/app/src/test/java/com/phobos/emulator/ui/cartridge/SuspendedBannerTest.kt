package com.phobos.emulator.ui.cartridge

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class SuspendedBannerTest {
    @Test
    fun formattedLoadedTitleWinsWhen3dIsWanted() {
        assertEquals("Super Mario World", suspendedBannerTitle("smw.sfc", "Super Mario World", wants3d = true))
    }

    @Test
    fun fallsBackToRomNameWhenTheLoadedTitleIsMissingOrBlank() {
        assertEquals("smw.sfc", suspendedBannerTitle("smw.sfc", null, wants3d = true))
        assertEquals("smw.sfc", suspendedBannerTitle("smw.sfc", "   ", wants3d = true))
    }

    @Test
    fun returnsNullWithout3dOrWithoutAGame() {
        assertNull("2D-only mode", suspendedBannerTitle("smw.sfc", "Super Mario World", wants3d = false))
        assertNull("no running game or title", suspendedBannerTitle(null, null, wants3d = true))
        assertNull("blank running game", suspendedBannerTitle("  ", null, wants3d = true))
        assertNull(
            "a stale loadedTitle without a running game",
            suspendedBannerTitle(runningRomName = null, loadedTitle = "Chili Con Carnage", wants3d = true),
        )
    }
}
