package com.phobos.emulator.ui

import androidx.compose.ui.graphics.compositeOver
import com.phobos.emulator.ui.theme.ConsoleArtPalette
import com.phobos.emulator.ui.theme.ConsoleTreatment
import com.phobos.emulator.ui.theme.ThemeRegistry
import com.phobos.emulator.ui.theme.libraryTileFill
import com.phobos.emulator.ui.theme.withoutHalo
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotEquals
import org.junit.Test
import java.io.File

class ConsoleArtFetcherTest {

    private fun paletteFor(id: String): ConsoleArtPalette {
        val theme = ThemeRegistry.all.first { it.id == id }
        val c = theme.colors
        val tile = libraryTileFill(c.scheme, theme.isDark).compositeOver(c.scheme.background)
        return ConsoleArtPalette(c.scheme, c.success, c.warning, tile)
    }

    @Test
    fun systematicSvgPreservesOriginalColorsWhileOtherTreatmentsStripHalo() {
        val svg = File("src/main/assets/platforms/snes.svg").readText()
        assertEquals(svg, consoleArtSvg(svg, ConsoleTreatment.SYSTEMATIC))
        assertEquals(withoutHalo(svg), consoleArtSvg(svg, ConsoleTreatment.GLASS))
    }

    @Test
    fun systematicCacheKeyIgnoresThemePaletteWhileOtherTreatmentsIncludeIt() {
        val phobos = paletteFor("phobos")
        val dracula = paletteFor("dracula")

        val sysPhobos = consoleArtCacheKey(ConsoleArt("snes", phobos, ConsoleTreatment.SYSTEMATIC))
        val sysDracula = consoleArtCacheKey(ConsoleArt("snes", dracula, ConsoleTreatment.SYSTEMATIC))
        assertEquals(sysPhobos, sysDracula)

        val glassPhobos = consoleArtCacheKey(ConsoleArt("snes", phobos, ConsoleTreatment.GLASS))
        val glassDracula = consoleArtCacheKey(ConsoleArt("snes", dracula, ConsoleTreatment.GLASS))
        assertNotEquals(glassPhobos, glassDracula)
    }

    @Test
    fun consoleArtRequestFallsBackToSystematicForPixelatedTreatments() {
        assertEquals(ConsoleTreatment.SYSTEMATIC, resolvedConsoleArtTreatment(ConsoleTreatment.PIXEL))
        assertEquals(ConsoleTreatment.SYSTEMATIC, resolvedConsoleArtTreatment(ConsoleTreatment.RPG))
        assertEquals(ConsoleTreatment.GLASS, resolvedConsoleArtTreatment(ConsoleTreatment.GLASS))
        assertEquals(ConsoleTreatment.SYSTEMATIC, resolvedConsoleArtTreatment(ConsoleTreatment.SYSTEMATIC))
    }
}
