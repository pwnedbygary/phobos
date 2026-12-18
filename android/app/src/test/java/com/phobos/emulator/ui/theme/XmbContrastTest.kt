package com.phobos.emulator.ui.theme

import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.compositeOver
import androidx.compose.ui.graphics.toArgb
import com.phobos.emulator.data.XmbBackdropScene
import com.phobos.emulator.data.XmbToneMotion
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * Checks for the XMB waves style beyond the glass panels' (GlassContrastTest covers those over the
 * waves), for every [styleVariants] palette.
 */
class XmbContrastTest {
    @Test
    fun topBarTitleStandsOutFromTheGradient() {
        // The top bar's title is large text over the top of the gradient, above the band the ribbons reach.
        val failures = styleVariants.flatMap { v ->
            XmbBackdropScene.entries.mapNotNull { scene ->
                val waves = WaveColors(v.scheme, v.isDark, scene)
                // Deep's pool of light reaches the top on wide screens: taken at its middle's strength.
                val under = if (scene == XmbBackdropScene.DEEP) waves.pool.compositeOver(waves.top) else waves.top
                val ratio = wcagContrast(v.scheme.onSurface.toArgb(), under.toArgb())
                if (ratio < 3.0) "${v.name}: the top bar's title over the ${scene.label} gradient: ${twoPlaces(ratio)}" else null
            }
        }
        assertTrue(failures.take(20).joinToString("\n"), failures.isEmpty())
    }

    @Test
    fun ribbonsStayClearOfTheTopBar() {
        // The top bar is 64 dp tall; on a landscape phone that is about a sixth of the height.
        assertTrue("the ribbons reach ${WaveColors.BAND.start} of the height", WaveColors.BAND.start > 0.2f)
        assertTrue("Deep's sheets and sparkles reach ${WaveColors.DEEP_BAND.start} of the height", WaveColors.DEEP_BAND.start > 0.2f)
    }

    @Test
    fun phobosDarkWavesLeadWithMarsOrangeNotWhite() {
        val scheme = ThemeRegistry.find("phobos").colors.scheme
        for (scene in XmbBackdropScene.entries) {
            val colors = WaveColors(scheme, isDark = true, scene)
            val accent = colors.waveAccent
            assertTrue("${scene.label}: accent must not be white", accent != Color.White)
            assertTrue("${scene.label}: accent is orange-hued", accent.red > accent.green && accent.green > accent.blue)
            for ((name, sky) in listOf("top" to colors.top, "middle" to colors.middle, "bottom" to colors.bottom)) {
                val ratio = wcagContrast(accent.toArgb(), sky.toArgb())
                assertTrue("${scene.label}: accent vs $name is ${twoPlaces(ratio)}", ratio >= 3.0)
            }
        }
        val phase0 = WaveColors(scheme, true, XmbBackdropScene.WAVES, 0)
        val purpleSky = tintKeepingContrast(scheme.background, scheme.secondary, 0.4f, true)
        val orangeSky = tintKeepingContrast(scheme.background, scheme.primary, 0.4f, true)
        assertEquals("Phobos Phase 0 top uses secondary (purple) sky tint", purpleSky, phase0.top)
        assertEquals(
            "Phobos Phase 0 middle uses secondary sky tint",
            tintKeepingContrast(scheme.background, scheme.secondary, 0.2f, true),
            phase0.middle,
        )
        assertTrue(
            "Phobos Phase 0 sky is purple and distinct from the primary orange tint",
            phase0.top != orangeSky && phase0.top.blue > phase0.top.red && phase0.top.blue > phase0.top.green,
        )
        assertTrue(
            "Phobos Phase 0 wave accent is orange, distinct from white and from the sky",
            phase0.waveAccent != Color.White && phase0.waveAccent != phase0.top &&
                phase0.waveAccent.red > phase0.waveAccent.green && phase0.waveAccent.green > phase0.waveAccent.blue,
        )
        val static = WaveColors.at(scheme, true, XmbBackdropScene.WAVES, XmbToneMotion.STATIC, 17_000L)
        assertEquals("STATIC holds Phase 0 wave accent", phase0.waveAccent, static.waveAccent)
        assertEquals("STATIC holds Phase 0 sky tint", phase0.top, static.top)
    }

    @Test
    fun everyDarkThemeKeepsWaveAccentClearInEveryPhaseAndBlend() {
        val failures = ThemeRegistry.darkThemes.flatMap { theme ->
            val scheme = theme.colors.scheme
            XmbBackdropScene.entries.flatMap { scene ->
                val phases = (0 until WaveColors.PHASES).map { phase -> WaveColors(scheme, theme.isDark, scene, phase) }
                val checks = mutableListOf<Pair<String, WaveColors>>()
                phases.forEachIndexed { index, colors -> checks += "phase $index endpoint" to colors }
                checks += "static" to WaveColors.at(scheme, theme.isDark, scene, XmbToneMotion.STATIC, 31_000L)
                for (index in 0 until WaveColors.PHASES) {
                    val next = (index + 1) % WaveColors.PHASES
                    for (step in listOf(0.25f, 0.5f, 0.75f)) {
                        checks += "phase $index to $next at $step" to WaveColors.blend(phases[index], phases[next], step)
                    }
                    checks += "phase $index to $next endpoint" to WaveColors.blend(phases[index], phases[next], 1f)
                    checks += "transitioning at ${index * 15_000L}ms" to
                        WaveColors.at(scheme, theme.isDark, scene, XmbToneMotion.TRANSITIONING, index * 15_000L)
                }
                checks.flatMap { (label, colors) ->
                    listOf("top" to colors.top, "middle" to colors.middle, "bottom" to colors.bottom).mapNotNull { (skyName, sky) ->
                        val ratio = wcagContrast(colors.waveAccent.toArgb(), sky.toArgb())
                        if (ratio < 3.0) "${theme.name} ${scene.label} $label wave vs $skyName: ${twoPlaces(ratio)}" else null
                    }
                }
            }
        }
        assertTrue(failures.take(20).joinToString("\n"), failures.isEmpty())
    }

    @Test
    fun toneCycleIsSlowAndLoopsThroughThreePhases() {
        assertTrue(WaveColors.TONE_CYCLE_MS in 45_000L..60_000L)
        assertEquals(0f, WaveColors.tonePosition(0), 1e-4f)
        assertEquals(WaveColors.PHASES * 0.5f, WaveColors.tonePosition(WaveColors.TONE_CYCLE_MS / 2), 1e-3f)
    }
}
